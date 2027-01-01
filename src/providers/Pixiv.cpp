#include "Pixiv.h"
#include "library/Recognition.h"
#include "image/Ugoira.h"
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QRegularExpression>

#include <QDateTime>
#include <QUrlQuery>
#include <stdexcept>

namespace Pixiv
{
namespace
{
QString id(const QJsonValue &v)
{
    const QString key = v.toVariant().toString();
    if (!validPid(key))
    {
        throw std::invalid_argument("站点返回的作品或画师编号无效。");
    }
    return key;
}

QString media(const QJsonValue &v)
{
    const QUrl url(v.toString(), QUrl::StrictMode);
    return image(url) ? url.toString(QUrl::FullyEncoded) : QString();
}

QJsonValue body(const QJsonObject &reply)
{
    if (reply.value("error").toBool())
    {
        throw std::runtime_error("Pixiv 未提供此内容，可能不可见或无权限。");
    }
    if (!reply.contains("body"))
    {
        throw std::runtime_error("未取得有效的 Pixiv 数据。");
    }
    return reply.value("body");
}

void attributes(QJsonObject &work, const QJsonObject &item)
{
    work.insert("fullWidth", item.value("width"));
    work.insert("fullHeight", item.value("height"));
    work.insert("isOriginal", item.value("isOriginal"));
    work.insert("sl", item.value("sl"));
    const int type = item.value("illustType").toInt(-1);
    if (type >= 0 && type <= 2)
    {
        work.insert("type", type == 2 ? "ugoira" : type == 1 ? "manga" : "illustration");
    }
    const int rating = item.value("xRestrict").toInt(-1);
    if (rating >= 0 && rating <= 2)
    {
        work.insert("rating", rating == 2 ? "R-18G" : rating ? "R-18" : "全年龄");
    }
    const int ai = item.value("aiType").toInt();
    work.insert("ai", ai == 1 ? "false" : ai == 2 ? "true" : "unknown");
    work.insert("aiType", item.value("aiType"));
}
}

bool image(const QUrl &url)
{
    return url.isValid() && url.scheme() == "https" && url.host() == "i.pximg.net"
        && url.port(443) == 443 && url.userInfo().isEmpty() && !url.hasQuery() && !url.hasFragment()
        && !url.path().split('/').contains("..");
}

QUrl request(const QString &entry, const QString &uid, const QJsonObject &options, int cursor)
{
    const auto word = options.value("query").toString();
    QString path;
    QUrlQuery args;
    const auto page = QString::number(cursor + 1);
    if (entry == "画师")
    {
        path = "/ajax/user/" + id(word) + "/profile/all";
        if (cursor)
        {
            args.addQueryItem("offset", QString::number(cursor));
        }
    }
    else if (entry == "搜索")
    {
        path = "/ajax/search/" + options.value("type").toString("artworks") + "/" + QUrl::toPercentEncoding(word);
        args.addQueryItem("word", word);
        args.addQueryItem("order", options.value("sort").toString("date_d"));
        args.addQueryItem("s_mode", "s_tag");
        args.addQueryItem("p", page);
        args.addQueryItem("scd", options.value("begin").toString());
        args.addQueryItem("ecd", options.value("end").toString());
    }
    else if (entry == "排行")
    {
        path = "/ranking.php";
        args.addQueryItem("mode", options.value("type").toString("daily"));
        args.addQueryItem("date", options.value("date").toString().remove('-'));
        args.addQueryItem("p", page);
        args.addQueryItem("format", "json");
    }
    else if (entry == "收藏" || entry == "关注")
    {
        const bool saved = entry == "收藏";
        const auto owner = saved ? options.value("owner").toString(uid) : uid;
        path = "/ajax/user/" + id(owner) + (saved ? "/illusts/bookmarks" : "/following");
        args.addQueryItem("offset", QString::number(cursor));
        args.addQueryItem("limit", saved ? "48" : "24");
        if (saved)
        {
            args.addQueryItem("order", "desc");
            args.addQueryItem("mode", "all");
        }
        args.addQueryItem("rest", owner == uid ? options.value("visibility").toString("show") : "show");
        args.addQueryItem("tag", word);
    }
    else if (entry == "关注新作")
    {
        path = "/ajax/follow_latest/illust";
        args.addQueryItem("mode", "all");
        args.addQueryItem("p", page);
    }
    else
    {
        path = "/ajax/illust/" + id(word) + (entry == "页" ? "/pages" : entry == "动图" ? "/ugoira_meta" : "");
    }
    QUrl url("https://www.pixiv.net" + path, QUrl::StrictMode);
    url.setQuery(args);
    return url;
}

Batch list(const QString &entry, const QJsonObject &options, const QJsonObject &reply, int cursor)
{
    Batch result;
    const auto data = entry == "排行" ? reply : body(reply).toObject();
    const int limit = options.value("limit").toInt();
    if (entry == "画师")
    {
        const auto illusts = data.value("illusts");
        const auto manga = data.value("manga");
        if (!(illusts.isObject() || (illusts.isArray() && illusts.toArray().isEmpty()))
            || !(manga.isObject() || (manga.isArray() && manga.toArray().isEmpty()))
            || (data.contains("nextOffset") && !data.value("nextOffset").isNull()
                && data.value("nextOffset").toInt(-1) < 0))
        {
            throw std::runtime_error("画师作品清单不完整。");
        }
        result.ids = illusts.toObject().keys() + manga.toObject().keys();
        for (const auto &pid : std::as_const(result.ids))
        {
            id(pid);
        }
        std::sort(result.ids.begin(), result.ids.end(), [](const QString &a, const QString &b)
        {
            return a.size() == b.size() ? a > b : a.size() > b.size();
        });
        result.next = data.value("nextOffset").toInt();
        result.complete = result.next == 0;
        if (!result.complete && result.next <= cursor)
        {
            result.warning = "画师列表位置未推进";
        }
        return result;
    }
    QJsonValue rows;
    int total = data.value("total").toInt(-1);
    if (entry == "搜索")
    {
        auto group = data.value("illustManga").toObject();
        if (group.isEmpty())
        {
            group = data.value(options.value("type").toString()).toObject();
        }
        rows = group.value("data");
        total = group.value("total").toInt(-1);
    }
    else if (entry == "关注新作")
    {
        rows = data.value("page").toObject().value("ids");
    }
    else
    {
        rows = data.value(entry == "排行" ? "contents" : entry == "关注" ? "users" : "works");
    }
    if (!rows.isArray())
    {
        throw std::runtime_error("站点清单缺少预期字段。");
    }
    const auto array = rows.toArray();
    const bool offset = entry == "收藏" || entry == "关注";
    result.next = cursor + (offset ? int(array.size()) : 1);
    int lastRank = 0;
    for (const auto &value : array)
    {
        const auto item = value.toObject();
        if (entry == "关注")
        {
            result.artists.insert(id(item.value("userId")), item.value("userName").toString());
        }
        else if (entry == "排行")
        {
            const auto pid = id(item.value("illust_id"));
            lastRank = item.value("rank").toVariant().toInt();
            if (lastRank <= 0)
            {
                throw std::runtime_error("榜单缺少排名。");
            }
            if (lastRank >= options.value("first").toInt(1) && (!limit || lastRank <= limit))
            {
                result.ranks.insert(pid, lastRank);
                result.ids << pid;
            }
        }
        else
        {
            result.ids << id(value.isObject() ? item.value("id") : value);
        }
    }
    if (offset)
    {
        result.complete = total >= 0 && result.next >= total;
    }
    else if (entry == "排行")
    {
        result.complete = (limit && lastRank >= limit) || data.value("next") == false;
    }
    else if (entry == "搜索")
    {
        result.complete = total >= 0 && (options.value("seen").toInt() + array.size() >= total);
    }
    else
    {
        result.complete = data.value("page").toObject().value("isLastPage").toBool();
    }
    if (!result.complete && (array.isEmpty() || result.next >= (offset ? 1000000 : 1000)))
    {
        result.warning = "列表提前结束或已到分页上限";
    }
    return result;
}

QJsonObject bookmarkSummary(const QJsonObject &item)
{
    // 收藏列表可能含不可见作品的占位项。保留 PID，绝不把收藏标签或隐私标记写入共享资料。
    QJsonObject work;
    work.insert("id", id(item.value("id")));
    if (item.value("isMasked").toBool())
    {
        return work;
    }
    attributes(work, item);
    const auto artist = item.value("userId").toVariant().toString();
    if (validPid(artist))
    {
        work.insert("artistId", artist);
    }
    const auto text = [&](const char *key, const char *field)
    {
        const auto value = item.value(field).toString();
        if (!value.isEmpty() && value != "-----")
        {
            work.insert(key, value);
        }
    };
    text("title", "title");
    text("artistName", "userName");
    text("publishedAt", "createDate");
    text("updatedAt", "updateDate");
    text("description", "description");
    const int pages = item.value("pageCount").toInt();
    if (pages > 0 && pages <= 10000)
    {
        work.insert("pageCount", pages);
    }
    const auto thumb = media(item.value("url"));
    if (!thumb.isEmpty())
    {
        work.insert("thumb", thumb);
    }
    const auto tags = item.value("tags").toArray();
    if (!tags.isEmpty() && std::all_of(tags.begin(), tags.end(), [](const QJsonValue &tag)
    {
        return tag.isString();
    }))
    {
        work.insert("tags", tags);
    }
    return work;
}

QJsonObject detail(const QString &pid, const QJsonObject &reply)
{
    const auto item = body(reply).toObject();
    const int count = item.value("pageCount").toInt();
    if (id(item.value("id")) != pid || count < 1 || count > 10000)
    {
        throw std::runtime_error("作品编号或页数不符。");
    }
    QJsonObject work;
    work.insert("id", pid);
    work.insert("artistId", id(item.value("userId")));
    work.insert("artistName", item.value("userName"));
    work.insert("title", item.value("title"));
    work.insert("description", item.value("description"));
    work.insert("pageCount", count);
    attributes(work, item);
    work.insert("commentCount", item.value("commentCount"));
    const auto series = item.value("seriesNavData").toObject();
    work.insert("seriesId", series.value("seriesId"));
    work.insert("seriesTitle", series.value("title"));
    work.insert("seriesOrder", series.value("order"));
    const auto urls = item.value("urls").toObject();
    // 详情接口可能省略部分链接。缺失时保留此前由页清单核验的地址。
    static const QStringList sizes =
    {
        "original", "thumb", "regular", "small"
    };
    for (const auto &size : sizes)
    {
        const auto url = media(urls.value(size));
        if (!url.isEmpty())
        {
            work.insert(size, url);
        }
    }
    QJsonArray tags, translations;
    bool aiTag = false;
    const auto sourceTags = item.value("tags").toObject().value("tags");
    if (sourceTags.isArray())
    {
        for (const auto &tag : sourceTags.toArray())
        {
            const auto name = tag.toObject().value("tag").toString();
            tags.append(name);
            const auto translated = tag.toObject().value("translation").toObject().value("en").toString();
            translations.append(translated.isEmpty() ? name : translated);
            aiTag |= name.contains("AI生成") || name.compare("AI", Qt::CaseInsensitive) == 0;
        }
        work.insert("tags", tags);
        work.insert("tagsTranslOnly", translations);
        for (const auto &translated : std::as_const(translations))
        {
            if (!tags.contains(translated))
            {
                tags.append(translated);
            }
        }
        work.insert("tagsWithTransl", tags);
        work.insert("aiTag", aiTag);
    }
    work.insert("publishedAt", item.value("createDate"));
    work.insert("updatedAt", item.value("uploadDate"));
    work.insert("bookmarks", item.value("bookmarkCount"));
    work.insert("views", item.value("viewCount"));
    work.insert("likes", item.value("likeCount"));
    if (item.value("bookmarkData").isNull() || item.value("bookmarkData").isObject())
    {
        work.insert("saved", item.value("bookmarkData").isObject());
    }
    if (item.value("isFollowed").isBool())
    {
        work.insert("followed", item.value("isFollowed"));
    }
    return work;
}

QJsonArray pages(const QJsonObject &work, const QJsonObject &reply)
{
    if (work.value("type") == "ugoira")
    {
        const auto meta = body(reply).toObject();
        const auto original = media(meta.value("originalSrc"));
        const QUrl url(original);
        const auto frames = meta.value("frames").toArray();
        Ugoira::schedule(frames);
        const QRegularExpression filename("^" + id(work.value("id")) + "_ugoira[0-9]+x[0-9]+\\.zip$");
        if (work.value("pageCount") != 1 || !url.path().startsWith("/img-zip-ugoira/")
            || !filename.match(url.fileName()).hasMatch())
        {
            throw std::runtime_error("动图缺少匹配 PID 的原始 ZIP 地址。");
        }
        QJsonObject page;
        page.insert("page", 0);
        page.insert("url", original);
        page.insert("ext", "zip");
        page.insert("version", url.path());
        page.insert("frames", frames);
        page.insert("mime_type", meta.value("mime_type"));
        page.insert("regular", media(meta.value("src")));
        const auto table = QJsonDocument(frames).toJson(QJsonDocument::Compact);
        page.insert("timelineHash", QString::fromLatin1(QCryptographicHash::hash(table, QCryptographicHash::Sha256).toHex()));
        QJsonArray result;
        result.append(page);
        return result;
    }
    const auto values = body(reply).toArray();
    if (values.isEmpty() || values.size() != work.value("pageCount").toInt())
    {
        throw std::runtime_error("页清单与作品页数不符。");
    }
    QJsonArray result;
    int index = 0;
    for (const auto &value : values)
    {
        const auto item = value.toObject();
        const auto urls = item.value("urls").toObject();
        const auto original = media(urls.value("original"));
        const QUrl url(original);
        const auto filename = url.fileName();
        const auto ext = filename.section('.', -1).toLower();
        static const QStringList formats =
        {
            "jpg","jpeg","png","gif","webp"
        };
        if (original.isEmpty() || !url.path().startsWith("/img-original/") || !formats.contains(ext)
            || filename.section('.', 0, 0) != work.value("id").toString() + "_p" + QString::number(index))
        {
            throw std::runtime_error("缺少可信的原图地址或页号不一致。");
        }
        QJsonObject page;
        page.insert("page", index++);
        page.insert("url", original);
        const auto thumb = media(urls.value("thumb_mini"));
        page.insert("thumb", thumb.isEmpty() ? media(urls.value("small")) : thumb);
        page.insert("ext", ext);
        page.insert("width", item.value("width"));
        page.insert("height", item.value("height"));
        page.insert("bytes", item.value("bytes"));
        page.insert("version", url.path());
        result.append(page);
    }
    return result;
}
}
