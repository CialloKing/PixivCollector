#include "Booru.h"
#include "library/Content.h"
#include "library/Recognition.h"
#include "image/Tile.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrlQuery>

namespace Booru
{
QNetworkRequest search(const QString &site, const QString &pid, const QString &user, const QString &key)
{
    const bool dan = site == "Danbooru";
    if ((!dan && site != "Gelbooru") || !validPid(pid) || user.isEmpty() != key.isEmpty()
        || (!dan && !user.isEmpty() && !validPid(user)) || user.contains(':'))
    {
        throw std::invalid_argument("检查来源、PID 及本站的账号与 API Key。");
    }
    QUrl url(dan ? "https://danbooru.donmai.us/posts.json" : "https://gelbooru.com/index.php?page=dapi&s=post&q=index&json=1");
    QUrlQuery query(url);
    query.addQueryItem("limit", "50");
    query.addQueryItem("tags", (dan ? "pixiv:" : "source:https://www.pixiv.net/artworks/") + pid);
    if (!dan && !key.isEmpty())
    {
        query.addQueryItem("user_id", user);
        query.addQueryItem("api_key", QString::fromLatin1(QUrl::toPercentEncoding(key)));
    }
    url.setQuery(query);
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", "PixivCollector/" + QCoreApplication::applicationVersion().toUtf8() + (dan && !user.isEmpty() ?
        " (by " + user.toUtf8() + " on Danbooru)" : QByteArray()));
    if (dan && !key.isEmpty())
    {
        request.setRawHeader("Authorization", "Basic " + (user + ":" + key).toUtf8().toBase64());
    }
    return request;
}

namespace
{
bool allowed(const QString &site, const QUrl &url)
{
    const auto domain = site == "Danbooru" ? "donmai.us" : "gelbooru.com";
    return url.isValid() && url.scheme() == "https" && url.port(443) == 443 && url.userInfo().isEmpty()
        && (url.host() == domain || url.host().endsWith(QString(".") + domain));
}

void identify(Clues &clues, const QUrl &source)
{
    if (source.scheme() != "https" && source.scheme() != "http")
    {
        return;
    }
    if (source.host() == "www.pixiv.net" || source.host() == "pixiv.net")
    {
        static const QRegularExpression link(R"(^/(?:[a-z]{2}/)?artworks/(\d+)/?$)");
        clues.add("作品链接", link.match(source.path()).captured(1), -1);
        if (source.path() == "/member_illust.php")
        {
            clues.add("作品链接", QUrlQuery(source).queryItemValue("illust_id"), -1);
        }
    }
    else if (source.host().endsWith(".pximg.net"))
    {
        static const QRegularExpression name(R"(^(\d+)_p(\d{1,4})(?:_[a-zA-Z0-9]+)?\.[a-zA-Z]+$)");
        const auto match = name.match(source.fileName());
        if (match.hasMatch())
        {
            clues.add("来源文件名", match.captured(1), match.captured(2).toInt());
        }
    }
}
}

Results parse(const QString &site, const QString &pid, int status, const QByteArray &data)
{
    Results results;
    const bool dan = site == "Danbooru";
    const auto doc = QJsonDocument::fromJson(data);
    const auto root = doc.object();
    const auto posts = dan ? doc.array() : root.value("post").toArray();
    const auto reason = root.value("reason").toString().toLower();
    if (status == 401 || status == 403 || reason.contains("auth") || reason.contains("api key")
        || (status == 200 && data.trimmed().toLower().startsWith("you must be logged in")))
    {
        results.status = "需认证或权限不足";
    }
    else if (status == 429 || reason.contains("rate limit"))
    {
        results.status = "限流";
    }
    else if (status != 200 || (dan ? !doc.isArray() : !root.value("post").isArray()
        && root.value("@attributes").toObject().value("count").toVariant().toString() != "0"))
    {
        results.status = "接口不可用";
    }
    else
    {
        results.status = "无结果";
        for (const auto &entry : posts)
        {
            const auto item = entry.toObject();
            Candidate c;
            c.site = site;
            c.post = item.value("id").toVariant().toString();
            Clues clues;
            if (dan)
            {
                clues.add("pixiv_id", item.value("pixiv_id").toVariant().toString(), -1);
            }
            const QUrl source(item.value("source").toString(), QUrl::StrictMode);
            identify(clues, source);
            // Gelbooru 的 pid 指查询分页，站内 id 也不能充当 Pixiv 的页号。
            if (!validPid(c.post) || clues.conflict || clues.pid != pid)
            {
                continue;
            }
            c.pid = pid;
            c.page = clues.page;
            c.evidence = clues.evidence.join("；") + (c.page < 0 ? " · 页码待核实" : " · 作品与页码匹配");
            if (source.scheme() == "https" || source.scheme() == "http")
            {
                c.source = source.toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment);
                if (source.path() == "/member_illust.php" && QUrlQuery(source).queryItemValue("illust_id") == pid)
                {
                    c.source += "?illust_id=" + pid;
                }
            }
            c.size = QSize(item.value(dan ? "image_width" : "width").toVariant().toInt(),
                item.value(dan ? "image_height" : "height").toVariant().toInt());
            const QUrl file(item.value("file_url").toString(), QUrl::StrictMode);
            if (allowed(site, file))
            {
                c.file = file;
            }
            results.items.append(c);
        }
        if (!results.items.isEmpty())
        {
            results.status = QString("%1 个候选").arg(results.items.size());
        }
    }
    return results;
}

QString accept(Library &library, const Candidate &c, int page, bool preferred, const QByteArray &bytes)
{
    auto &db = library.database();
    Query work(db, "SELECT w.id,s.data FROM work w LEFT JOIN source_info s ON s.work_id=w.id "
        "WHERE w.site='pixiv' AND w.external_id=?", c.pid);
    if (!work.next() || !validPid(c.pid) || !validPid(c.post) || !allowed(c.site, c.file)
        || (c.site != "Danbooru" && c.site != "Gelbooru"))
    {
        throw std::invalid_argument("来源或作品不符。");
    }
    Media media;
    media.kind = "backup";
    media.work = work.number();
    const int count = QJsonDocument::fromJson(work.text(1).toUtf8()).object().value("pageCount").toInt();
    work.next();
    if (page < 0 || page >= 10000 || (count && page >= count) || (c.page >= 0 && c.page != page))
    {
        throw std::invalid_argument("请核对页号及来源证据。");
    }
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const auto format = reader.format();
    auto &file = media.file;
    file.size = orientedSize(reader);
    if ((format != "jpeg" && format != "png" && format != "gif" && format != "webp")
        || file.size.isEmpty() || (!c.size.isEmpty() && c.size != file.size && c.size != reader.size())
        || reader.read().isNull())
    {
        throw std::runtime_error("图片格式、尺寸或解码验证失败。");
    }
    file.page = page;
    file.hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    const bool same = Query(db, R"(
        SELECT 1 FROM original o JOIN blob_content b ON b.id=o.content_id
        WHERE work_id=? AND page_no=? AND sha256=? AND bytes=?)", media.work, page, file.hash, bytes.size()).next();
    const auto evidence = c.evidence + (c.page < 0 ? QString(" · 人工指定 p%1").arg(page) : QString())
        + (same ? " · 与已归档原件字节相同" : " · 原件一致性未核实");
    media.details.insert("site", c.site);
    media.details.insert("post", c.post);
    media.details.insert("source", c.source);
    media.details.insert("evidence", evidence);
    const auto root = writableRoot(library);
    file.root = root.path;
    file.relative = QString(".pixivcollector/backups/%1/p%2/%3-%4-%5.%6")
        .arg(c.pid).arg(page).arg(c.site, c.post, file.hash, QString::fromLatin1(format));
    const auto dest = checkedPath(root, file.relative);
    storeBytes(dest, bytes);
    file.stamp = fileStamp(dest);
    if (fileDigest(dest) != file.hash)
    {
        throw std::runtime_error("备份落盘校验失败。");
    }
    Transaction tx(db);
    Query existing(db, "SELECT id FROM media WHERE work_id=? AND root_id=? AND path=? AND stamp=?",
        media.work, root.id, file.relative, file.stamp);
    if (existing.next())
    {
        media.id = existing.number();
        if (preferred)
        {
            preferMedia(db, media);
        }
    }
    else
    {
        media.preferred = preferred;
        recordMedia(db, media, root.id);
    }
    updateManifest(db, media.work, root.id);
    tx.commit();
    return evidence;
}
}
