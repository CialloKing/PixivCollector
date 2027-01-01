#include "Animation.h"
#include "BatchDownloader.h"
#include "Content.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>

QJsonArray manifestPages(Database &db, qint64 work, bool legacy)
{
    Query files(db, R"(
        SELECT o.page_no,b.sha256,b.bytes,b.width,b.height,f.path,f.root_id,o.preferred,o.version
        FROM original o JOIN file_location f ON f.id=o.file_id AND f.content_id=o.content_id
        JOIN blob_content b ON b.id=o.content_id
        JOIN file_ref x ON x.file_id=f.id AND x.work_id=o.work_id AND x.page=o.page_no AND x.active=1
        WHERE o.work_id=? ORDER BY o.page_no,f.id)", work);
    QMap<int, QJsonArray> byPage;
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
        if (!legacy)
        {
            version.insert("version", files.text(8));
        }
        version.insert("current", files.number(7) != 0);
        byPage[int(files.number())].append(version);
    }
    QJsonArray pages;
    for (auto it = byPage.begin(); it != byPage.end(); ++it)
    {
        QJsonObject page;
        page.insert("index", it.key());
        page.insert("versions", it.value());
        pages.append(page);
    }
    return pages;
}

void writeManifest(Database &db, const Root &root, qint64 work, const QString &target, QJsonObject info,
    const QString &stem)
{
    const auto pid = info.value("id").toString();
    const auto path = (stem.isEmpty() ? target.left(target.lastIndexOf('/') + 1) + pid : stem) + "-meta.json";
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
    saved.next();
    const auto pages = manifestPages(db, work);
    if (!pages.isEmpty())
    {
        const auto first = pages.first().toObject();
        info.insert("pageCount", qMax(info.value("pageCount").toInt(), pages.last().toObject().value("index").toInt() + 1));
        if (first.value("index") == 0 && !info.value("fullWidth").toInt())
        {
            const auto file = first.value("versions").toArray().first().toObject();
            info.insert("fullWidth", file.value("width"));
            info.insert("fullHeight", file.value("height"));
        }
    }
    const auto dataForDownloader = BatchDownloader::result(info);
    if (!dataForDownloader.isEmpty())
    {
        info = dataForDownloader;
    }
    else
    {
        // 本地作品编号可能超过 JavaScript 的精确整数范围，仍需保留可重建的档案。
        info.remove("saved");
        info.remove("followed");
        QJsonObject artist;
        artist.insert("id", info.take("artistId"));
        artist.insert("name", info.take("artistName"));
        info.insert("artist", artist);
    }
    info.insert("schemaVersion", 1);
    info.insert("site", "pixiv");
    info.insert("sourceUrl", "https://www.pixiv.net/artworks/" + pid);
    info.insert("pages", pages);
    QJsonArray assets;
    for (const auto &item : versions(db, work))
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
        if (item.root)
        {
            details.insert("rootId", QString::number(item.root));
        }
        if (item.parent)
        {
            details.insert("parent", item.parent);
            details.insert("width", item.file.size.width());
            details.insert("height", item.file.size.height());
        }
        if (item.kind == "ugoira")
        {
            details.insert("timeline", Ugoira::table(item).relative);
        }
        details.insert("relativePath", item.root ? item.file.relative : QFileInfo(item.file.relative).fileName());
        assets.append(details);
    }
    if (!assets.isEmpty())
    {
        info.insert("media", assets);
    }
    const auto data = QJsonDocument(info).toJson();
    const auto hash = Ugoira::hash(data);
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

void updateManifest(Database &db, qint64 work, qint64 root)
{
    // 在调用方的写事务内刷新，避免两个并发导出互相覆盖档案。
    Query row(db, R"(
        SELECT w.external_id,s.data,coalesce(m.root_id,?),EXISTS(
            SELECT 1 FROM media WHERE work_id=w.id AND kind='ugoira')
        FROM work w LEFT JOIN source_info s ON s.work_id=w.id
        LEFT JOIN manifest m ON m.work_id=w.id WHERE w.id=? AND w.site='pixiv')", root, work);
    if (!row.next() || !row.number(2))
    {
        return;
    }
    Root owner;
    owner.id = row.number(2);
    auto info = QJsonDocument::fromJson(row.text(1).toUtf8()).object();
    info.insert("id", row.text());
    if (row.number(3))
    {
        info.insert("type", "ugoira");
    }
    writeManifest(db, owner, work, ".pixivcollector/manifests/", info);
}
