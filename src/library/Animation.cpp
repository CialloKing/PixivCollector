#include "Animation.h"
#include "BatchDownloader.h"
#include "Content.h"
#include "Recognition.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>

namespace Ugoira
{
QString hash(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

Location table(const Media &media)
{
    auto file = media.file;
    file.relative += ".frames.json";
    file.hash = media.details.value("timelineHash").toString();
    file.stamp = media.details.value("timelineStamp").toString();
    file.bytes = media.details.value("timelineBytes").toInteger();
    return file;
}

Location cover(const Media &media)
{
    auto file = media.file;
    file.hash = media.details.value("cover").toString();
    file.relative = ".pixivcollector/covers/" + file.hash + ".png";
    file.stamp = media.details.value("coverStamp").toString();
    file.bytes = media.details.value("coverBytes").toInteger();
    return file;
}

Animation load(const Media &media, const std::atomic_bool *stop)
{
    const auto frames = table(media);
    if (media.kind != "ugoira" || !media.file.available() || !frames.available())
    {
        throw std::runtime_error("原帧 ZIP 或时间表离线、缺失或已更改。");
    }
    const auto zip = read(media.file.path());
    const auto timeline = read(frames.path(), true);
    if (hash(zip) != media.file.hash || hash(timeline) != frames.hash)
    {
        throw std::runtime_error("原帧 ZIP 或时间表摘要不符。");
    }
    return open(zip, timeline, stop);
}

Package save(Database &db, const Root &root, const QString &pid, const QString &relative,
    const QByteArray &zip, const QByteArray &timeline, const QString &source, const std::atomic_bool *stop,
    QJsonObject embedded)
{
    if (!validPid(pid))
    {
        throw std::invalid_argument("需要有效的 PID。");
    }
    Package result;
    auto &animation = result.animation;
    animation = open(zip, timeline, stop);
    auto package = zip;
    if (!embedded.isEmpty())
    {
        embedded.insert("frames", frames(timeline));
        embedded.insert("width", animation.size.width());
        embedded.insert("height", animation.size.height());
        package = animation.pack(QJsonDocument(embedded).toJson(QJsonDocument::Compact), stop);
    }
    QJsonObject metadata;
    if (source == "local")
    {
        auto data = QJsonDocument::fromJson(timeline).object();
        if (data.value("id").isDouble() && data.contains("frames"))
        {
            // ZIP 内嵌的 animation.json 与单独的作品元数据使用不同的字段名。
            data.insert("idNum", data.value("id"));
            data.insert("id", data.value("idNum").toVariant().toString());
            data.insert("type", 2);
            data.insert("original", data.value("originalSrc"));
            data.insert("regular", data.value("regularSrc"));
            data.insert("small", data.value("regularSrc"));
            data.insert("originalThumbnail", data.value("thumbnail"));
            data.insert("ugoiraInfo", data);
        }
        metadata = BatchDownloader::source(data);
        if (data.contains("idNum") && (metadata.value("id") != pid || metadata.value("type") != "ugoira"))
        {
            throw std::invalid_argument("动图元数据与确认的作品 PID 或类型不符。");
        }
        metadata.insert("id", pid);
        metadata.insert("type", "ugoira");
        metadata.insert("pageCount", 1);
        metadata.insert("fullWidth", animation.size.width());
        metadata.insert("fullHeight", animation.size.height());
        metadata.insert("ext", "zip");
        auto info = metadata.value("ugoiraInfo").toObject();
        info.insert("frames", frames(timeline));
        metadata.insert("ugoiraInfo", info);
    }
    auto &media = result.media;
    media.pid = pid;
    media.root = root.id;
    media.kind = "ugoira";
    media.preferred = true;
    auto &file = media.file;
    file.page = 0;
    file.root = root.path;
    file.identity = root.identity;
    file.status = "ok";
    file.bytes = package.size();
    file.hash = hash(package);
    file.size = animation.size;
    const auto digest = hash(timeline);
    file.relative = relative.isEmpty() ? ".pixivcollector/ugoira/" + pid + "_" + file.hash.left(16)
        + "_" + digest.left(16) + ".zip" : relative;
    QBuffer thumbnail;
    thumbnail.open(QIODevice::WriteOnly);
    if (!animation.image(0).scaled(QSize(640, 640), Qt::KeepAspectRatio, Qt::SmoothTransformation).save(&thumbnail, "PNG"))
    {
        throw std::runtime_error("无法生成动图预览。");
    }
    media.details.insert("cover", hash(thumbnail.data()));
    const auto dest = checkedPath(root, file.relative);
    const auto timing = checkedPath(root, table(media).relative);
    const auto poster = checkedPath(root, cover(media).relative);
    if (stop && *stop)
    {
        throw std::runtime_error("已取消");
    }
    storeBytes(dest, package);
    storeBytes(timing, timeline);
    storeBytes(poster, thumbnail.data());
    file.stamp = fileStamp(dest);
    media.details.insert("timelineStamp", fileStamp(timing));
    media.details.insert("timelineBytes", timeline.size());
    media.details.insert("timelineHash", digest);
    media.details.insert("coverStamp", fileStamp(poster));
    media.details.insert("coverBytes", thumbnail.size());
    media.details.insert("duration", animation.duration);
    media.details.insert("frames", animation.frames.size());
    media.details.insert("source", source);
    if (fileDigest(dest) != file.hash || fileDigest(timing) != digest)
    {
        throw std::runtime_error("原帧或时间表写入校验失败。");
    }
    Transaction tx(db);
    media.work = assignWork(db, pid, 0);
    Query existing(db, "SELECT id FROM media WHERE work_id=? AND kind='ugoira' AND root_id=? AND path=? AND sha256=?",
        media.work, root.id, file.relative, file.hash);
    if (existing.next())
    {
        media.id = existing.number();
        const auto details = QString::fromUtf8(QJsonDocument(media.details).toJson(QJsonDocument::Compact));
        Query(db, "UPDATE media SET stamp=?,details=? WHERE id=?", file.stamp, details, media.id).next();
        preferMedia(db, media);
    }
    else
    {
        media.id = recordMedia(db, media, root.id);
    }
    if (source == "local")
    {
        // 本地导入不覆盖已核验的站点资料。
        if (!Query(db, "SELECT 1 FROM source_info WHERE work_id=?", media.work).next())
        {
            saveSource(db, media.work, pid, metadata);
        }
        updateManifest(db, media.work, root.id);
    }
    tx.commit();
    file.id = -media.id;
    return result;
}
}
