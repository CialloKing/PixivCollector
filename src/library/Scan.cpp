#include "Scan.h"
#include "Library.h"
#include "Recognition.h"
#include "ReadPool.h"
#include "BatchDownloader.h"
#include "image/Tile.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonArray>
#include <QSet>
#include <QtConcurrentRun>
#include <memory>
#include <optional>
#include <qt_windows.h>

namespace
{
struct Folder
{
    QString relative;
    QStringList images;
    QStringList json;
    QStringList text;
};

void failed(ScanResult &result, const QString &path)
{
    if (!result.failures++)
    {
        result.message = "无法完整读取 " + QDir::toNativeSeparators(path);
    }
}

template<class Visit>
void walk(const QString &root, ScanControl &control, ScanResult &result, Visit visit)
{
    static const QSet<QString> supported = QSet<QString>() << "jpg" << "jpeg" << "png" << "bmp" << "gif" << "webp";
    const QDir base(root);
    QStringList stack;
    stack << QString();
    QSet<QString> visited;
    while (!stack.isEmpty() && !control.pause)
    {
        Folder folder;
        folder.relative = stack.takeLast();
        const auto path = base.filePath(folder.relative);
        const auto key = directoryIdentity(path);
        if (key.isEmpty() || visited.contains(key))
        {
            failed(result, path);
            continue;
        }
        visited.insert(key);
        // 直接使用目录枚举返回的属性，避免为每张原图和配套文件再发起一次文件系统查询。
        WIN32_FIND_DATAW entry;
        const auto pattern = QDir::toNativeSeparators(QDir(path).filePath("*")).toStdWString();
        const auto handle = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &entry, FindExSearchNameMatch, nullptr, 0);
        if (handle == INVALID_HANDLE_VALUE)
        {
            if (GetLastError() != ERROR_FILE_NOT_FOUND)
            {
                failed(result, path);
            }
            continue;
        }
        std::unique_ptr<void, decltype(&FindClose)> search(handle, FindClose);
        do
        {
            const auto attrs = entry.dwFileAttributes;
            const QString file = QString::fromWCharArray(entry.cFileName);
            if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) || file == "." || file == "..")
            {
                continue;
            }
            const auto relative = folder.relative.isEmpty() ? file : folder.relative + '/' + file;
            const auto suffix = file.section('.', -1).toLower();
            if (attrs & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (file != ".git" && file.compare(".pixivcollector", Qt::CaseInsensitive)
                    && !file.startsWith(".pixivcollector-export-") && file != "$RECYCLE.BIN"
                    && file != "System Volume Information")
                {
                    stack << relative;
                }
            }
            else if (suffix == "json")
            {
                folder.json << relative;
            }
            else if (suffix == "txt")
            {
                folder.text << relative;
            }
            else if (supported.contains(suffix))
            {
                folder.images << relative;
            }
        }
        while (!control.pause && FindNextFileW(handle, &entry));
        // 不能把枚举中途出错当作目录已读完，否则会误报缺失文件。
        if (!control.pause && GetLastError() != ERROR_NO_MORE_FILES)
        {
            failed(result, path);
        }
        search.reset();
        if (!control.pause && !folder.images.isEmpty())
        {
            visit(folder);
        }
    }
}

std::optional<QByteArray> readCompanion(const QString &path, int limit)
{
    QFile file(path);
    if (file.open(QIODevice::ReadOnly))
    {
        const auto size = file.size();
        if (size > limit)
        {
            return QByteArray();
        }
        const auto bytes = file.read(size + 1);
        if (file.error() == QFile::NoError && bytes.size() == size)
        {
            return bytes;
        }
    }
    return std::nullopt;
}

template<class Parse, class Visit>
void readCompanions(QThreadPool &readers, const QDir &root, const QStringList &files, int limit,
                    ScanResult &result, ScanControl &control, Parse parse, Visit visit)
{
    using Parsed = std::optional<decltype(parse(QByteArray()))>;
    QList<QFuture<Parsed>> pending;
    qsizetype cursor = 0;
    for (const auto &relative : files)
    {
        if (control.pause)
        {
            break;
        }
        // 按文件名顺序合并，避免并行完成顺序改变多份 JSON 的优先级。限制大清单的同时驻留数量。
        while (cursor < files.size() && pending.size() < 8)
        {
            const auto path = root.filePath(files.at(cursor++));
            pending.append(QtConcurrent::run(&readers, [path, limit, parse]() -> Parsed
            {
                const auto bytes = readCompanion(path, limit);
                if (!bytes)
                {
                    return std::nullopt;
                }
                return parse(*bytes);
            }));
        }
        const auto value = pending.takeFirst().takeResult();
        if (value)
        {
            visit(relative, *value);
        }
        else
        {
            failed(result, relative);
        }
    }
}

class Descriptions
{
public:
    Descriptions(QStringList files, const QHash<QString, QJsonObject> &metadata)
    {
        // 同一作品可能同时保留普通简介和带链接的纯文本版，优先选后者。
        files.sort(Qt::CaseInsensitive);
        static const QRegularExpression suffix(R"(-(?:简介(?:-links)?|description|desc)$)");
        for (const auto &file : std::as_const(files))
        {
            auto stem = file.chopped(4).toCaseFolded();
            stem.remove(suffix);
            const bool links = file.endsWith("-简介-links.txt", Qt::CaseInsensitive);
            if (links || !byName.contains(stem))
            {
                byName.insert(stem, file);
            }
            Clues name;
            readName(name, stem + ".txt", QRegularExpression());
            // 模板可能从元数据和简介名中去掉页号，例如 123-花-meta.json 和 123-花-简介.txt。
            name.add("JSON", metadata.value(stem).value("id").toString(), -1);
            if (!name.pid.isEmpty() && !name.conflict && (links || !byPid.contains(name.pid)))
            {
                byPid.insert(name.pid, file);
            }
        }
    }

    QString match(const QString &key, const QString &stem, const QString &pid) const
    {
        return byName.value(key, byName.value(stem, byPid.value(pid)));
    }

private:
    QHash<QString, QString> byName, byPid;
};

Sidecars loadSidecars(QThreadPool &readers, const QDir &root, const Folder &folder,
                      const QRegularExpression &pattern, ScanResult &result, ScanControl &control)
{
    Sidecars index;
    QHash<QString, QJsonObject> byPid, byName, results;
    readCompanions(readers, root, folder.json, 8 * 1024 * 1024, result, control, [](const QByteArray &bytes)
    {
        return QJsonDocument::fromJson(bytes);
    }, [&](const QString &relative, const QJsonDocument &doc)
    {
        if (doc.isArray())
        {
            for (const auto &item : doc.array())
            {
                int page;
                const auto row = item.toObject();
                const auto pid = BatchDownloader::pid(row, page);
                if (!pid.isEmpty() && (!results.contains(pid) || page == 0))
                {
                    results.insert(pid, BatchDownloader::source(row));
                }
            }
            return;
        }
        const auto json = doc.object();
        if (json.contains("schemaVersion"))
        {
            // 有版本清单时始终按路径和摘要核对，不能用同名匹配绕过校验。
            readSidecar(index, json, folder.relative);
            return;
        }
        const auto work = BatchDownloader::source(json);
        if (!work.isEmpty())
        {
            if (json.contains("sha256") && json.contains("path"))
            {
                // 逐文件清单只能匹配同名原件，不能把单页摘要套用到整部作品。
                index.insert(relative.chopped(5).toCaseFolded(), Sidecar(work, json.value("index").toInt(), json));
                return;
            }
            byPid.insert(work.value("id").toString(), work);
            const auto suffix = relative.endsWith("-meta.json", Qt::CaseInsensitive) ? 10 : 5;
            byName.insert(relative.chopped(suffix).toCaseFolded(), work);
        }
    });
    if (!byPid.isEmpty() || !results.isEmpty() || !folder.text.isEmpty())
    {
        Descriptions descriptions(folder.text, byName);
        QHash<QString, QStringList> matches;
        QStringList paths;
        // 元数据只有一条，不能把所有文件都归到元数据的第 0 页。
        for (const auto &relative : folder.images)
        {
            if (control.pause)
            {
                break;
            }
            const auto key = relative.toCaseFolded();
            const auto stem = key.left(key.lastIndexOf('.'));
            Clues name;
            readName(name, relative, pattern);
            if (!index.contains(key))
            {
                const auto work = byName.value(key, byName.value(stem, byPid.value(name.pid, results.value(name.pid))));
                const int count = work.value("pageCount").toInt();
                const int page = name.page < 0 && count == 1 ? 0 : name.page;
                if (!work.isEmpty() && page < count)
                {
                    index.insert(key, Sidecar(work, page));
                }
            }
            const auto entry = index.constFind(key);
            const auto path = descriptions.match(key, stem, entry == index.cend() ? name.pid : entry->pid);
            if (!path.isEmpty())
            {
                // 只读取匹配到的简介，多页作品共享一次读取和一份文本。
                auto &keys = matches[path];
                if (keys.isEmpty())
                {
                    paths.append(path);
                }
                keys.append(key);
            }
        }
        readCompanions(readers, root, paths, 1024 * 1024, result, control, [](const QByteArray &bytes)
        {
            return bytes.isValidUtf8() && !bytes.contains('\0')
                ? QString::fromUtf8(bytes).replace("\r\n", "\n").trimmed() : QString();
        }, [&](const QString &path, const QString &text)
        {
            if (text.isEmpty())
            {
                return;
            }
            for (const auto &key : matches.value(path))
            {
                // 简介不能作为 PID、页码或文件摘要的证据。
                if (!index.contains(key))
                {
                    index.insert(key, Sidecar(QJsonObject(), -1));
                }
                for (auto it = index.find(key); it != index.end() && it.key() == key; ++it)
                {
                    it->description = text;
                }
            }
        });
    }
    return index;
}

QString sidecarKey(const QList<Sidecar> &entries)
{
    // 同目录可能有成千上万份档案，新增一份只使其引用的图片失效。
    if (entries.isEmpty())
    {
        return QString();
    }
    QByteArray key;
    QDataStream out(&key, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_8);
    for (const auto &entry : entries)
    {
        out << entry.pid << entry.page << entry.title << entry.artist << entry.hash << entry.bytes << entry.source;
        if (!entry.description.isEmpty())
        {
            out << entry.description;
        }
    }
    return QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex());
}

struct Previous
{
    qint64 id = 0;
    qint64 localId = 0;
    qint64 manualWork = 0;
    int page = -1;
    QString hash;
    QString stamp;
    QString sidecar;
    bool reuse = false;
};

struct Image
{
    Previous old;
    QString path;
    QString sidecar;
    bool valid = false;
    QString relative;
    QString stamp;
    QString hash;
    qint64 bytes = 0;
    QString format;
    QSize size;
    Clues clues;
};

bool inspect(Image &image, const QList<Sidecar> &entries,
             const QRegularExpression &pattern, ScanControl &control)
{
    QFile file(image.path);
    if (!file.open(QIODevice::ReadOnly))
    {
        return false;
    }
    QImageReader reader(&file);
    reader.setDecideFormatFromContent(true);
    image.size = orientedSize(reader);
    image.format = QString::fromLatin1(reader.format());
    if (!reader.canRead() || image.size.isEmpty())
    {
        return false;
    }
    image.bytes = file.size();
    auto &clues = image.clues;
    // 在同一文件句柄上读完头部和内嵌字段，再从头计算摘要，避免逐图重复打开原件。
    clues.embedded(reader);
    if (image.hash.isEmpty())
    {
        QCryptographicHash digest(QCryptographicHash::Sha256);
        if (!file.seek(0))
        {
            return false;
        }
        while (!file.atEnd() && !control.pause)
        {
            const auto block = file.read(512 * 1024);
            if (block.isEmpty())
            {
                return false;
            }
            digest.addData(block);
        }
        if (control.pause || file.error() != QFile::NoError || file.pos() != image.bytes)
        {
            return false;
        }
        image.hash = QString::fromLatin1(digest.result().toHex());
    }
    readMatches(clues, entries, image.hash, image.bytes);
    readName(clues, image.relative, pattern);
    return fileStamp(image.path) == image.stamp;
}

void lookup(Database &db, qint64 root, Image &image, bool full, qint64 resume)
{
    Query row(db, R"(
        SELECT f.id,w.site,f.work_id,f.manual,coalesce(f.page_no,-1),b.sha256,
               f.stamp,f.sidecar,f.seen,f.status
        FROM file_location f JOIN work w ON f.work_id=w.id JOIN blob_content b ON f.content_id=b.id
        WHERE root_id=? AND path_key=?)", root, image.relative.toCaseFolded());
    auto &old = image.old;
    if (row.next())
    {
        old.id = row.number();
        old.localId = row.text(1) == "local" ? row.number(2) : 0;
        old.manualWork = row.number(3) ? row.number(2) : 0;
        old.page = int(row.number(4));
        old.hash = row.text(5);
        old.sidecar = row.text(7);
        if (row.text(9) == "ok")
        {
            old.stamp = row.text(6);
            old.reuse = (!full && (old.page >= 0 || old.manualWork)) || row.number(8) == resume;
        }
    }
}

void saveCompanion(Database &db, qint64 work, const Clues &clues, bool manual)
{
    // 扫描旧侧车时不回退已联网更新的资料，也不把另一部作品的简介带到人工确认的 PID。
    // 只有收藏清单摘要时，仍需允许导入原图旁的完整 JSON 和简介。
    Query origin(db, "SELECT min(kind='收藏同步') FROM work_origin WHERE work_id=? GROUP BY work_id", work);
    const bool hasOrigin = origin.next();
    if ((hasOrigin && !origin.number())
        || (manual && !Query(db, "SELECT 1 FROM work WHERE id=? AND external_id=?", work, clues.pid).next()))
    {
        return;
    }
    if (hasOrigin && !clues.source.isEmpty())
    {
        Query prior(db, "SELECT json_patch(data,?) FROM source_info WHERE work_id=?",
            QString::fromUtf8(QJsonDocument(clues.source).toJson(QJsonDocument::Compact)), work);
        if (prior.next())
        {
            saveSource(db, work, clues.pid, QJsonDocument::fromJson(prior.text().toUtf8()).object());
            return;
        }
    }
    if (clues.source.contains("id"))
    {
        saveSource(db, work, clues.pid, clues.source);
        return;
    }
    // 只有 TXT 时也能检索简介。增删这种无 ID 的记录不能覆盖其他目录取得的完整资料。
    if (clues.source.isEmpty())
    {
        Query(db, "DELETE FROM source_info WHERE work_id=? AND json_type(data,'$.id') IS NULL", work).next();
        return;
    }
    Query(db, R"(
        INSERT INTO source_info(work_id,data) VALUES(?,json_object('description',?))
        ON CONFLICT(work_id) DO UPDATE SET data=excluded.data WHERE json_type(data,'$.id') IS NULL)",
        work, clues.source.value("description").toString()).next();
}

void store(Database &db, qint64 root, qint64 generation, const Image &image)
{
    const auto &old = image.old;
    const auto &clues = image.clues;
    const bool manual = old.manualWork && old.hash == image.hash;
    const auto pid = clues.conflict ? QString() : clues.pid;
    const int page = manual ? old.page : pid.isEmpty() ? -1 : clues.page;
    const QString evidence = (clues.conflict ? "线索冲突\n" : QString()) + clues.evidence.join('\n');
    const auto work = manual ? old.manualWork : assignWork(db, pid, page, old.localId);
    if (old.localId && old.localId != work)
    {
        carryLocalMarks(db, old.id, work);
    }
    if (!clues.conflict && (!clues.source.isEmpty() || !old.sidecar.isEmpty()))
    {
        saveCompanion(db, work, clues, manual);
    }
    Query(db, "INSERT OR IGNORE INTO blob_content(sha256,bytes,format,width,height) VALUES(?,?,?,?,?)",
        image.hash, image.bytes, image.format, image.size.width(), image.size.height()).next();
    Query(db, R"(
        INSERT INTO file_location(root_id,path,path_key,stamp,sidecar,seen,work_id,page_no,manual,
                                  evidence,title,artist,metadata,content_id)
        VALUES(?,?,?,?,?,?,?,nullif(?,-1),?,?,?,?,?,(SELECT id FROM blob_content WHERE sha256=? AND bytes=?))
        ON CONFLICT(root_id,path_key) DO UPDATE SET path=excluded.path,stamp=excluded.stamp,
            sidecar=excluded.sidecar,seen=excluded.seen,work_id=excluded.work_id,page_no=excluded.page_no,
            manual=excluded.manual,evidence=excluded.evidence,title=excluded.title,artist=excluded.artist,
            metadata=excluded.metadata,content_id=excluded.content_id,status='ok')",
        root, image.relative, image.relative.toCaseFolded(), image.stamp, image.sidecar, generation, work,
        page, manual, evidence, clues.title, clues.artist, clues.metadata.join('\n'), image.hash, image.bytes).next();
    const auto file = old.id ? old.id : sqlite3_last_insert_rowid(db.handle());
    Query(db, "DELETE FROM hash_candidate WHERE file_id=?", file).next();
    if (!manual && !clues.conflict && page < 0)
    {
        Query(db, "INSERT INTO hash_candidate VALUES(?,?,?)", file, pid, evidence).next();
    }
}

void writeBatch(Database &db, qint64 root, qint64 generation, const QList<Image> &batch,
                ScanResult &result, ScanControl &control)
{
    Transaction tx(db);
    int processed = 0, skipped = 0;
    for (const auto &image : batch)
    {
        if (image.old.reuse)
        {
            Query(db, "UPDATE file_location SET seen=?,path=? WHERE id=?",
                generation, image.relative, image.old.id).next();
            ++skipped;
        }
        else if (image.valid)
        {
            store(db, root, generation, image);
            ++processed;
        }
        else
        {
            failed(result, image.relative);
            Query(db, "UPDATE file_location SET status='unreadable',seen=? WHERE id=?",
                generation, image.old.id).next();
        }
    }
    tx.commit();
    control.skipped += skipped;
    control.processed += processed;
}

// 等直接线索入库后再关联副本，避免遍历顺序决定未知文件的归属。推断结果不能反过来作为证据。
void matchCopies(Database &db, ScanControl &control)
{
    Query rows(db, R"(
        SELECT c.file_id,c.pid,c.evidence,f.content_id,CASE WHEN w.site='local' THEN w.id END,
               CASE WHEN w.site='pixiv' THEN w.external_id END,coalesce(f.page_no,-1),f.evidence
        FROM hash_candidate c JOIN file_location f ON f.id=c.file_id JOIN work w ON w.id=f.work_id)");
    while (!control.pause && rows.next())
    {
        Clues clues;
        clues.pid = rows.text(1);
        if (!rows.text(2).isEmpty())
        {
            clues.evidence << rows.text(2);
        }
        Query matches(db, R"(
            SELECT DISTINCT w.external_id,x.page
            FROM file_location f JOIN file_ref x ON x.file_id=f.id AND x.active=1 JOIN work w ON x.work_id=w.id
            WHERE content_id=? AND w.site='pixiv' AND NOT EXISTS
                (SELECT 1 FROM hash_candidate WHERE file_id=f.id)
            ORDER BY 1,2)", rows.number(3));
        while (matches.next())
        {
            clues.add("SHA-256 与长度", matches.text(), int(matches.number(1)));
        }
        const auto pid = clues.conflict ? QString() : clues.pid;
        const int page = clues.conflict ? -1 : clues.page;
        const auto evidence = (clues.conflict ? "线索冲突\n" : QString()) + clues.evidence.join('\n');
        // 没有新增证据的待识别图片无需再逐张开启写事务。
        if (pid == rows.text(5) && page == rows.number(6) && evidence == rows.text(7))
        {
            continue;
        }
        Transaction tx(db);
        const auto work = assignWork(db, pid, page, rows.number(4));
        carryLocalMarks(db, rows.number(), work);
        Query(db, "UPDATE file_location SET work_id=?,page_no=nullif(?,-1),evidence=? WHERE id=?",
            work, page, evidence, rows.number()).next();
        tx.commit();
    }
}
}

ScanResult previewPattern(const QString &path, const QString &pattern, ScanControl &control)
{
    ScanResult result;
    const auto regex = compilePattern(pattern);
    walk(path, control, result, [&](const Folder &folder)
    {
        for (const auto &file : folder.images)
        {
            if (control.pause)
            {
                break;
            }
            Clues clues;
            result.hits += readName(clues, file, regex);
            result.conflicts += clues.conflict;
            ++control.processed;
        }
    });
    return result;
}

QString findOrphans(Database &db, qint64 root, const QString &path, qint64 run, ScanControl &control)
{
    ScanResult result;
    Query(db, "DELETE FROM inspection_item WHERE run=? AND kind='orphan' AND item=?", run, root).next();
    walk(path, control, result, [&](const Folder &folder)
    {
        for (const auto &relative : folder.images)
        {
            if (control.pause)
            {
                break;
            }
            if (!Query(db, "SELECT 1 FROM file_location WHERE root_id=? AND path_key=?", root, relative.toCaseFolded()).next())
            {
                const auto name = QDir(path).filePath(relative);
                if (!Query(db, "SELECT 1 FROM media WHERE kind='export' AND stamp=?", fileStamp(name)).next())
                {
                    QImageReader reader(name);
                    const auto status = reader.read().isNull() ? "孤立文件无法解码" : "孤立文件";
                    Query(db, "INSERT INTO inspection_item(run,kind,item,status,detail) VALUES(?,'orphan',?,?,?)",
                        run, root, QString(status), name).next();
                }
            }
        }
    });
    return result.failures ? "目录读取不完整" : "ok";
}

ScanResult scanRoot(const QString &database, qint64 id, bool full, ScanControl &control)
{
    Database db(database);
    db.enableStatementCache();
    Root root;
    qint64 generation;
    qint64 resume = -1;
    {
        Query row(db, R"(
            SELECT path,identity,pattern,generation,state,full_scan
            FROM library_root JOIN scan_run ON id=root_id WHERE id=?)", id);
        if (!row.next())
        {
            throw std::runtime_error("未找到目录。");
        }
        root.path = row.text();
        root.identity = row.text(1);
        root.pattern = row.text(2);
        generation = row.number(3) + 1;
        if (!full && row.text(4) == "paused")
        {
            resume = row.number(3);
            full = row.number(5);
        }
    }
    Query(db, "UPDATE scan_run SET generation=?,state='scanning',full_scan=?,message='' WHERE root_id=? AND state<>'scanning'",
        generation, full, id).next();
    if (!sqlite3_changes(db.handle()))
    {
        throw std::runtime_error("该目录正在扫描。");
    }
    const QDir base(root.path);
    QSet<QString> exports;
    Query outputs(db, "SELECT stamp FROM media WHERE kind='export'");
    while (outputs.next())
    {
        exports.insert(outputs.text());
    }
    const auto pattern = compilePattern(root.pattern);
    ScanResult result;
    const auto online = [&]()
    {
        return directoryIdentity(root.path) == root.identity;
    };
    if (online())
    {
        QThreadPool readers;
        readers.setMaxThreadCount(localReadThreads());
        // 只保留两批任务。后一批读取原图时，扫描线程按遍历顺序提交前一批，跨小目录也能凑满批次。
        constexpr qsizetype batchSize = 64;
        QList<QFuture<Image>> pending;
        const auto commitBatch = [&]()
        {
            QList<Image> batch;
            batch.reserve(batchSize);
            while (!pending.isEmpty() && batch.size() < batchSize && !control.pause)
            {
                auto image = pending.takeFirst().takeResult();
                if (!exports.contains(image.stamp))
                {
                    batch.append(std::move(image));
                }
            }
            if (!control.pause && !batch.isEmpty())
            {
                if (!online())
                {
                    failed(result, root.path);
                    return;
                }
                writeBatch(db, id, generation, batch, result, control);
            }
        };
        walk(root.path, control, result, [&](Folder &folder)
        {
            folder.json.sort();
            const int errors = result.failures;
            const auto index = loadSidecars(readers, base, folder, pattern, result, control);
            if (!online())
            {
                failed(result, base.filePath(folder.relative));
                return;
            }
            // 无法读取的档案可能是唯一身份证据，不能把旧归属降级为文件名推测。
            if (errors != result.failures)
            {
                return;
            }
            for (const auto &relative : std::as_const(folder.images))
            {
                if (control.pause)
                {
                    break;
                }
                Image image;
                image.relative = relative;
                image.path = base.filePath(relative);
                lookup(db, id, image, full, resume);
                // 只传当前文件的线索。工作线程不持有数据库连接或整份目录索引。
                pending.append(QtConcurrent::run(&readers, [&, image = std::move(image),
                    entries = index.values(relative.toCaseFolded())]() mutable
                {
                    if (!control.pause)
                    {
                        image.stamp = fileStamp(image.path);
                    }
                    const auto &old = image.old;
                    const bool unchanged = !image.stamp.isEmpty() && image.stamp == old.stamp;
                    image.sidecar = sidecarKey(entries);
                    image.old.reuse = old.reuse && unchanged && image.sidecar == old.sidecar;
                    if (!image.old.reuse && !control.pause && !image.stamp.isEmpty() && !exports.contains(image.stamp))
                    {
                        // 只改了配套文件时重读内嵌线索，但不用再哈希整张原图。
                        if (unchanged && !full)
                        {
                            image.hash = old.hash;
                        }
                        image.valid = inspect(image, entries, pattern, control);
                    }
                    return std::move(image);
                }));
                if (pending.size() >= batchSize * 2)
                {
                    commitBatch();
                }
            }
        });
        while (!pending.isEmpty() && !control.pause)
        {
            commitBatch();
        }
        matchCopies(db, control);
    }
    Transaction tx(db);
    if (!online())
    {
        result.state = "offline";
        result.message = "目录离线或身份不符，已保留索引";
    }
    else if (control.pause)
    {
        result.state = "paused";
        result.message = "已暂停，可继续扫描";
    }
    else if (result.failures)
    {
        result.state = "incomplete";
        result.message += QString("，共 %1 项未核实").arg(result.failures);
    }
    else if (!control.processed && !control.skipped)
    {
        result.state = "empty";
        result.message = "未找到图片，请核实目录。已保留索引";
    }
    else
    {
        result.state = "ready";
        result.message = QString("扫描完成 · 处理 %1 张 · 跳过 %2 张").arg(control.processed.load()).arg(control.skipped.load());
        Query(db, "UPDATE file_location SET status='missing' WHERE root_id=? AND seen<>?", id, generation).next();
        Query(db, "UPDATE library_root SET last_success=? WHERE id=?", QDateTime::currentMSecsSinceEpoch(), id).next();
    }
    Query(db, "UPDATE scan_run SET state=?,message=? WHERE root_id=?", result.state, result.message, id).next();
    tx.commit();
    return result;
}
