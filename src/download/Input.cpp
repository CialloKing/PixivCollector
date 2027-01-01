#include "Input.h"
#include "library/BatchDownloader.h"
#include "library/Recognition.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>
#include <stdexcept>

namespace
{
QString identifier(QString token, bool artists)
{
    if (validPid(token))
    {
        return token;
    }
    const QUrl url(token, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != "https" || url.port(443) != 443 || !url.userInfo().isEmpty()
        || (url.host() != "www.pixiv.net" && url.host() != "pixiv.net"))
    {
        return QString();
    }
    if (!artists && url.path() == "/member_illust.php")
    {
        return QUrlQuery(url).queryItemValue("illust_id");
    }
    const QRegularExpression path("^/(?:[a-zA-Z-]+/)?" + QString(artists ? "users" : "artworks") + "/([0-9]+)/?$");
    return path.match(url.path()).captured(1);
}

QString clean(QString value)
{
    static const QRegularExpression illegal(R"([<>:"/\\|?*\x00-\x1f])");
    value = value.left(60).replace(illegal, "_").trimmed();
    while (value.endsWith('.') || value.endsWith(' ') || (!value.isEmpty() && value.back().isHighSurrogate()))
    {
        value.chop(1);
    }
    return value.isEmpty() ? "未知" : value;
}
}

Input parseInput(const QString &text, bool artists)
{
    Input result;
    const auto trimmed = text.trimmed();
    if (trimmed.startsWith('[') || trimmed.startsWith('{'))
    {
        const auto doc = QJsonDocument::fromJson(trimmed.toUtf8());
        auto items = doc.array();
        if (doc.isObject())
        {
            items.append(doc.object());
        }
        if (artists || items.isEmpty())
        {
            result.messages << "请选择 PixivBatchDownloader 的作品元数据或抓取结果 JSON。";
            return result;
        }
        QHash<QString, QSet<int>> seen;
        int row = 0;
        for (const auto &item : items)
        {
            ++row;
            int page;
            const auto id = BatchDownloader::pid(item.toObject(), page);
            if (id.isEmpty())
            {
                result.messages << QString("第 %1 项 · 非图像作品或作品编号、页号无效").arg(row);
                continue;
            }
            // 单个元数据文件描述整件作品，抓取结果数组只选中实际列出的页面。
            auto &pages = seen[id];
            if (doc.isArray())
            {
                pages.insert(page);
            }
        }
        for (auto it = seen.cbegin(); it != seen.cend(); ++it)
        {
            auto indexes = it.value().values();
            std::sort(indexes.begin(), indexes.end());
            QJsonArray pages;
            for (const int index : indexes)
            {
                pages.append(index);
            }
            result.pages.insert(it.key(), pages);
        }
        return result;
    }
    static const QRegularExpression row(R"csv(^\s*(?:"([^"]+)"|([^,"]+?))\s*(?:,\s*(?:"([0-9]+)"|([0-9]+))\s*)?$)csv");
    int line = 0;
    for (auto item : text.split('\n'))
    {
        ++line;
        item = item.trimmed();
        if (item.isEmpty() || (line == 1 && (item == "pid,page" || item == "id" || item == "url")))
        {
            continue;
        }
        const auto match = row.match(item);
        const auto id = identifier((match.captured(1) + match.captured(2)).trimmed(), artists);
        bool ok = false;
        const auto column = match.captured(3) + match.captured(4);
        const int number = column.toInt(&ok);
        if (!validPid(id) || (!column.isEmpty() && (!ok || artists)))
        {
            result.messages << QString("第 %1 行 · 非 Pixiv 链接、无效编号或页号").arg(line);
            continue;
        }
        auto pages = result.pages.value(id).toArray();
        if (result.pages.contains(id) && (pages.isEmpty() || (ok && pages.contains(number))))
        {
            result.messages << QString("第 %1 行 · 已合并重复项 %2").arg(line).arg(id);
            continue;
        }
        // 空数组表示整部，优先于同一作品的零散页号。
        if (ok)
        {
            pages.append(number);
        }
        else
        {
            pages = QJsonArray();
        }
        result.pages.insert(id, pages);
    }
    return result;
}

QString targetName(const QString &pattern, const QJsonObject &work, const QJsonObject &page,
                   const QString &today)
{
    static const QRegularExpression field(R"(\{([a-z_]+)\})");
    static const QRegularExpression invalid(R"([<>:"\\|?*\x00-\x1f])");
    static const QRegularExpression device(R"(^(CON|AUX|PRN|NUL|COM[1-9¹²³]|LPT[1-9¹²³]) *(?:\.|$))",
                                           QRegularExpression::CaseInsensitiveOption);
    if (!pattern.contains("{pid}") || !pattern.endsWith(".{ext}")
        || (work.value("pageCount").toInt() > 1 && !pattern.section('/', -1).contains("{page}")))
    {
        throw std::invalid_argument("模板需要 {pid} 和 .{ext}，多页作品还需要 {page}。");
    }
    auto values = work;
    values.insert("artist_id", work.value("artistId"));
    values.insert("artist_name", work.value("artistName"));
    values.insert("pid", work.value("id"));
    values.insert("date", work.value("publishedAt").toString().left(10));
    values.insert("download_date", today);
    values.insert("tags", work.value("tags").toVariant().toStringList().join("_"));
    values.insert("bookmark_count", work.value("bookmarks"));
    const QStringList attributes =
    {
        "page","ext","width","height"
    };
    for (const auto &name : attributes)
    {
        values.insert(name, page.value(name));
    }
    static const QStringList fields =
    {
        "artist_id","artist_name","pid","page","ext","width","height","date","download_date",
        "tags","bookmark_count","title"
    };
    QString path;
    qsizetype start = 0;
    auto matches = field.globalMatch(pattern);
    while (matches.hasNext())
    {
        const auto match = matches.next();
        const auto name = match.captured(1);
        if (!fields.contains(name))
        {
            throw std::invalid_argument("模板含不支持的字段。");
        }
        path += pattern.mid(start, match.capturedStart() - start) + clean(values.value(name).toVariant().toString());
        start = match.capturedEnd();
    }
    QString literal = pattern;
    if (literal.remove(field).contains(QRegularExpression("[{}]")))
    {
        throw std::invalid_argument("请检查模板中的花括号。");
    }
    path += pattern.mid(start);
    if (page.value("revision").toBool())
    {
        // 同一修订在重启和补页时得到同一路径，原文件不参与改名。
        const auto version = (page.value("version").toString() + page.value("timelineHash").toString()).toUtf8();
        const auto suffix = QCryptographicHash::hash(version, QCryptographicHash::Sha256).toHex().left(12);
        path.insert(path.lastIndexOf('.'), "_v" + QString::fromLatin1(suffix));
    }
    for (const auto &part : path.split('/'))
    {
        if (part.isEmpty() || part.endsWith('.') || part.endsWith(' ') || part.size() > 240
            || invalid.match(part).hasMatch() || device.match(part).hasMatch())
        {
            throw std::invalid_argument("路径含非法字符、保留名、超长或越界目录。");
        }
    }
    return path;
}
