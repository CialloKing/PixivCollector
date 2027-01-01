#include "Media.h"
#include "Content.h"

#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QTemporaryFile>

QString checkedPath(const Root &root, const QString &relative)
{
    if (directoryIdentity(root.path) != root.identity || root.identity.isEmpty()
        || QDir::isAbsolutePath(relative) || relative.contains(':') || relative.contains('\\')
        || relative.split('/').contains("..") || QDir::cleanPath(relative) != relative)
    {
        throw std::runtime_error("目录离线或路径越界。");
    }
    auto parts = relative.split('/');
    const auto name = parts.takeLast();
    QDir current(root.path);
    for (const auto &part : parts)
    {
        const auto path = current.filePath(part);
        // 其他下载线程可能刚刚创建了同一画师目录，最终以目录身份为准。
        if (!current.exists(part))
        {
            current.mkdir(part);
        }
        if (directoryIdentity(path).isEmpty())
        {
            throw std::runtime_error("归档路径不可写或含目录链接。");
        }
        current.setPath(path);
    }
    return current.filePath(name);
}

Root writableRoot(Library &library)
{
    for (const auto &root : library.roots())
    {
        if (root.writable && root.online && root.state != "scanning")
        {
            return root;
        }
    }
    throw std::runtime_error("请设置在线、未扫描的默认归档目录。");
}

void storeBytes(const QString &dest, const QByteArray &bytes)
{
    QTemporaryFile temp(dest + ".XXXXXX");
    if (!temp.open() || temp.write(bytes) != bytes.size() || !temp.flush())
    {
        throw std::runtime_error("临时文件写入失败。");
    }
    temp.close();
    // 同目录改名，不覆盖用户已有的文件。仅在内容相同时复用。
    if (temp.rename(dest))
    {
        temp.setAutoRemove(false);
    }
    else if (!QFileInfo::exists(dest) || fileDigest(dest) != fileDigest(temp.fileName()))
    {
        throw std::runtime_error("目标冲突或写入失败，原文件保留。");
    }
}

void preferMedia(Database &db, const Media &media)
{
    Query(db, "UPDATE media SET preferred=0 WHERE work_id=? AND kind=? AND page=?",
        media.work, media.kind, media.file.page).next();
    if (media.id)
    {
        Query(db, "UPDATE media SET preferred=1 WHERE id=? AND work_id=? AND kind=? AND page=?",
            media.id, media.work, media.kind, media.file.page).next();
    }
}

qint64 recordMedia(Database &db, const Media &media, qint64 root)
{
    const auto &file = media.file;
    const auto stamp = fileStamp(file.path());
    if (stamp.isEmpty() || file.hash.isEmpty() || stamp != file.stamp)
    {
        throw std::runtime_error("文件已变化，请重新核实。");
    }
    const auto details = QString::fromUtf8(QJsonDocument(media.details).toJson(QJsonDocument::Compact));
    Query(db, R"(
        INSERT INTO media(work_id,page,kind,parent,root_id,path,stamp,sha256,bytes,width,height,details,created)
        VALUES(?,?,?,nullif(?,0),nullif(?,0),?,?,?,?,?,?,?,?))",
        media.work, file.page, media.kind, media.parent, root, file.relative, stamp, file.hash,
        QFileInfo(file.path()).size(), file.size.width(), file.size.height(), details,
        QDateTime::currentMSecsSinceEpoch()).next();
    auto saved = media;
    saved.id = sqlite3_last_insert_rowid(db.handle());
    if (media.preferred)
    {
        preferMedia(db, saved);
    }
    return saved.id;
}

QString Media::label() const
{
    const auto source = kind == "backup" ? details.value("site").toString() + " #" + details.value("post").toString()
        : kind == "ugoira" ? "Ugoira 原帧" : "导出 · " + details.value("format").toString();
    return QString("p%1 · %2 · %3").arg(file.page).arg(source, file.relative.section('/', -1))
        + (preferred ? " · 首选" : "");
}

QList<Media> versions(Database &db, qint64 work)
{
    // 单件作品查看和归档时直接按 work_id 查索引，避免可选条件中的 OR 退化成全表扫描。
    static const QByteArray select = R"(
        SELECT -m.id,r.path,r.identity,m.path,m.stamp,'ok',m.sha256,m.width,m.height,m.bytes,m.page,
               m.work_id,m.kind,m.details,m.preferred,m.parent,w.external_id,m.root_id
        FROM media m LEFT JOIN library_root r ON r.id=m.root_id JOIN work w ON w.id=m.work_id
    )";
    static const QByteArray order = " ORDER BY m.page,m.preferred DESC,m.id DESC";
    static const auto single = select + " WHERE m.work_id=?" + order;
    static const auto all = select + order;
    auto rows = work ? Query(db, single.constData(), work) : Query(db, all.constData());
    QList<Media> result;
    while (rows.next())
    {
        auto &media = result.emplaceBack();
        media.file = readLocation(rows);
        media.id = -media.file.id;
        media.work = rows.number(11);
        media.kind = rows.text(12);
        media.details = rows.json(13).object();
        media.preferred = rows.number(14);
        media.parent = rows.number(15);
        media.pid = rows.text(16);
        media.root = rows.number(17);
        media.file.evidence = media.label() + "\n" + media.details.value("evidence").toString();
    }
    return result;
}

QList<Location> readingFiles(Library &library, qint64 work)
{
    auto result = library.locations(work);
    for (const auto &version : versions(library.database(), work))
    {
        if (version.kind != "backup" || !version.file.available())
        {
            continue;
        }
        auto it = std::find_if(result.begin(), result.end(), [&](const Location &file)
        {
            return file.page < 0 || file.page >= version.file.page;
        });
        if (it == result.end() || it->page != version.file.page || (it->id > 0 && version.preferred)
            || !it->available())
        {
            result.insert(it, version.file);
        }
    }
    return result;
}
