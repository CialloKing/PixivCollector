#include "BatchDownloader.h"
#include "Recognition.h"
#include "providers/Pixiv.h"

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
    path.replace(QRegularExpression(id + "_p[0-9]+(?=[_.])"), id + "_p" + QString::number(page));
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
    return work;
}
}
