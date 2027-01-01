#include "Library.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QScopeGuard>
#include <qt_windows.h>

namespace
{
QString digest(const QString &path)
{
    QFile input(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!input.open(QFile::ReadOnly) || !hash.addData(&input) || input.error() != QFile::NoError)
    {
        throw std::runtime_error("无法校验文件，原路径已保留");
    }
    return QString::fromLatin1(hash.result().toHex());
}

bool safeName(const QString &name)
{
    static const QRegularExpression forbidden(R"([<>:"/\\|?*\x00-\x1f]|[. ]$|^(?:CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])(?:\.|$))",
        QRegularExpression::CaseInsensitiveOption);
    return !name.isEmpty() && name.size() <= 255 && !forbidden.match(name).hasMatch();
}

bool finishMove(const Location &source, const Location &target)
{
    // 保持两端句柄直到删除提交，禁止路径在摘要核对与删除之间被替换。
    const auto open = [](const Location &file, DWORD access)
    {
        return CreateFileW(QDir::toNativeSeparators(file.path()).toStdWString().c_str(),
            GENERIC_READ | access, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    };
    const auto from = open(source, DELETE);
    const auto to = open(target, 0);
    const auto release = qScopeGuard([=]()
    {
        if (from != INVALID_HANDLE_VALUE)
        {
            CloseHandle(from);
        }
        if (to != INVALID_HANDLE_VALUE)
        {
            CloseHandle(to);
        }
    });
    if (from == INVALID_HANDLE_VALUE || to == INVALID_HANDLE_VALUE || !source.available() || !target.available())
    {
        return false;
    }
    QByteArray block(512 * 1024, Qt::Uninitialized);
    const HANDLE handles[] =
    {
        from, to
    };
    for (const auto handle : handles)
    {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        DWORD count = 0;
        do
        {
            if (!ReadFile(handle, block.data(), DWORD(block.size()), &count, nullptr))
            {
                return false;
            }
            hash.addData(QByteArrayView(block.constData(), count));
        } while (count);
        if (QString::fromLatin1(hash.result().toHex()) != source.hash)
        {
            return false;
        }
    }
    FILE_DISPOSITION_INFO disposition;
    disposition.DeleteFile = TRUE;
    return SetFileInformationByHandle(from, FileDispositionInfo, &disposition, sizeof(disposition));
}

bool destinationValid(const Location &target)
{
    if (target.identity.isEmpty() || directoryIdentity(target.root) != target.identity
        || QDir::isAbsolutePath(target.relative) || target.relative.split('/').contains(".."))
    {
        return false;
    }
    auto dir = QFileInfo(target.path()).absoluteDir();
    while (dir.absolutePath().compare(target.root, Qt::CaseInsensitive))
    {
        if (directoryIdentity(dir.absolutePath()).isEmpty() || !dir.cdUp())
        {
            return false;
        }
    }
    return true;
}

QByteArray exportRecord(const Card &work, const Location &file)
{
    QJsonObject data = work.source;
    data.insert("id", work.pid);
    data.insert("title", work.title);
    data.insert("artistName", work.artist);
    data.insert("sourceUrl", work.link());
    data.insert("path", file.relative);
    data.insert("sha256", file.hash);
    data.insert("bytes", file.bytes);
    data.insert("page", file.page < 0 ? QJsonValue(QJsonValue::Null) : QJsonValue(file.page));
    data.insert("personal", QJsonDocument::fromJson(work.marks.encode().toUtf8()).object());
    return QJsonDocument(data).toJson();
}

qint64 targetRoot(Database &db, const Location &file)
{
    Query row(db, "SELECT id FROM library_root WHERE identity=? AND path=?", file.identity, file.root);
    return row.next() ? row.number() : 0;
}

bool occupied(Database &db, const Location &file)
{
    return QFileInfo::exists(file.path()) || Query(db, "SELECT 1 FROM file_location WHERE root_id=? AND path_key=?",
        targetRoot(db, file), file.relative.toCaseFolded()).next();
}

int references(Database &db, qint64 file)
{
    Query row(db, "SELECT count(*) FROM file_ref x JOIN file_location f ON f.id=x.file_id "
        "WHERE x.active=1 AND f.content_id=(SELECT content_id FROM file_location WHERE id=?)",
        file);
    row.next();
    return int(row.number());
}
}

bool Change::undoable() const
{
    return operation == Operation::Mark || operation == Operation::Move || operation == Operation::Rename;
}

QList<Change> Library::plan(const QList<Card> &cards, Operation operation, const QString &argument)
{
    const auto allRoots = roots();
    const auto directory = QFileInfo(argument).canonicalFilePath();
    QList<Change> changes;
    QHash<QString, int> targets;
    for (const auto &work : cards)
    {
        for (const auto &file : locations(work.id))
        {
            Change item;
            item.operation = operation;
            item.work = work.id;
            item.source = file;
            item.references = references(*db_, file.id);
            auto &target = item.target;
            target = file;
            const auto info = QFileInfo(file.path());
            QString name = info.fileName();
            if (operation == Operation::Rename)
            {
                QString pattern = argument;
                if ((pattern.contains("{pid}") && work.pid.isEmpty()) || (pattern.contains("{page}") && file.page < 0))
                {
                    item.issue = "缺少 PID 或页号";
                }
                pattern.replace("{pid}", work.pid).replace("{page}", QString::number(file.page))
                    .replace("{n}", QString::number(changes.size() + 1)).replace("{name}", info.completeBaseName());
                if (!safeName(pattern))
                {
                    item.issue = "文件名无效";
                }
                name = pattern + '.' + info.suffix();
                target.relative = QDir(file.root).relativeFilePath(info.dir().filePath(name));
            }
            else
            {
                if (operation == Operation::Export)
                {
                    name += ".json";
                    item.manifest = exportRecord(work, file);
                }
                target.root = directory;
                target.identity = directoryIdentity(directory);
                target.relative = name;
                bool registered = false;
                for (const auto &root : allRoots)
                {
                    const auto relative = QDir(root.path).relativeFilePath(QDir(directory).filePath(name));
                    if (root.online && QDir::isRelativePath(relative) && !relative.startsWith("../"))
                    {
                        target.root = root.path;
                        target.identity = root.identity;
                        target.relative = relative;
                        registered = true;
                        break;
                    }
                }
                if (operation == Operation::Move && !registered)
                {
                    item.issue = "请先将移动目标加入图库";
                }
            }
            item.label = QDir::toNativeSeparators(file.path());
            if (!safeName(name) || !destinationValid(target))
            {
                item.issue = "目标路径无效或目录离线";
            }
            else if (!file.available())
            {
                item.issue = "原文件已变化或不可用";
            }
            else if (occupied(*db_, target))
            {
                item.issue = "目标已存在或已登记";
            }
            if (item.issue.isEmpty())
            {
                const auto key = target.path().toCaseFolded();
                if (targets.contains(key))
                {
                    item.issue = "多个文件的目标相同";
                    changes[targets.value(key)].issue = item.issue;
                }
                targets.insert(key, int(changes.size()));
            }
            changes << item;
        }
    }
    return changes;
}

Change Library::apply(const Change &item)
{
    if (!item.issue.isEmpty())
    {
        throw std::runtime_error(item.issue.toStdString());
    }
    Change undo = item;
    if (item.operation == Operation::Mark)
    {
        setMarks(item.work, item.updated);
        undo.updated = item.original;
        undo.updated.revision = item.updated.revision + 1;
        undo.original = item.updated;
        return undo;
    }
    const auto &file = item.source;
    const auto &target = item.target;
    const bool moving = item.undoable();
    const auto root = targetRoot(*db_, target);
    const auto src = file.path();
    const auto dest = target.path();
    if (!file.available() || digest(src) != file.hash || !file.available()
        || !Query(*db_, "SELECT 1 FROM file_location f JOIN file_ref x ON x.file_id=f.id WHERE f.id=? "
            "AND root_id=? AND path=? AND stamp=? AND x.work_id=? AND x.page=? AND x.active=1",
            file.id, targetRoot(*db_, file), file.relative, file.stamp, item.work, file.page).next()
        || references(*db_, file.id) != item.references)
    {
        throw std::runtime_error("文件或引用在预览后发生变化");
    }
    if (!destinationValid(target) || occupied(*db_, target) || (moving && !root))
    {
        throw std::runtime_error("目标已占用或目录身份不符");
    }
    if (item.operation == Operation::Export)
    {
        QFile out(dest);
        if (!out.open(QFile::WriteOnly | QFile::NewOnly) || out.write(item.manifest) != item.manifest.size() || !out.flush())
        {
            throw std::runtime_error("写入清单失败，请核对目标");
        }
        return undo;
    }
    const auto from = QDir::toNativeSeparators(src).toStdWString();
    const auto to = QDir::toNativeSeparators(dest).toStdWString();
    // 同卷不允许替换。跨卷先做独占复制，校验完成并提交索引后才处理原路径。
    const bool sameVolume = file.identity.section(':', 0, 0) == target.identity.section(':', 0, 0);
    const bool rename = moving && sameVolume;
    Query(*db_, "INSERT INTO file_operation(file_id,source,target,hash,state) VALUES(?,?,?,?,'pending')",
        file.id, src, dest, file.hash).next();
    const auto op = sqlite3_last_insert_rowid(db_->handle());
    if (!(rename ? MoveFileExW(from.c_str(), to.c_str(), 0) : CopyFileW(from.c_str(), to.c_str(), TRUE)))
    {
        Query(*db_, "UPDATE file_operation SET state='failed' WHERE id=?", op).next();
        throw std::runtime_error("目标冲突、空间不足或文件被占用");
    }
    undo.target = file;
    undo.source = target;
    undo.source.stamp = fileStamp(dest);
    try
    {
        if (!undo.source.available() || digest(dest) != file.hash)
        {
            throw std::runtime_error("目标校验失败，请核对两个路径");
        }
        Transaction tx(*db_);
        if (moving)
        {
            // 新名称可能不再携带页号，复扫时仍应保留用户已选定的作品关系。
            Query(*db_, R"(
                UPDATE file_location SET root_id=?,path=?,path_key=?,stamp=?,manual=1,
                    seen=(SELECT generation FROM scan_run WHERE root_id=?) WHERE id=?)",
                root, target.relative, target.relative.toCaseFolded(), undo.source.stamp, root, file.id).next();
            Query(*db_, "DELETE FROM hash_candidate WHERE file_id=?", file.id).next();
        }
        else if (root)
        {
            Query(*db_, R"(
                INSERT INTO file_location(root_id,path,path_key,stamp,manual,sidecar,content_id,work_id,page_no,
                    evidence,title,artist,metadata,seen)
                SELECT ?,?,?,?,1,'',content_id,?,nullif(?,-1),evidence,
                    CASE WHEN work_id=? THEN title ELSE '' END,CASE WHEN work_id=? THEN artist ELSE '' END,metadata,
                    (SELECT generation FROM scan_run WHERE root_id=?) FROM file_location WHERE id=?)",
                root, target.relative, target.relative.toCaseFolded(), undo.source.stamp,
                item.work, file.page, item.work, item.work, root, file.id).next();
        }
        Query(*db_, "UPDATE file_operation SET state='committed' WHERE id=?", op).next();
        tx.commit();
    }
    catch (...)
    {
        if (rename && undo.source.available())
        {
            MoveFileExW(to.c_str(), from.c_str(), 0);
        }
        throw;
    }
    if (moving && !rename && !finishMove(file, undo.source))
    {
        throw std::runtime_error("已登记目标，原文件未移除，请核对两处文件");
    }
    undo.label = QDir::toNativeSeparators(dest);
    return undo;
}
