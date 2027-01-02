#include "Archive.h"
#include "library/Animation.h"
#include "library/BatchDownloader.h"
#include "download/Input.h"
#include "library/Content.h"
#include "image/Tile.h"
#include "image/Convert.h"
#include "providers/Pixiv.h"

#include <QDir>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QRegularExpression>
#include <QSemaphore>
#include <QtConcurrentRun>
#include <qt_windows.h>

namespace
{
using Network::Result;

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
        || relative != targetName(job.run.options.value("pattern").toString(legacyPattern), info, page,
            job.run.options.value("today").toString()))
    {
        throw std::runtime_error("原图路径或来源与快照不符。");
    }
    bool reuse = false;
    Ugoira::Package package;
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
                package.media = asset;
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
            if (job.budget->stop)
            {
                result.state = Result::Stopped;
                return result;
            }
            // 复用已校验的原图、补登记和配套文件修复都无需占用联网名额。
            result.resumeAt = Tasks::reserveDownload(db, job.run.id, job.pid);
            if (result.resumeAt)
            {
                result.state = Result::Deferred;
                return result;
            }
            result = transfer(url, temp, proxy, *job.budget, etag, [&](const QByteArray &token)
            {
                Query(db, "INSERT OR REPLACE INTO download_setting VALUES(?,?)", key, QString::fromLatin1(token)).next();
            });
            if (result.state != Result::Success)
            {
                return result;
            }
            // 完整响应已边传输边计算摘要。下方仍需独立复读磁盘，核对接收内容与实际文件。
            hash = result.sha256.isEmpty() ? fileDigest(temp) : result.sha256;
        }
        const bool staged = QFileInfo::exists(temp);
        const auto path = staged ? temp : dest;
        const auto stamp = fileStamp(path);
        QSize size;
        QString format;
        bool invalid = false;
        QFuture<QString> digest;
        if (!animated)
        {
            QImageReader reader(path);
            reader.setDecideFormatFromContent(true);
            format = QString::fromLatin1(reader.format()).replace("jpeg", "jpg");
            size = orientedSize(reader);
            const auto expected = page.value("bytes").toInteger(-1);
            const auto bytes = QFileInfo(path).size();
            invalid = size.isEmpty() || format != QString(page.value("ext").toString()).replace("jpeg", "jpg")
                || (expected >= 0 && expected != bytes);
            // 大图解码与独立复读磁盘可以重叠。最多借用两个后台线程，满载时直接在下载线程校验。
            static QSemaphore available(qBound(0, QThread::idealThreadCount() / 4, 2));
            if (!invalid && !stamp.isEmpty() && bytes >= 1024 * 1024 && available.tryAcquire())
            {
                digest = QtConcurrent::run([path, slot = QSemaphoreReleaser(available)]()
                {
                    return fileDigest(path);
                });
            }
            invalid = invalid || reader.read().isNull();
        }
        // 即使解码失败也要等待读盘任务退出，下一轮重试才能安全地改写临时文件。
        if (digest.isValid())
        {
            try
            {
                const auto diskHash = digest.takeResult();
                invalid = invalid || diskHash != hash;
            }
            catch (const QUnhandledException &error)
            {
                std::rethrow_exception(error.exception());
            }
        }
        else if (!invalid && !stamp.isEmpty())
        {
            invalid = fileDigest(path) != hash;
        }
        if (stamp.isEmpty() || invalid || fileStamp(path) != stamp)
        {
            Query(db, "DELETE FROM download_setting WHERE key=?", key).next();
            Query(db, "UPDATE task_page SET digest='' WHERE id=?", job.id).next();
            result.state = Result::Transient;
            result.message = "长度、解码或摘要校验失败";
            return result;
        }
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
        // 动图可能加入时间表，目标冲突由 storeBytes 按最终包的摘要判断。
        if (!animated && exists && fileDigest(dest) != hash)
        {
            throw std::runtime_error("同名文件内容不同，已保留，请更改模板。");
        }
        if (animated)
        {
            tx.commit();
            try
            {
                const auto zip = Ugoira::read(path);
                if (Ugoira::hash(zip) != hash)
                {
                    throw std::runtime_error("动图原包已变化。");
                }
                const auto embedded = job.run.options.value("embedTimeline").toBool(true)
                    ? BatchDownloader::animationInfo(info) : QJsonObject();
                package = Ugoira::save(db, root, job.pid, relative, zip, timeline, version, &job.budget->stop, embedded);
            }
            catch (const std::exception &)
            {
                if (job.budget->stop)
                {
                    result.state = Result::Stopped;
                    return result;
                }
                // 重试损坏的 ZIP 必须重新传输，不能一直复用已失败的临时包。
                Query(db, "DELETE FROM download_setting WHERE key=?", key).next();
                Query(db, "UPDATE task_page SET digest='' WHERE id=?", job.id).next();
                throw;
            }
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
    if (animated && reuse)
    {
        Transaction tx(db);
        preferMedia(db, package.media);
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
    const auto &options = job.run.options;
    QString conversionError;
    if (animated && !options.value("ugoiraFormats").toArray().isEmpty())
    {
        // 编码可能耗时几分钟，原包已提交，不能占用其他作品的归档锁。
        lock.unlock();
        try
        {
            Ugoira::convertDownload(db, package, root, relative, options.value("ugoiraFormats"), job.budget->stop, job.scratch);
        }
        catch (const std::exception &e)
        {
            if (job.budget->stop)
            {
                result.state = Result::Stopped;
                return result;
            }
            conversionError = QString::fromUtf8(e.what());
        }
        lock.relock();
    }
    const bool json = options.value("sidecar").toBool(true);
    const bool txt = options.value("description").toBool();
    QString stem;
    if (json || txt)
    {
        // p0 可能被筛掉，仍按作品首页生成同一份配套文件，避免完成顺序影响命名。
        Query first(db, "SELECT target FROM task_page WHERE run=? AND pid=? AND page=0", job.run.id, job.pid);
        if (!first.next())
        {
            throw std::runtime_error("缺少作品首页路径。");
        }
        const auto path = first.text();
        stem = path.left(path.lastIndexOf('.'));
        const auto id = job.pid + "_p0";
        const auto pos = stem.indexOf(id);
        if (pos >= 0)
        {
            stem.replace(pos, id.size(), job.pid);
        }
    }
    if (json)
    {
        try
        {
            Transaction tx(db);
            writeManifest(db, root, work, relative, info, stem);
            tx.commit();
        }
        catch (const std::exception &e)
        {
            state = "repair";
            result.message = "档案待修复 · " + QString::fromUtf8(e.what());
        }
    }
    if (txt && !info.value("description").toString().isEmpty()
        && !Query(db, "SELECT 1 FROM task_page WHERE run=? AND pid=? AND state IN ('stored','reused')",
            job.run.id, job.pid).next())
    {
        const auto text = BatchDownloader::descriptionText(info.value("description").toString());
        const bool links = text.contains("https://") || text.contains("http://");
        const auto path = checkedPath(root, stem + (links ? "-简介-links.txt" : "-简介.txt"));
        try
        {
            storeBytes(path, text.toUtf8());
        }
        catch (const std::exception &e)
        {
            // TXT 冲突走任务重试。原图已登记，重试只需验证并复用。
            state = "failed";
            result.message += "简介写入失败 · " + QString::fromUtf8(e.what());
        }
    }
    if (!conversionError.isEmpty())
    {
        state = "failed";
        result.message = "动图 ZIP 已保存，转换失败 · " + conversionError
            + (result.message.isEmpty() ? QString() : " · " + result.message);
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
