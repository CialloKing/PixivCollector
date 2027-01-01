#include "BatchDownloader.h"
#include "Recognition.h"
#include "Library.h"
#include "image/Ugoira.h"
#include "providers/Pixiv.h"

#include <QJsonDocument>
#include <QTemporaryFile>

namespace BatchDownloader
{
namespace
{
constexpr qint64 maxId = 9007199254740991LL; // JavaScript Number 可精确表示的最大整数。

QString urlForPage(const QJsonValue &value, const QString &id, int page)
{
    QUrl url(value.toString(), QUrl::StrictMode);
    if (!Pixiv::image(url))
    {
        return QString();
    }
    auto path = url.path();
    if (!url.fileName().startsWith(id + "_") && !url.fileName().startsWith(id + "."))
    {
        return QString();
    }
    static const QRegularExpression suffix(R"(_p[0-9]+(?=[_.][^/]*$))");
    path.replace(suffix, "_p" + QString::number(page));
    url.setPath(path);
    return url.toString(QUrl::FullyEncoded);
}
}

QString pid(const QJsonObject &result, int &page)
{
    const auto number = result.value("idNum").toInteger();
    const auto id = QString::number(number);
    const int type = result.value("type").toInt(-1);
    const int count = result.contains("pageCount") ? result.value("pageCount").toInt(-1) : 1;
    page = result.contains("index") ? result.value("index").toInt(-1) : 0;
    if (number < 1 || number > maxId || type < 0 || type > 2 || count < 1 || count > 10000
        || page < 0 || page >= count || (type == 2 && count != 1)
        || result.value("id") != (type == 2 ? id : id + "_p" + QString::number(page)))
    {
        return QString();
    }
    return id;
}

QJsonObject source(const QJsonObject &result)
{
    int page;
    const auto id = pid(result, page);
    if (id.isEmpty())
    {
        return QJsonObject();
    }
    QJsonObject work;
    work.insert("id", id);
    const int type = result.value("type").toInt();
    work.insert("type", type == 2 ? "ugoira" : type == 1 ? "manga" : "illustration");
    work.insert("pageCount", result.value("pageCount").toInt(1));
    work.insert("artistName", result.value("user").toString());
    const auto artist = result.value("userId").toVariant().toString();
    if (validPid(artist))
    {
        work.insert("artistId", artist);
    }
    work.insert("ext", result.value("ext").toString());
    work.insert("publishedAt", result.value("date"));
    work.insert("updatedAt", result.value("uploadDate"));
    work.insert("bookmarks", result.value("bmk"));
    work.insert("views", result.value("viewCount"));
    work.insert("likes", result.value("likeCount"));
    const int ai = result.value("aiType").toInt();
    work.insert("ai", ai == 1 ? "false" : ai == 2 ? "true" : "unknown");
    const int rating = result.value("xRestrict").toInt(-1);
    if (rating >= 0 && rating <= 2)
    {
        work.insert("rating", rating == 2 ? "R-18G" : rating ? "R-18" : "全年龄");
    }
    // 账号收藏、私有标签和外部路径不进入作品来源。
    static const QStringList fields =
    {
        "title", "description", "tags", "tagsWithTransl", "tagsTranslOnly", "aiType", "isOriginal",
        "fullWidth", "fullHeight", "commentCount", "seriesTitle", "seriesId", "seriesOrder", "rank", "sl"
    };
    for (const auto &field : fields)
    {
        work.insert(field, result.value(field));
    }
    static const QStringList urls =
    {
        "original", "regular", "small", "thumb"
    };
    for (const auto &field : urls)
    {
        work.insert(field, urlForPage(result.value(field), id, 0));
    }
    if (type == 2 && result.value("ugoiraInfo").isObject())
    {
        const auto animation = result.value("ugoiraInfo").toObject();
        const auto frames = animation.value("frames").toArray();
        try
        {
            Ugoira::schedule(frames);
            QJsonObject info;
            info.insert("frames", frames);
            info.insert("mime_type", animation.value("mime_type").toString());
            info.insert("originalThumbnail", urlForPage(animation.value("originalThumbnail"), id, 0));
            work.insert("ugoiraInfo", info);
        }
        catch (const std::runtime_error &)
        {
            // 时间表不合法时仍可展示作品资料，但不能导出可下载的动图。
        }
    }
    return work;
}

QJsonObject result(const QJsonObject &work, int page)
{
    const auto id = work.value("id").toString();
    const auto number = id.toLongLong();
    const int type = work.value("type") == "ugoira" ? 2 : work.value("type") == "manga" ? 1 : 0;
    const int count = work.value("pageCount").toInt(1);
    if (number <= 0 || number > maxId || id != QString::number(number) || page < 0 || page >= count
        || count > 10000 || (type == 2 && count != 1))
    {
        return QJsonObject();
    }
    // 与 Store.resultDefault 的字段类型一致。收藏状态属于账号，不能随共享档案导出。
    QJsonObject data;
    data.insert("idNum", number);
    data.insert("id", type == 2 ? id : id + "_p" + QString::number(page));
    data.insert("index", page);
    data.insert("type", type);
    data.insert("pageCount", count);
    data.insert("user", work.value("artistName").toString());
    data.insert("userId", work.value("artistId").toString());
    data.insert("title", work.value("title").toString());
    data.insert("description", work.value("description").toString());
    data.insert("date", work.value("publishedAt").toString());
    data.insert("uploadDate", work.value("updatedAt").toString());
    data.insert("bmk", work.value("bookmarks").toInteger());
    data.insert("viewCount", work.value("views").toInteger());
    data.insert("likeCount", work.value("likes").toInteger());
    data.insert("commentCount", work.value("commentCount").toInteger());
    data.insert("bookmarked", false);
    data.insert("bmkId", "");
    data.insert("bookmarkTags", QJsonArray());
    const auto tags = work.value("tags").toArray();
    data.insert("tags", tags);
    data.insert("tagsWithTransl", work.value("tagsWithTransl").toArray(tags));
    data.insert("tagsTranslOnly", work.value("tagsTranslOnly").toArray(tags));
    data.insert("aiType", work.value("aiType").toInt());
    const auto rating = work.value("rating").toString();
    data.insert("xRestrict", rating == "R-18G" ? 2 : rating == "R-18" ? 1 : 0);
    data.insert("fullWidth", work.value("fullWidth").toInt());
    data.insert("fullHeight", work.value("fullHeight").toInt());
    static const QStringList nullable =
    {
        "isOriginal", "rank", "seriesTitle", "seriesOrder", "seriesId", "sl", "ugoiraInfo", "novelMeta", "genre"
    };
    for (const auto &field : nullable)
    {
        data.insert(field, work.contains(field) ? work.value(field) : QJsonValue(QJsonValue::Null));
    }
    static const QStringList urls =
    {
        "original", "regular", "small", "thumb"
    };
    for (const auto &field : urls)
    {
        auto url = urlForPage(work.value(field), id, page);
        if (field == "thumb" && count > 1)
        {
            // 自定义封面只对应作品首页。下载器用方形缩略图地址逐页展开。
            url.replace("/250x250_80_a2/custom-thumb/", "/250x250_80_a2/img-master/");
            url.replace("_custom1200.", "_square1200.");
        }
        data.insert(field, url);
    }
    if (!data.value("seriesId").isNull())
    {
        data.insert("seriesId", data.value("seriesId").toVariant().toString());
    }
    const auto file = QUrl(data.value("original").toString()).fileName();
    data.insert("ext", file.isEmpty() ? work.value("ext").toString() : file.section('.', -1).toLower());
    return data;
}

QJsonObject animationInfo(const QJsonObject &work)
{
    // 扩展的 animation.json 使用数字 PID，字段与单独的 *-meta.json 不同。
    const auto data = result(work);
    const auto info = data.value("ugoiraInfo").toObject();
    QJsonObject metadata;
    const QStringList fields =
    {
        "title", "tags", "date", "xRestrict", "user", "userId"
    };
    for (const auto &field : fields)
    {
        metadata.insert(field, data.value(field));
    }
    metadata.insert("id", data.value("idNum"));
    metadata.insert("mime_type", info.value("mime_type"));
    metadata.insert("originalSrc", data.value("original"));
    metadata.insert("regularSrc", data.value("regular"));
    const auto thumbnail = info.value("originalThumbnail").toString();
    metadata.insert("thumbnail", thumbnail.isEmpty() ? data.value("thumb").toString() : thumbnail);
    return metadata;
}

QString descriptionText(QString html)
{
    // 站内短链接展开为 href，跳转页保留可读的外链文本。只做文本转换，不加载网页资源。
    static const QRegularExpression anchor(
        R"re(<a\b[^>]*?\bhref\s*=\s*["']([^"']+)["'][^>]*>(.*?)</a>)re",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression line(R"(<br\s*/?>)", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tag("<[^>]+>");
    QString text;
    qsizetype pos = 0;
    auto links = anchor.globalMatch(html);
    while (links.hasNext())
    {
        const auto link = links.next();
        const auto url = link.captured(1);
        const auto label = link.captured(2);
        text += html.mid(pos, link.capturedStart() - pos);
        text += url.contains("jump.php") || label.contains("http") ? label : url;
        pos = link.capturedEnd();
    }
    text += html.mid(pos);
    return text.replace(line, "\n").remove(tag);
}

QString exportResults(const QList<Card> &cards, const QString &target)
{
    QTemporaryFile file(target + ".XXXXXX");
    if (!file.open())
    {
        throw std::runtime_error("无法创建抓取结果文件。");
    }
    const auto write = [&](const QByteArray &bytes)
    {
        if (file.write(bytes) != bytes.size())
        {
            throw std::runtime_error("写入抓取结果失败。");
        }
    };
    write("[\n");
    int works = 0;
    qint64 pages = 0;
    for (const auto &card : cards)
    {
        const auto first = result(card.source);
        const QUrl url(first.value("original").toString());
        const bool animated = first.value("type") == 2;
        // 扩展按作品去重，再用第一条记录展开所有页。不能导出仅有本地路径的占位项。
        if (card.pid.isEmpty() || card.pid != card.source.value("id") || first.isEmpty()
            || (animated ? !url.path().startsWith("/img-zip-ugoira/") || !url.fileName().endsWith(".zip")
                    || first.value("ugoiraInfo").toObject().value("frames").toArray().isEmpty()
                : !url.path().startsWith("/img-original/") || !url.fileName().startsWith(card.pid + "_p0.")))
        {
            continue;
        }
        ++works;
        const auto count = first.value("pageCount").toInt();
        for (int page = 0; page < count; ++page)
        {
            if (pages++)
            {
                write(",\n");
            }
            write(QJsonDocument(page ? result(card.source, page) : first).toJson(QJsonDocument::Compact));
        }
    }
    if (!works)
    {
        throw std::runtime_error("所选作品缺少原图地址或动图帧表，请先获取作品资料。");
    }
    write("\n]\n");
    if (!file.flush() || !file.rename(target))
    {
        throw std::runtime_error("无法保存抓取结果，请选择尚不存在的文件名。");
    }
    file.setAutoRemove(false);
    return QString("已导出 %1 件作品 · %2 页 · 跳过 %3 件资料不全的作品").arg(works).arg(pages).arg(cards.size() - works);
}
}
