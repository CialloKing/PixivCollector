#include "Rules.h"

#include <QDateTime>
#include <QRegularExpression>
#include <cmath>
#include <stdexcept>

namespace Rules
{
const QMap<QString, QString> &fields()
{
    static const auto names = []()
    {
        QMap<QString, QString> result;
        result.insert("type", "类型");
        result.insert("rating", "分级");
        result.insert("pageCount", "页数");
        result.insert("ext", "扩展名");
        result.insert("bytes", "字节");
        result.insert("width", "宽度");
        result.insert("height", "高度");
        result.insert("ratio", "宽高比");
        result.insert("pixels", "像素");
        result.insert("direction", "方向");
        result.insert("bookmarks", "收藏数");
        result.insert("views", "浏览量");
        result.insert("likes", "点赞数");
        result.insert("daily", "日均收藏");
        result.insert("publishedAt", "投稿日期");
        result.insert("updatedAt", "更新日期");
        result.insert("age", "已发布天数");
        result.insert("tags", "标签");
        result.insert("title", "标题");
        result.insert("description", "简介");
        result.insert("artistName", "画师名");
        result.insert("artistId", "画师 UID");
        result.insert("local", "本地状态");
        result.insert("hidden", "本地隐藏");
        result.insert("ai", "AI 标记");
        result.insert("aiTag", "AI 标签线索");
        return result;
    }();
    return names;
}

const QStringList &operators()
{
    static const QStringList options =
    {
        "等于","至少","至多","含有","全部包含","任一包含","正则","不含"
    };
    return options;
}

const QStringList &modes()
{
    static const QStringList options =
    {
        "任一页","所有页","封面","逐页"
    };
    return options;
}

namespace
{
void check(const QJsonObject &node, int depth, int &count)
{
    if (depth > 12 || ++count > 128)
    {
        throw std::invalid_argument("规则过深或超过 128 个条件。");
    }
    const auto op = node.value("op").toString();
    if (op == "AND" || op == "OR" || op == "NOT")
    {
        const auto children = node.value("children").toArray();
        if (children.isEmpty() || (op == "NOT" && children.size() != 1))
        {
            throw std::invalid_argument("分组不能为空，NOT 需要一个子条件。");
        }
        for (const auto &child : children)
        {
            check(child.toObject(), depth + 1, count);
        }
        return;
    }
    const auto field = node.value("field").toString();
    const auto value = node.value("value").toString();
    if (!fields().contains(field) || !operators().contains(op) || value.trimmed().isEmpty() || value.size() > 512)
    {
        throw std::invalid_argument("缺少字段、比较方式或有效的条件值。");
    }
    if (op == "正则" && !QRegularExpression(value).isValid())
    {
        throw std::invalid_argument("正则表达式无效。");
    }
    if (op == "至少" || op == "至多")
    {
        bool ok = false;
        const double limit = value.toDouble(&ok);
        if (field.endsWith("At") ? !QDate::fromString(value, Qt::ISODate).isValid() : !ok || !std::isfinite(limit))
        {
            throw std::invalid_argument("上下限请填写数值，日期使用 YYYY-MM-DD。");
        }
    }
}

Decision combine(const QString &op, const QList<Decision> &list, bool explain = true)
{
    Decision result;
    const int decisive = op == "AND" ? 0 : 1;
    result.match = 1 - decisive;
    result.mayPass = op == "AND";
    result.mayFail = op == "OR";
    QStringList reasons;
    for (const auto &item : list)
    {
        if (item.match == decisive || (item.match < 0 && result.match != decisive))
        {
            result.match = item.match;
        }
        result.mayPass = decisive ? result.mayPass || item.mayPass : result.mayPass && item.mayPass;
        result.mayFail = decisive ? result.mayFail && item.mayFail : result.mayFail || item.mayFail;
        if (explain)
        {
            reasons << item.reason;
        }
    }
    result.reason = "(" + reasons.join(" " + op + " ") + ")";
    return result;
}

Decision test(const QJsonObject &node, const QJsonObject &data)
{
    Decision result;
    if (node.isEmpty())
    {
        result.match = 1;
        result.mayPass = true;
        result.reason = "不限";
        return result;
    }
    const auto op = node.value("op").toString();
    if (op == "AND" || op == "OR" || op == "NOT")
    {
        QList<Decision> children;
        for (const auto &child : node.value("children").toArray())
        {
            children << test(child.toObject(), data);
        }
        if (op != "NOT")
        {
            return combine(op, children);
        }
        result = children.first();
        result.reason.prepend("NOT ");
        std::swap(result.mayPass, result.mayFail);
        if (result.match >= 0)
        {
            result.match = !result.match;
        }
        return result;
    }
    const auto key = node.value("field").toString();
    const auto actual = data.value(key);
    const auto value = node.value("value").toString();
    const auto text = actual.isArray() ? actual.toVariant().toStringList().join("、") : actual.toVariant().toString();
    result.reason = fields().value(key) + op + value;
    if (actual.isUndefined() || actual.isNull())
    {
        result.reason += "（待判断）";
        return result;
    }
    result.reason += "（" + text.left(120) + "）";
    const auto contains = [&](const QString &part)
    {
        return actual.isArray() ? actual.toArray().contains(part.trimmed())
                                : text.contains(part.trimmed(), Qt::CaseInsensitive);
    };
    if (op == "至少" || op == "至多")
    {
        if (key.endsWith("At"))
        {
            result.match = op == "至少" ? text.left(10) >= value : text.left(10) <= value;
        }
        else if (actual.isDouble())
        {
            result.match = op == "至少" ? actual.toDouble() >= value.toDouble() : actual.toDouble() <= value.toDouble();
        }
    }
    else if (op == "等于")
    {
        if (actual.isDouble())
        {
            bool ok = false;
            const auto number = value.toDouble(&ok);
            result.match = ok && actual.toDouble() == number;
        }
        else
        {
            result.match = (key.endsWith("At") ? text.left(10) : text).compare(value, Qt::CaseInsensitive) == 0;
        }
    }
    else if (op == "正则")
    {
        result.match = QRegularExpression(value).match(text).hasMatch();
    }
    else if (op == "全部包含" || op == "任一包含")
    {
        const auto parts = value.split(',', Qt::SkipEmptyParts);
        result.match = op == "全部包含" ? std::all_of(parts.begin(), parts.end(), contains)
                                         : std::any_of(parts.begin(), parts.end(), contains);
    }
    else
    {
        result.match = contains(value) != (op == "不含");
    }
    // 保留正反两种可能供 NOT 使用。缺失值不能被当成热度不足。
    result.mayPass = result.match == 1;
    result.mayFail = result.match == 0;
    if (actual.isDouble() && (key == "bookmarks" || key == "views" || key == "likes"))
    {
        const auto limit = value.toDouble();
        result.mayPass |= op == "至少" || (op == "等于" && limit > actual.toDouble() && limit == std::floor(limit));
        result.mayFail |= op == "至多" || op == "等于";
    }
    return result;
}
}

void validate(const QJsonObject &preset)
{
    if (preset.isEmpty())
    {
        return;
    }
    if (preset.value("schemaVersion") != 1 || !modes().contains(preset.value("mode").toString()))
    {
        throw std::invalid_argument("筛选预设的版本或多页模式不支持。");
    }
    int count = 0;
    check(preset.value("rule").toObject(), 0, count);
}

QList<Decision> evaluate(const QJsonObject &preset, const QJsonObject &work, const QJsonArray &pages)
{
    validate(preset);
    QList<Decision> results;
    for (const auto &entry : pages)
    {
        auto data = work;
        const QStringList dates =
        {
            "publishedAt", "updatedAt"
        };
        for (const auto &name : dates)
        {
            const auto date = QDateTime::fromString(data.value(name).toString(), Qt::ISODate);
            if (date.isValid())
            {
                data.insert(name, date.toLocalTime().date().toString(Qt::ISODate));
            }
            else
            {
                data.remove(name);
            }
        }
        const auto page = entry.toObject();
        for (auto it = page.begin(); it != page.end(); ++it)
        {
            data.insert(it.key(), it.value());
        }
        const double width = data.value("width").toDouble();
        const double height = data.value("height").toDouble();
        if (width > 0 && height > 0)
        {
            data.insert("ratio", width / height);
            data.insert("pixels", width * height);
            data.insert("direction", width == height ? "方形" : width > height ? "横图" : "竖图");
        }
        results << test(preset.value("rule").toObject(), data);
    }
    const auto mode = preset.value("mode").toString("逐页");
    if (!results.isEmpty() && mode != "逐页")
    {
        const Decision summary = mode == "封面" ? results.first()
            : combine(mode == "所有页" ? "AND" : "OR", results, false);
        const int match = summary.match;
        for (auto &item : results)
        {
            item.reason += " · " + mode + (match < 0 ? "待判断" : match ? "通过" : "排除");
            item.match = match;
            item.mayPass = summary.mayPass;
            item.mayFail = summary.mayFail;
        }
    }
    return results;
}
}
