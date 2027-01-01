#include "Statistics.h"
#include "Animation.h"

#include <QDateTime>
#include <QSet>
#include <numeric>

void recordVisit(Database &db, qint64 work)
{
    // 历史写入失败不应打断已有的阅读或播放。
    try
    {
        Query(db, "INSERT OR REPLACE INTO visit VALUES(?,?)", work, QDateTime::currentMSecsSinceEpoch()).next();
    }
    catch (const std::exception &e)
    {
        qWarning("浏览历史未保存：%s", e.what());
    }
}

Statistics statistics(Library &library)
{
    return statistics(library, library.gallery());
}

Statistics statistics(Library &library, const Gallery &gallery)
{
    Statistics result;
    auto &db = library.database();
    const auto issue = [&](const QString &kind, const QString &subject, const QString &detail)
    {
        ++result.health[kind];
        result.issues.emplaceBack(kind, subject, detail);
    };
    QHash<qint64, QString> names;
    for (const auto &card : gallery.cards)
    {
        ++result.works;
        result.pages += card.pages;
        const auto day = QDateTime::fromMSecsSinceEpoch(card.added).date().toString(Qt::ISODate);
        ++result.days[day];
        ++result.months[day.left(7)];
        ++result.years[day.left(4)];
        const auto uid = card.source.value("artistId").toString();
        if (!card.artist.isEmpty() || !uid.isEmpty())
        {
            ++result.artists[uid.isEmpty() ? card.artist : card.artist + " · " + uid];
        }
        auto tags = card.tags + card.marks.tags;
        tags.removeDuplicates();
        for (const auto &tag : tags)
        {
            ++result.tags[tag];
        }
        if (card.pending)
        {
            issue("待识别", card.name(), card.cover.path());
        }
        if (card.incomplete())
        {
            issue("缺页", card.name(), QString("原图 %1 / %2").arg(card.present).arg(card.total()));
        }
        if (!card.marks.hidden && card.files)
        {
            names.insert(card.id, card.name());
            if (result.recent.size() < 12)
            {
                result.recent.emplaceBack(card.id, card.name());
            }
            if (card.cover.status == "ok")
            {
                result.readable.emplaceBack(card.id, card.name());
            }
        }
    }
    Query history(db, "SELECT work_id FROM visit ORDER BY viewed DESC,work_id DESC");
    while (result.viewed.size() < 12 && history.next())
    {
        if (names.contains(history.number()))
        {
            result.viewed.emplaceBack(history.number(), names.value(history.number()));
        }
    }
    for (const auto &root : library.roots())
    {
        if (!root.online)
        {
            issue("离线", root.path, "请核对卷和目录身份");
        }
    }

    // 先按文件身份合并硬链接和共享引用，再按摘要核算独立副本。
    QSet<QString> stamps, digests;
    const auto count = [&](const Location &file, const QString &format)
    {
        if (file.stamp.isEmpty() || stamps.contains(file.stamp))
        {
            return;
        }
        stamps.insert(file.stamp);
        ++result.files;
        result.bytes += file.bytes;
        const auto volume = file.root.section('/', 0, 0) + " · 卷 " + file.stamp.section(':', 0, 0);
        result.volumes[volume] += file.bytes;
        if (digests.contains(file.hash))
        {
            result.redundant += file.bytes;
        }
        digests.insert(file.hash);
        if (!format.isEmpty())
        {
            ++result.formats[format.toUpper()];
            const int w = file.size.width();
            const int h = file.size.height();
            if (w > 0 && h > 0)
            {
                ++result.sizes[QString("%1 × %2").arg(w).arg(h)];
                const auto divisor = std::gcd(w, h);
                ++result.ratios[QString("%1 : %2").arg(w / divisor).arg(h / divisor)];
            }
        }
    };
    Query files(db, R"(
        SELECT f.id,r.path,r.identity,f.path,f.stamp,f.status,b.sha256,b.width,b.height,b.bytes,
            coalesce(f.page_no,-1),b.format
        FROM file_location f JOIN blob_content b ON b.id=f.content_id JOIN library_root r ON r.id=f.root_id
        WHERE EXISTS(SELECT 1 FROM file_ref x WHERE x.file_id=f.id AND x.active))");
    while (files.next())
    {
        const auto file = readLocation(files);
        if (file.status != "ok")
        {
            issue(file.status == "missing" ? "缺失" : "不可读", file.relative, file.path());
            continue;
        }
        count(file, files.text(11));
    }
    for (const auto &asset : versions(db))
    {
        if (asset.kind != "export")
        {
            count(asset.file, asset.kind == "ugoira" ? "Ugoira" : asset.file.relative.section('.', -1));
            if (asset.kind == "ugoira")
            {
                count(Ugoira::table(asset), QString());
            }
        }
    }
    Query unavailable(db, R"(
        SELECT w.external_id,a.uid,a.state,a.evidence FROM availability a JOIN work w ON w.id=a.work_id
        WHERE a.id IN (SELECT max(id) FROM availability GROUP BY uid,work_id)
        AND a.state IN ('已删除','疑似删除','画师不可用','访问受限'))");
    while (unavailable.next())
    {
        issue("失效或受限", "PID " + unavailable.text(), "账号 " + unavailable.text(1) + " · "
            + unavailable.text(2) + " · " + unavailable.text(3));
    }
    Query downloads(db, R"(SELECT sum(received),sum(state IN ('stored','reused')),
        sum(state IN ('failed','repair')) FROM task_page)");
    downloads.next();
    result.received = downloads.number();
    result.successful = downloads.number(1);
    result.failed = downloads.number(2);
    return result;
}
