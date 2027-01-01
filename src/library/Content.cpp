#include "Content.h"

#include <QCryptographicHash>
#include <QFile>

QString fileDigest(const QString &path)
{
    const auto stamp = fileStamp(path);
    QFile input(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (stamp.isEmpty() || !input.open(QIODevice::ReadOnly) || !hash.addData(&input)
        || input.error() != QFile::NoError || stamp != fileStamp(path))
    {
        throw std::runtime_error("文件不可读或校验期间发生变更。");
    }
    return QString::fromLatin1(hash.result().toHex());
}

bool verified(const Location &file)
{
    try
    {
        return file.available() && QFile(file.path()).size() == file.bytes
            && fileDigest(file.path()) == file.hash && file.available();
    }
    catch (const std::runtime_error &)
    {
        return false;
    }
}

void pinLocation(Database &db, qint64 file)
{
    // 多个 PID 可指向同一张图片，不能让复扫根据其中一份 JSON 重置归属。
    Query(db, "UPDATE file_location SET manual=1 WHERE id=?", file).next();
    Query(db, "DELETE FROM hash_candidate WHERE file_id=?", file).next();
}

int Copy::activeCount() const
{
    return int(std::count_if(refs.cbegin(), refs.cend(), [](const Reference &ref)
    {
        return ref.active;
    }));
}

QList<Copy> copies(Database &db, qint64 content)
{
    Query rows(db, R"(
        SELECT f.id,r.path,r.identity,f.path,f.stamp,f.status,b.sha256,b.width,b.height,b.bytes,-1,
            b.format,x.work_id,x.page,CASE WHEN w.site='pixiv' THEN w.external_id END,w.artist_id,x.active,
            (SELECT group_concat(DISTINCT kind) FROM work_origin WHERE work_id=x.work_id),
            (SELECT group_concat(version || ':' || preferred) FROM original WHERE file_id=f.id
                AND work_id=x.work_id AND page_no=x.page AND content_id=b.id)
        FROM file_location f JOIN library_root r ON r.id=f.root_id JOIN blob_content b ON b.id=f.content_id
        JOIN file_ref x ON x.file_id=f.id JOIN work w ON w.id=x.work_id
        WHERE f.content_id=? ORDER BY f.id,x.active DESC,x.work_id,x.page)", content);
    QList<Copy> result;
    while (rows.next())
    {
        if (result.isEmpty() || result.last().file.id != rows.number())
        {
            Copy item;
            item.file = readLocation(rows);
            item.content = content;
            item.format = rows.text(11);
            result << item;
        }
        Reference ref;
        ref.work = rows.number(12);
        ref.page = int(rows.number(13));
        ref.pid = rows.text(14);
        ref.artistId = rows.text(15);
        ref.active = rows.number(16);
        ref.source = rows.text(17);
        ref.versions = rows.text(18);
        result.last().refs << ref;
    }
    return result;
}

QList<qint64> duplicateContents(Database &db)
{
    Query rows(db, R"(
        SELECT f.content_id FROM file_location f JOIN file_ref x ON x.file_id=f.id
        WHERE f.status='ok' GROUP BY f.content_id HAVING count(*)>1 OR min(x.active)=0
        ORDER BY f.content_id DESC)");
    QList<qint64> result;
    while (rows.next())
    {
        result << rows.number();
    }
    return result;
}

QString exclusionReason(Database &db, const QString &pid, const QString &artist, int page)
{
    Query row(db, R"(
        SELECT kind FROM exclusion WHERE (kind='作品' AND value=?) OR (kind='画师' AND value=?)
            OR (kind='忽略页' AND value=? AND page=?) LIMIT 1)", pid, artist, pid, page);
    if (!row.next())
    {
        return QString();
    }
    return row.text() == "忽略页" ? "已忽略此页" : row.text() + "黑名单";
}
