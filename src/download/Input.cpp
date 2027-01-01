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

QString clean(QString value, bool batch)
{
    if (batch)
    {
        // 扩展把字段内的路径符号替换成全角，目录层次只能由模板决定。
        static const QRegularExpression controls(R"([\p{Cc}\p{Cf}\x{00a0}\x{2000}-\x{200f}\x{2028}-\x{202f}])");
        value.remove(controls);
        for (auto &ch : value)
        {
            if (QStringLiteral(R"(<>:"/\|?*~)").contains(ch))
            {
                ch = QChar(ch.unicode() + 0xfee0);
            }
        }
    }
    static const QRegularExpression illegal(R"([<>:"/\\|?*\x00-\x1f])");
    value = value.left(batch ? 100 : 60).replace(illegal, "_").trimmed();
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
    static const QRegularExpression field(R"(\{([A-Za-z0-9_]+)\})");
    static const QRegularExpression invalid(R"([<>:"\\|?*\x00-\x1f])");
    static const QRegularExpression device(R"(^(CON|AUX|PRN|NUL|COM[1-9¹²³]|LPT[1-9¹²³]) *(?:\.|$))",
                                           QRegularExpression::CaseInsensitiveOption);
    const bool batch = !pattern.endsWith(".{ext}") || pattern.contains("{id_num}") || pattern.contains("{id}");
    const auto filename = pattern.section('/', -1);
    static const QRegularExpression pidField(R"(\{(?:id|id_num|pid)\})");
    static const QRegularExpression pageField(R"(\{(?:id|p_num|p|page)\})");
    if (pattern.size() > 512 || !pattern.contains(pidField) || (work.value("pageCount").toInt() > 1 && !filename.contains(pageField))
        || (pattern.contains("{ext}") && !pattern.endsWith(".{ext}")) || filename.isEmpty())
    {
        throw std::invalid_argument("请包含 {id} 或 {id_num}，多页文件名需含 {id} 或 {p_num}。扩展名自动添加。");
    }
    QJsonObject values;
    const auto id = work.value("id").toString();
    const auto index = page.value("page").toInt();
    const bool animated = work.value("type") == "ugoira";
    values.insert("id", animated ? id : id + "_p" + QString::number(index));
    values.insert("id_num", id);
    values.insert("user", work.value("artistName").toString());
    values.insert("user_id", work.value("artistId").toString());
    values.insert("userid", values.value("user_id"));
    values.insert("p_num", animated ? QString() : QString::number(index));
    values.insert("p", values.value("p_num"));
    values.insert("title", work.value("title").toString());
    values.insert("like", work.value("likes").toInteger());
    values.insert("view", work.value("views").toInteger());
    values.insert("bmk", work.value("bookmarks").toInteger());
    values.insert("type", animated ? "Ugoira" : work.value("type") == "manga" ? "Manga" : "Illustration");
    const auto rating = work.value("rating").toString();
    const bool adult = rating == "R-18" || rating == "R-18G";
    const bool ai = work.value("aiType").toInt() == 2 || work.value("aiTag").toBool();
    const auto rank = work.value("rank").toInt();
    const auto order = work.value("seriesOrder").toInt();
    values.insert("rank", rank ? "#" + QString::number(rank) : QString());
    values.insert("series_title", work.value("seriesTitle").toString());
    values.insert("series_id", work.value("seriesId").toVariant().toString());
    values.insert("series_order", order ? "#" + QString::number(order) : QString());
    values.insert("sl", work.value("sl").toVariant().toString());
    values.insert("age", adult ? rating : QString("All Ages"));
    values.insert("age_r", adult ? rating : QString());
    values.insert("AI", ai ? "AI" : "");
    values.insert("human", ai ? "" : "Human");
    values.insert("type_illust", values.value("type") == "Illustration" ? "Illustration" : "");
    values.insert("type_manga", values.value("type") == "Manga" ? "Manga" : "");
    values.insert("type_ugoira", animated ? "Ugoira" : "");
    values.insert("bmk_1000", QString::number(work.value("bookmarks").toInteger() / 1000 * 1000) + "+");
    values.insert("upload_date", work.value("updatedAt").toString().left(10));
    values.insert("task_date", today);
    values.insert("px", QString("%1x%2").arg(work.value("fullWidth").toInt()).arg(work.value("fullHeight").toInt()));
    values.insert("tags_translate", work.value("tagsWithTransl").toVariant().toStringList().join(","));
    values.insert("tags_transl_only", work.value("tagsTranslOnly").toVariant().toStringList().join(","));
    values.insert("artist_id", work.value("artistId"));
    values.insert("artist_name", work.value("artistName").toString());
    values.insert("pid", work.value("id"));
    values.insert("date", work.value("publishedAt").toString().left(10));
    values.insert("download_date", today);
    values.insert("tags", work.value("tags").toVariant().toStringList().join(batch ? "," : "_"));
    values.insert("bookmark_count", work.value("bookmarks").toVariant().toString());
    const QStringList attributes =
    {
        "page","ext","width","height"
    };
    for (const auto &name : attributes)
    {
        values.insert(name, page.value(name).toVariant().toString());
    }
    auto rule = pattern;
    if (batch)
    {
        // 只展开模板自身的可选片段，标题或画师名中的花括号始终作为普通文本。
        static const QRegularExpression segment(R"(\[([^\[\]]*\{[A-Za-z0-9_]+\}[^\[\]]*)\])");
        auto sections = segment.globalMatch(pattern);
        qsizetype offset = 0;
        rule.clear();
        while (sections.hasNext())
        {
            const auto section = sections.next();
            const auto content = section.captured(1);
            auto fields = field.globalMatch(content);
            const auto key = fields.next().captured(1);
            rule += pattern.mid(offset, section.capturedStart() - offset);
            if (fields.hasNext() || !values.contains(key) || !values.value(key).toVariant().toString().isEmpty())
            {
                rule += content;
            }
            offset = section.capturedEnd();
        }
        rule += pattern.mid(offset);
    }
    QString path;
    qsizetype start = 0;
    auto matches = field.globalMatch(rule);
    while (matches.hasNext())
    {
        const auto match = matches.next();
        const auto name = match.captured(1);
        if (!values.contains(name))
        {
            throw std::invalid_argument("模板含不支持的字段。");
        }
        auto literal = rule.mid(start, match.capturedStart() - start);
        const auto value = values.value(name).toVariant().toString();
        if (batch && value.isEmpty())
        {
            if (!literal.isEmpty() && QStringLiteral("-_ ,&#").contains(literal.back()))
            {
                literal.chop(1);
            }
            path += literal;
        }
        else
        {
            path += literal + clean(value, batch);
        }
        start = match.capturedEnd();
    }
    QString literal = rule;
    if (literal.remove(field).contains(QRegularExpression("[{}]")))
    {
        throw std::invalid_argument("请检查模板中的花括号。");
    }
    path += rule.mid(start);
    if (!pattern.endsWith(".{ext}"))
    {
        path += "." + clean(page.value("ext").toString(), batch);
    }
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
