#include "Archive.h"
#include "library/Animation.h"
#include "download/Input.h"
#include "library/Content.h"
#include "image/Tile.h"
#include "providers/Pixiv.h"

#include <QCryptographicHash>
#include <QDir>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QSaveFile>
#include <QRegularExpression>
#include <qt_windows.h>

namespace
{
using Network::Result;

QString sha(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

void sidecar(Database &db, const Root &root, qint64 work, const QString &target, QJsonObject info)
{
    const auto pid = info.value("id").toString();
    const auto path = target.left(target.lastIndexOf('/') + 1) + pid + ".json";
    Query(db, "INSERT OR IGNORE INTO manifest(work_id,root_id,path) VALUES(?,?,?)", work, root.id, path).next();
    Query saved(db, R"(
        SELECT m.path,m.hash,r.id,r.path,r.identity FROM manifest m JOIN library_root r ON r.id=m.root_id
        WHERE m.work_id=?)", work);
    saved.next();
    Root owner;
    owner.id = saved.number(2);
    owner.path = saved.text(3);
    owner.identity = saved.text(4);
    const auto dest = checkedPath(owner, saved.text());
    const auto previousHash = saved.text(1);
    // 不让读取清单的 WAL 快照跨过文件写入。其他页在此期间提交会使旧快照无法升级为写事务。
    saved.next();
    info.remove("saved");
    info.remove("followed");
    info.insert("schemaVersion", 1);
    info.insert("site", "pixiv");
    info.insert("sourceUrl", "https://www.pixiv.net/artworks/" + pid);
    QJsonObject artist;
    artist.insert("id", info.take("artistId"));
    artist.insert("name", info.take("artistName"));
    info.insert("artist", artist);
    Query files(db, R"(
        SELECT o.page_no,b.sha256,b.bytes,b.width,b.height,f.path,f.root_id,o.preferred
        FROM original o JOIN file_location f ON f.id=o.file_id AND f.content_id=o.content_id
        JOIN blob_content b ON b.id=o.content_id
        JOIN file_ref x ON x.file_id=f.id AND x.work_id=o.work_id AND x.page=o.page_no AND x.active=1
        WHERE o.work_id=? ORDER BY o.page_no,f.id)", work);
    QMap<int, QJsonArray> versions;
    while (files.next())
    {
        QJsonObject version;
        version.insert("sha256", files.text(1));
        version.insert("bytes", files.number(2));
        version.insert("width", files.number(3));
        version.insert("height", files.number(4));
        version.insert("relativePath", files.text(5));
        version.insert("rootId", QString::number(files.number(6)));
        version.insert("origin", "pixiv");
        version.insert("role", "original");
        version.insert("current", files.number(7) != 0);
        versions[int(files.number())].append(version);
    }
    QJsonArray pages;
    for (auto it = versions.begin(); it != versions.end(); ++it)
    {
        QJsonObject page;
        page.insert("index", it.key());
        page.insert("versions", it.value());
        pages.append(page);
    }
    info.insert("pages", pages);
    QJsonArray assets;
    for (const auto &item : ::versions(db, work))
    {
        auto details = item.details;
        details.remove("coverStamp");
        details.remove("timelineStamp");
        details.insert("role", item.kind);
        details.insert("id", item.id);
        details.insert("page", item.file.page);
        details.insert("sha256", item.file.hash);
        details.insert("bytes", item.file.bytes);
        details.insert("preferred", item.preferred);
        if (item.parent)
        {
            details.insert("parent", item.parent);
        }
        if (item.kind == "ugoira")
        {
            details.insert("timeline", Ugoira::table(item).relative);
        }
        details.insert("relativePath", item.parent ? QFileInfo(item.file.relative).fileName() : item.file.relative);
        assets.append(details);
    }
    if (!assets.isEmpty())
    {
        info.insert("media", assets);
    }
    const auto data = QJsonDocument(info).toJson();
    const auto hash = sha(data);
    const bool exists = QFileInfo::exists(dest);
    const auto old = exists ? fileDigest(dest) : QString();
    if (old != hash)
    {
        if (exists && old != previousHash)
        {
            throw std::runtime_error("同名 JSON 未由本程序登记或已被修改。");
        }
        QSaveFile output(dest);
        if (!output.open(QIODevice::WriteOnly) || output.write(data) != data.size() || !output.commit())
        {
            throw std::runtime_error("无法提交 JSON 档案。");
        }
    }
    Query(db, "UPDATE manifest SET hash=? WHERE work_id=?", hash, work).next();
}

void registerFile(Database &db, const Job &job, const Root &root, qint64 work, const QString &relative,
                  const QString &hash, const QString &version, const QSize &size, const QString &format)
{
    const auto path = checkedPath(root, relative);
    const auto stamp = fileStamp(path);
    const auto bytes = QFileInfo(path).size();
    if (stamp.isEmpty())
    {
        throw std::runtime_error("无法复查已归档原图。");
    }
    assignWork(db, job.pid, job.page);
    Query(db, "INSERT OR IGNORE INTO blob_content(sha256,bytes,format,width,height) VALUES(?,?,?,?,?)",
        hash, bytes, format, size.width(), size.height()).next();
    // 只恢复相同归属、相同内容的路径，不能改写已被手工分配给其他作品的文件记录。
    Query(db, R"(
        INSERT INTO file_location(root_id,path,path_key,stamp,sidecar,content_id,work_id,page_no,
            evidence,manual,title,artist,metadata,seen)
        VALUES(?,?,?,?,'',(SELECT id FROM blob_content WHERE sha256=? AND bytes=?),?,?,
            'Pixiv 原图校验',1,'','','',(SELECT generation FROM scan_run WHERE root_id=?))
        ON CONFLICT(root_id,path_key) DO UPDATE SET stamp=excluded.stamp,status='ok',seen=excluded.seen
        WHERE work_id=excluded.work_id AND page_no=excluded.page_no AND content_id=excluded.content_id)",
        root.id, relative, relative.toCaseFolded(), stamp, hash, bytes, work, job.page, root.id).next();
    if (!sqlite3_changes(db.handle()))
    {
        throw std::runtime_error("现有路径的索引归属冲突。");
    }
    Query(db, R"(
        INSERT OR REPLACE INTO original(work_id,page_no,version,file_id,content_id)
        SELECT work_id,page_no,?,id,content_id FROM file_location
        WHERE root_id=? AND path_key=?)", version, root.id, relative.toCaseFolded()).next();
    Query(db, R"(
        UPDATE file_ref SET active=1 WHERE work_id=? AND page=?
        AND file_id=(SELECT id FROM file_location WHERE root_id=? AND path_key=?))",
        work, job.page, root.id, relative.toCaseFolded()).next();
}

bool shareFile(Database &db, qint64 work, int page, const QString &version, const QString &hash,
               qint64 bytes, const QString &existing)
{
    Query row(db, "SELECT id FROM blob_content WHERE sha256=? AND bytes=?", hash, bytes);
    if (!row.next())
    {
        return false;
    }
    for (const auto &copy : copies(db, row.number()))
    {
        if (!copy.activeCount() || (!existing.isEmpty() && copy.file.path().compare(existing, Qt::CaseInsensitive))
            || !verified(copy.file))
        {
            continue;
        }
        const auto file = copy.file.id;
        Query(db, "INSERT OR IGNORE INTO page VALUES(?,?)", work, page).next();
        pinLocation(db, file);
        Query(db, "INSERT INTO file_ref(file_id,work_id,page) VALUES(?,?,?) "
            "ON CONFLICT(file_id,work_id,page) DO UPDATE SET active=1", file, work, page).next();
        Query(db, "INSERT OR REPLACE INTO original(work_id,page_no,version,file_id,content_id) VALUES(?,?,?,?,?)",
            work, page, version, file, copy.content).next();
        return true;
    }
    return false;
}

Result process(const Job &job, Transfer transfer, Database &db)
{
    Result result;
    Root root;
    root.id = job.run.root;
    QString relative, part, hash;
    QJsonObject page, info;
    qint64 work = 0;
    {
        Query row(db, R"(
            SELECT r.path,r.identity,p.target,p.part,p.digest,p.data,d.detail,w.id,s.state
            FROM task_page p JOIN discovery d USING(run,pid) JOIN task_run t ON t.id=p.run
            JOIN library_root r ON r.id=t.root_id JOIN scan_run s ON s.root_id=r.id
            JOIN work w ON w.site='pixiv' AND w.external_id=p.pid
            WHERE p.id=? AND p.run=? AND p.pid=? AND p.page=? AND r.id=? AND p.state='queued')",
            job.id, job.run.id, job.pid, job.page, root.id);
        if (!row.next())
        {
            throw std::runtime_error("下载项不再有效。");
        }
        root.path = row.text();
        root.identity = row.text(1);
        relative = row.text(2);
        part = row.text(3);
        hash = row.text(4);
        page = decode(row.text(5));
        info = decode(row.text(6));
        work = row.number(7);
        if (row.text(8) == "scanning" || directoryIdentity(root.path) != root.identity)
        {
            result.state = Result::Storage;
            result.message = "等待归档目录上线或扫描结束";
            result.seconds = 5;
            return result;
        }
    }
    const QUrl url(page.value("url").toString(), QUrl::StrictMode);
    const auto excluded = [&]()
    {
        const auto reason = exclusionReason(db, job.pid, info.value("artistId").toString(), job.page);
        if (reason.isEmpty())
        {
            return false;
        }
        Query(db, "UPDATE task_page SET state='skipped',selected=0,reason=? WHERE id=?", reason, job.id).next();
        return true;
    };
    if (excluded())
    {
        return result;
    }
    const auto version = page.value("version").toString();
    const bool animated = info.value("type") == "ugoira";
    if (!Pixiv::image(url) || url.path() != version || !QRegularExpression("^[a-f0-9]{32}$").match(part).hasMatch()
        || relative != targetName(job.run.options.value("pattern").toString(defaultPattern), info, page,
            job.run.options.value("today").toString()))
    {
        throw std::runtime_error("原图路径或来源与快照不符。");
    }
    bool reuse = false;
    qint64 package = 0;
    QByteArray timeline;
    if (animated)
    {
        QJsonObject meta;
        meta.insert("originalSrc", page.value("url"));
        meta.insert("frames", page.value("frames"));
        QJsonObject reply;
        reply.insert("body", meta);
        const auto validated = Pixiv::pages(info, reply).first().toObject();
        if (page.value("ext") != "zip" || validated.value("timelineHash") != page.value("timelineHash"))
        {
            throw std::runtime_error("动图时间表或目标扩展名与快照不符。");
        }
        timeline = QJsonDocument(page.value("frames").toArray()).toJson(QJsonDocument::Compact);
        for (const auto &asset : versions(db, work))
        {
            if (asset.kind == "ugoira" && asset.details.value("source") == version
                && asset.details.value("timelineHash") == page.value("timelineHash")
                && verified(asset.file) && verified(Ugoira::table(asset)))
            {
                package = asset.id;
                reuse = true;
                break;
            }
        }
    }
    else
    {
        Query known(db, R"(
            SELECT r.path,r.identity,f.path,f.stamp,b.sha256 FROM original o
            JOIN file_location f ON f.id=o.file_id AND f.content_id=o.content_id
            JOIN library_root r ON r.id=f.root_id JOIN blob_content b ON b.id=o.content_id
            JOIN file_ref x ON x.file_id=f.id AND x.work_id=o.work_id AND x.page=o.page_no AND x.active=1
            WHERE o.work_id=? AND o.page_no=? AND o.version=? AND f.status='ok')",
            work, job.page, version);
        if (known.next())
        {
            Location local;
            local.root = known.text();
            local.identity = known.text(1);
            local.relative = known.text(2);
            local.stamp = known.text(3);
            local.status = "ok";
            reuse = local.available() && fileDigest(local.path()) == known.text(4);
        }
    }
    static QMutex writer;
    const auto temp = checkedPath(root, "." + part + ".part");
    const auto dest = reuse ? QString() : checkedPath(root, relative);
    if (!reuse)
    {
        const auto key = "etag/" + QString::number(job.id);
        if (hash.isEmpty() || (!QFileInfo::exists(temp) && !QFileInfo::exists(dest)))
        {
            QByteArray etag;
            {
                Query bookmark(db, "SELECT value FROM download_setting WHERE key=?", key);
                if (bookmark.next())
                {
                    etag = bookmark.text().toLatin1();
                }
            }
            const auto proxy = Network::proxyFor(url, job.global, job.source);
            result = transfer(url, temp, proxy, *job.budget, etag, [&](const QByteArray &token)
            {
                Query(db, "INSERT OR REPLACE INTO download_setting VALUES(?,?)", key, QString::fromLatin1(token)).next();
            });
            if (result.state != Result::Success)
            {
                return result;
            }
            hash = fileDigest(temp);
        }
        const bool staged = QFileInfo::exists(temp);
        const auto path = staged ? temp : dest;
        const auto stamp = fileStamp(path);
        QImageReader reader(path);
        reader.setDecideFormatFromContent(true);
        const auto format = QString::fromLatin1(reader.format()).replace("jpeg", "jpg");
        const auto size = orientedSize(reader);
        const auto expected = page.value("bytes").toInteger(-1);
        if (stamp.isEmpty() || (!animated && (size.isEmpty() || format != QString(page.value("ext").toString()).replace("jpeg", "jpg")
            || (expected >= 0 && expected != QFileInfo(path).size()) || reader.read().isNull()))
            || fileStamp(path) != stamp || fileDigest(path) != hash)
        {
            Query(db, "DELETE FROM download_setting WHERE key=?", key).next();
            Query(db, "UPDATE task_page SET digest='' WHERE id=?", job.id).next();
            result.state = Result::Transient;
            result.message = "长度、解码或摘要校验失败";
            return result;
        }
        reader.setFileName(QString());
        if (job.budget->stop)
        {
            result.state = Result::Stopped;
            return result;
        }
        // 摘要先落库。改名后立即掉电，重启仍能识别属于本次操作的目标。
        Query(db, "UPDATE task_page SET digest=? WHERE id=?", hash, job.id).next();
        QMutexLocker lock(&writer);
        Transaction tx(db);
        if (excluded())
        {
            tx.commit();
            if (staged && fileStamp(temp) == stamp)
            {
                QFile::remove(temp);
            }
            return result;
        }
        checkedPath(root, relative);
        const bool exists = QFileInfo::exists(dest);
        if (exists && fileDigest(dest) != hash)
        {
            throw std::runtime_error("同名文件内容不同，已保留，请更改模板。");
        }
        if (animated)
        {
            tx.commit();
            const auto zip = Ugoira::read(path);
            if (Ugoira::hash(zip) != hash)
            {
                throw std::runtime_error("动图原包已变化。");
            }
            Ugoira::save(db, root, job.pid, relative, zip, timeline, version, &job.budget->stop);
        }
        else
        {
            reuse = shareFile(db, work, job.page, version, hash, QFileInfo(path).size(), exists ? dest : QString());
            if (!reuse)
            {
                if (!exists && (!staged || fileStamp(temp) != stamp
                    || !MoveFileW(QDir::toNativeSeparators(temp).toStdWString().c_str(),
                                  QDir::toNativeSeparators(dest).toStdWString().c_str())))
                {
                    throw std::runtime_error("移动原图失败，已保留临时文件。");
                }
                registerFile(db, job, root, work, relative, hash, version, size, format);
                reuse = staged && exists;
            }
            tx.commit();
        }
        Query(db, "DELETE FROM download_setting WHERE key=?", key).next();
        if (staged && (reuse || animated) && fileStamp(temp) == stamp)
        {
            QFile::remove(temp);
        }
    }
    QMutexLocker lock(&writer);
    // 只有经过磁盘校验的版本才能成为当前版本，也允许站点恢复先前的原图。
    if (package)
    {
        Transaction tx(db);
        Query(db, "UPDATE media SET preferred=0 WHERE work_id=? AND kind='ugoira'", work).next();
        Query(db, "UPDATE media SET preferred=1 WHERE id=?", package).next();
        tx.commit();
    }
    else if (!animated)
    {
        Transaction tx(db);
        Query(db, "UPDATE original SET preferred=0 WHERE work_id=? AND page_no=? AND preferred=1",
            work, job.page).next();
        Query(db, "UPDATE original SET preferred=1 WHERE work_id=? AND page_no=? AND version=?",
            work, job.page, version).next();
        tx.commit();
    }
    QString state = reuse ? "reused" : "stored";
    if (job.run.options.value("sidecar").toBool(true))
    {
        try
        {
            sidecar(db, root, work, relative, info);
        }
        catch (const std::exception &e)
        {
            state = "repair";
            result.message = "档案待修复 · " + QString::fromUtf8(e.what());
        }
    }
    Query(db, "UPDATE task_page SET state=?,message=? WHERE id=?", state, result.message, job.id).next();
    return result;
}
}

Network::Result archive(const Job &job, Transfer transfer)
{
    try
    {
        Database db(job.database);
        return process(job, transfer, db);
    }
    catch (const std::exception &e)
    {
        Network::Result result;
        result.state = Network::Result::Failed;
        result.message = QString::fromUtf8(e.what());
        return result;
    }
}
