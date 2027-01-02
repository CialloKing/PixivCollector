#include "PixivApp.h"
#include "scheduler/Tasks.h"
#include <QUrlQuery>

namespace PixivApp
{
namespace
{
QString listKind(const Request &request)
{
    return request.run.id == -2 ? QString("收藏") : request.run.entry;
}

QString endpoint(const QString &kind)
{
    if (kind == "收藏")
    {
        return "/v1/user/bookmarks/illust";
    }
    if (kind == "关注")
    {
        return "/v1/user/following";
    }
    if (kind == "画师")
    {
        return "/v1/user/illusts";
    }
    if (kind == "关注新作")
    {
        return "/v2/illust/follow";
    }
    if (kind == "搜索")
    {
        return "/v1/search/illust";
    }
    if (kind == "排行")
    {
        return "/v1/illust/ranking";
    }
    throw std::invalid_argument("OAuth 不支持该清单类型。");
}

QJsonObject urls(const QJsonObject &images)
{
    QJsonObject result;
    result.insert("original", images.value("original"));
    result.insert("regular", images.value("large"));
    result.insert("small", images.value("medium"));
    result.insert("thumb", images.value("square_medium"));
    return result;
}

QJsonArray pages(const QJsonObject &art)
{
    QJsonArray result;
    for (const auto &entry : art.value("meta_pages").toArray())
    {
        QJsonObject page;
        page.insert("urls", urls(entry.toObject().value("image_urls").toObject()));
        result.append(page);
    }
    if (result.isEmpty() && art.value("page_count") == 1)
    {
        auto images = art.value("image_urls").toObject();
        images.insert("original", art.value("meta_single_page").toObject().value("original_image_url"));
        QJsonObject page;
        page.insert("urls", urls(images));
        page.insert("width", art.value("width"));
        page.insert("height", art.value("height"));
        result.append(page);
    }
    return result;
}
}

bool accessRejected(const QJsonObject &data)
{
    // App API 也会用 400 报告访问令牌失效。只认错误字段，避免普通参数错误引发续期。
    const auto error = data.value("error");
    const auto fields = error.toObject();
    const auto message = fields.value("message").toString(error.toString()).toLower();
    return message == "invalid_token" || fields.value("reason") == "invalid_token"
        || message.contains("invalid access token") || message.contains("access token has expired")
        || (message.contains("oauth process") && (message.contains("access token") || message.contains("invalid_grant")));
}

Call call(const Request &request)
{
    Call result;
    const auto &options = request.run.options;
    const auto kind = listKind(request);
    const auto word = options.value("query").toString();
    const auto &uid = request.session.uid;
    QUrl url("https://app-api.pixiv.net");
    QUrlQuery args;
    if (!request.pid.isEmpty())
    {
        args.addQueryItem("illust_id", Pixiv::id(request.pid));
        if (request.addBookmark)
        {
            url.setPath("/v2/illust/bookmark/add");
            args.addQueryItem("restrict", options.value("private").toBool(true) ? "private" : "public");
            result.post = args.query(QUrl::FullyEncoded).toUtf8();
        }
        else
        {
            url.setPath(request.work.value("type") == "ugoira" ? "/v1/ugoira/metadata" : "/v1/illust/detail");
            url.setQuery(args);
        }
        result.url = url;
        return result;
    }
    url.setPath(endpoint(kind));
    if (kind == "收藏" || kind == "关注")
    {
        const auto owner = kind == "收藏" ? options.value("owner").toString(uid) : uid;
        args.addQueryItem("user_id", Pixiv::id(owner));
        args.addQueryItem("restrict", owner == uid && options.value("visibility") == "hide" ? "private" : "public");
        if (!word.isEmpty())
        {
            args.addQueryItem("tag", word);
        }
        if (kind == "收藏" && request.run.cursor)
        {
            args.addQueryItem("max_bookmark_id", Pixiv::id(options.value("appCursor")));
        }
    }
    else if (kind == "画师")
    {
        args.addQueryItem("user_id", Pixiv::id(word));
    }
    else if (kind == "关注新作")
    {
        args.addQueryItem("restrict", "all");
    }
    else if (kind == "搜索")
    {
        args.addQueryItem("word", word);
        args.addQueryItem("search_target", "partial_match_for_tags");
        const auto sort = options.value("sort").toString();
        args.addQueryItem("sort", sort == "date" ? "date_asc" : sort == "popular_d" ? "popular_desc" : "date_desc");
        if (!options.value("begin").toString().isEmpty())
        {
            args.addQueryItem("start_date", options.value("begin").toString());
        }
        if (!options.value("end").toString().isEmpty())
        {
            args.addQueryItem("end_date", options.value("end").toString());
        }
    }
    else if (kind == "排行")
    {
        const auto mode = options.value("type").toString();
        args.addQueryItem("mode", mode == "weekly" ? "week" : mode == "monthly" ? "month"
            : mode == "rookie" ? "week_rookie" : mode == "original" ? "week_original" : "day");
        if (!options.value("date").toString().isEmpty())
        {
            args.addQueryItem("date", options.value("date").toString());
        }
    }
    if (request.run.cursor && kind != "收藏")
    {
        args.addQueryItem("offset", QString::number(request.run.cursor));
    }
    url.setQuery(args);
    result.url = url;
    return result;
}

Pixiv::Batch list(const Request &request, const QJsonObject &data)
{
    Pixiv::Batch batch;
    const auto kind = listKind(request);
    const auto &run = request.run;
    const auto &options = run.options;
    const auto values = data.value(kind == "关注" ? "user_previews" : "illusts");
    const auto next = data.value("next_url");
    if (!values.isArray() || (!next.isNull() && !next.isString()) || data.value("error").isObject())
    {
        throw std::invalid_argument("Pixiv 清单缺少作品或分页信息。");
    }
    const auto rows = values.toArray();
    batch.complete = next.isNull();
    batch.next = run.cursor + int(rows.size());
    if (!batch.complete)
    {
        // 只提取能验证的数字游标。下一页始终用原账号和原任务范围重建，不访问返回的 URL。
        const QUrl url(next.toString(), QUrl::StrictMode);
        const auto keys = QUrlQuery(url).allQueryItemValues(kind == "收藏" ? "max_bookmark_id" : "offset");
        if (url.scheme() != "https" || url.authority() != "app-api.pixiv.net" || url.path() != endpoint(kind)
            || keys.size() != 1 || rows.isEmpty() || batch.next >= 1000000)
        {
            throw std::invalid_argument("无法核实下一页，保留原记录。");
        }
        const auto key = Pixiv::id(keys.first());
        if (kind == "收藏")
        {
            const auto last = options.value("appCursor").toString();
            if (!last.isEmpty() && (key.size() > last.size() || (key.size() == last.size() && key >= last)))
            {
                throw std::invalid_argument("收藏分页位置未推进。");
            }
            batch.nextBookmark = key;
        }
        else if (key.toInt() <= run.cursor || key.toInt() >= 1000000)
        {
            throw std::invalid_argument("清单分页位置未推进。");
        }
        else
        {
            batch.next = key.toInt();
        }
    }
    const int limit = options.value("limit").toInt();
    int position = run.cursor;
    for (const auto &value : rows)
    {
        const auto item = value.toObject();
        const auto user = item.value("user").toObject();
        if (kind == "关注")
        {
            batch.artists.insert(Pixiv::id(user.value("id")), user.value("name").toString());
            continue;
        }
        const auto pid = Pixiv::id(item.value("id"));
        if (kind == "搜索")
        {
            const auto type = options.value("type");
            if ((type == "manga" || type == "illustrations") && (type == "manga") != (item.value("type") == "manga"))
            {
                continue;
            }
        }
        if (kind == "排行")
        {
            ++position;
            if (limit && position >= limit)
            {
                batch.complete = true;
            }
            if (position < options.value("first").toInt(1) || (limit && position > limit))
            {
                continue;
            }
            batch.ranks.insert(pid, position);
        }
        batch.ids << pid;
    }
    return batch;
}

QJsonObject bookmark(const QJsonObject &art)
{
    const auto user = art.value("user").toObject();
    QJsonObject item;
    item.insert("id", art.value("id"));
    item.insert("isMasked", art.value("visible") == false);
    item.insert("userId", user.value("id"));
    item.insert("userName", user.value("name"));
    item.insert("title", art.value("title"));
    item.insert("description", art.value("caption"));
    item.insert("pageCount", art.value("page_count"));
    item.insert("width", art.value("width"));
    item.insert("height", art.value("height"));
    item.insert("createDate", art.value("create_date"));
    item.insert("xRestrict", art.value("x_restrict"));
    item.insert("aiType", art.value("illust_ai_type"));
    item.insert("sl", art.value("sanity_level"));
    const auto type = art.value("type");
    if (type == "ugoira" || type == "manga" || type == "illust")
    {
        item.insert("illustType", type == "ugoira" ? 2 : type == "manga" ? 1 : 0);
    }
    item.insert("url", art.value("image_urls").toObject().value("square_medium"));
    QJsonArray tags;
    for (const auto &value : art.value("tags").toArray())
    {
        tags.append(value.toObject().value("name"));
    }
    item.insert("tags", tags);
    return item;
}

QJsonObject response(const Request &request, const QJsonObject &data)
{
    if (data.contains("error") && data.value("error") != false && !data.value("error").isNull())
    {
        throw std::invalid_argument("Pixiv 未确认操作或未提供作品资料。");
    }
    if (request.pid.isEmpty())
    {
        return data;
    }
    QJsonObject result;
    result.insert("error", false);
    if (request.addBookmark)
    {
        if (!data.isEmpty() && data.value("error") != false)
        {
            throw std::invalid_argument("未确认新增收藏结果。");
        }
        return result;
    }
    QJsonObject item;
    if (request.work.value("type") == "ugoira")
    {
        const auto info = data.value("ugoira_metadata").toObject();
        const auto zip = info.value("zip_urls").toObject();
        item.insert("originalSrc", zip.value("original").toString(zip.value("medium").toString()));
        item.insert("src", zip.value("medium"));
        item.insert("frames", info.value("frames"));
        item.insert("mime_type", info.value("mime_type"));
        result.insert("body", item);
        return result;
    }
    const auto art = data.value("illust").toObject();
    if (Pixiv::id(art.value("id")) != request.pid || art.value("visible") == false)
    {
        throw std::invalid_argument("作品编号不符或无权访问。");
    }
    const auto images = pages(art);
    if (!request.work.isEmpty())
    {
        result.insert("body", images);
        return result;
    }
    item = bookmark(art);
    item.insert("bookmarkCount", art.value("total_bookmarks"));
    item.insert("viewCount", art.value("total_view"));
    item.insert("commentCount", art.value("total_comments"));
    item.insert("likeCount", art.value("total_likes"));
    item.insert("isFollowed", art.value("user").toObject().value("is_followed"));
    if (art.value("is_bookmarked").isBool())
    {
        item.insert("bookmarkData", art.value("is_bookmarked").toBool() ? QJsonValue(QJsonObject()) : QJsonValue::Null);
    }
    if (art.value("tags").isArray())
    {
        QJsonArray tags;
        for (const auto &value : art.value("tags").toArray())
        {
            const auto source = value.toObject();
            QJsonObject tag, translation;
            tag.insert("tag", source.value("name"));
            translation.insert("en", source.value("translated_name"));
            tag.insert("translation", translation);
            tags.append(tag);
        }
        QJsonObject group;
        group.insert("tags", tags);
        item.insert("tags", group);
    }
    else
    {
        item.remove("tags");
    }
    if (!images.isEmpty())
    {
        item.insert("urls", images.first().toObject().value("urls"));
        result.insert("pages", images);
    }
    result.insert("body", item);
    return result;
}
}
