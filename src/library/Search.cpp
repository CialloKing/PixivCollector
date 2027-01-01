#include "Search.h"
#include "Recognition.h"

#include <QDate>
#include <QRegularExpression>

namespace
{
[[noreturn]] void invalid(int offset, const QString &message)
{
    throw std::invalid_argument(QString("第 %1 个字符 · %2").arg(offset + 1).arg(message).toStdString());
}

QString key(const QString &text)
{
    return text.normalized(QString::NormalizationForm_KC).toCaseFolded();
}

QDate dateBound(const QString &text, bool upper, int offset)
{
    QString date = text;
    if (text.size() == 4)
    {
        date += upper ? "-12-31" : "-01-01";
    }
    auto result = QDate::fromString(date, Qt::ISODate);
    if (!result.isValid() || result.toString(Qt::ISODate) != date)
    {
        invalid(offset, "请使用年份或 YYYY-MM-DD");
    }
    return result;
}
}

const QMap<QString, QString> &Search::fields()
{
    static const QMap<QString, QString> names =
    {
        {"text","关键词"}, {"pid","PID"}, {"title","标题"}, {"description","简介"},
        {"artist","画师"}, {"tag","精确标签"}, {"rating","评分"}, {"pages","总页数"},
        {"width","封面宽度"}, {"height","封面高度"}, {"bookmarks","站点收藏数"},
        {"likes","点赞数"}, {"views","浏览量"},
        {"date","投稿日期"}, {"type","作品类型"}, {"ai","AI"}, {"status","收录状态"},
        {"category","分类"}, {"color","颜色"}, {"note","备注"}, {"favorite","本地星标"},
        {"account","来源账号 UID"}, {"bookmark","收藏账号 UID"}
    };
    return names;
}

Search::Search(const QString &expression) : length_(int(expression.size()))
{
    static const QRegularExpression url(R"(^https?://(?:www\.)?pixiv\.net/(?:[a-z]{2}/)?artworks/([0-9]+)(?:[/?#].*)?$)");
    int i = 0;
    while (i < length_)
    {
        if (expression[i].isSpace())
        {
            ++i;
            continue;
        }
        if (rules_.size() >= 256)
        {
            invalid(i, "条件过多");
        }
        Rule rule;
        rule.offset = i;
        if (QString("()-").contains(expression[i]))
        {
            rule.field = expression[i] == '-' ? "NOT" : QString(expression[i]);
            ++i;
        }
        else
        {
            bool quoted = false;
            bool hasQuotes = false;
            while (i < length_)
            {
                const QChar ch = expression[i];
                if (!quoted && (ch.isSpace() || ch == '(' || ch == ')'))
                {
                    break;
                }
                ++i;
                if (ch == '"')
                {
                    hasQuotes = true;
                    quoted = !quoted;
                }
                else if (quoted && ch == '\\' && i < length_)
                {
                    rule.value += expression[i++];
                }
                else
                {
                    rule.value += ch;
                }
            }
            if (quoted)
            {
                invalid(rule.offset, "引号未闭合");
            }
            const auto op = rule.value.toUpper();
            const auto match = url.match(rule.value);
            const auto colon = rule.value.indexOf(':');
            if (!hasQuotes && (op == "AND" || op == "OR" || op == "NOT"))
            {
                rule.field = op;
                rule.value.clear();
            }
            else if (match.hasMatch())
            {
                rule.field = "pid";
                rule.value = match.captured(1);
            }
            else if (colon >= 0 && expression[rule.offset] != '"')
            {
                rule.field = rule.value.left(colon).toLower();
                rule.value.remove(0, colon + 1);
                if (!fields().contains(rule.field))
                {
                    invalid(rule.offset, "未知字段 " + rule.field);
                }
            }
            else
            {
                rule.field = "text";
            }
        }
        rules_ << rule;
    }
    if (!rules_.isEmpty())
    {
        predicate_ = group(1, required_);
        if (pos_ < rules_.size())
        {
            invalid(rules_[pos_].offset, "多余的右括号");
        }
    }
}

bool Search::take(const QString &op)
{
    if (pos_ >= rules_.size() || rules_[pos_].field != op)
    {
        return false;
    }
    ++pos_;
    return true;
}

Search::Predicate Search::group(int precedence, QString &required)
{
    Predicate left;
    if (pos_ == rules_.size())
    {
        invalid(length_, "缺少条件");
    }
    const auto &rule = rules_[pos_];
    if (take("NOT"))
    {
        QString ignored;
        left = [inner = group(3, ignored)](const Card &card)
        {
            return !inner(card);
        };
    }
    else if (take("("))
    {
        left = group(1, required);
        if (!take(")"))
        {
            invalid(rule.offset, "缺少右括号");
        }
    }
    else
    {
        left = term(rule);
        if (rule.field == "text" || rule.field == "artist" || rule.field == "title"
            || rule.field == "description" || rule.field == "note" || rule.field == "tag")
        {
            required = key(rule.value);
        }
        ++pos_;
    }
    while (pos_ < rules_.size() && rules_[pos_].field != ")")
    {
        // 相邻条件隐含 AND，绑定强度介于 NOT 和 OR 之间。
        const bool either = rules_[pos_].field == "OR";
        const int level = either ? 1 : 2;
        if (level < precedence)
        {
            break;
        }
        take(either ? "OR" : "AND");
        QString other;
        auto right = group(level + 1, other);
        // 只用必然出现的文本预筛。OR 任一侧都能单独命中，AND 优先保留更具体的长词。
        if (either)
        {
            required.clear();
        }
        else if (other.size() > required.size())
        {
            required = other;
        }
        left = [a = std::move(left), b = std::move(right), either](const Card &card)
        {
            return either ? a(card) || b(card) : a(card) && b(card);
        };
    }
    return left;
}

Search::Predicate Search::term(const Rule &rule)
{
    const auto field = rule.field;
    const auto value = key(rule.value);
    if (value.trimmed().isEmpty())
    {
        invalid(rule.offset, "缺少条件值");
    }
    if (field == "rating" || field == "pages" || field == "width" || field == "height"
        || field == "bookmarks" || field == "likes" || field == "views")
    {
        static const QRegularExpression comparison(R"(^(>=|<=|>|<|=)?([0-9]+)$)");
        const auto match = comparison.match(value);
        bool valid = false;
        const auto n = match.captured(2).toLongLong(&valid);
        if (!valid || (field == "rating" && n > 5))
        {
            invalid(rule.offset, "比较值无效");
        }
        return [field, n, op = match.captured(1)](const Card &card)
        {
            const qint64 actual = field == "rating" ? card.marks.rating
                : field == "width" ? card.cover.size.width() : field == "height" ? card.cover.size.height()
                : field == "pages" ? card.source.value("pageCount").toInteger(-1)
                : card.source.value(field).toInteger(-1);
            return actual >= 0 && (op == ">=" ? actual >= n : op == "<=" ? actual <= n :
                op == ">" ? actual > n : op == "<" ? actual < n : actual == n);
        };
    }
    if (field == "account" || field == "bookmark")
    {
        if (!validPid(value))
        {
            invalid(rule.offset, "请输入账号的数字 UID");
        }
        if (field == "bookmark")
        {
            return [value](const Card &card)
            {
                return card.bookmarked(value);
            };
        }
        return [value](const Card &card)
        {
            return std::any_of(card.origins.cbegin(), card.origins.cend(), [&](const Origin &origin)
            {
                return origin.uid == value;
            });
        };
    }
    if (field == "date")
    {
        const auto parts = value.split("..");
        const auto first = dateBound(parts.first(), false, rule.offset);
        const auto last = dateBound(parts.last(), true, rule.offset);
        if (parts.size() > 2 || first > last)
        {
            invalid(rule.offset, "日期范围无效");
        }
        return [first, last](const Card &card)
        {
            const auto date = QDate::fromString(card.source.value("publishedAt").toString().left(10), Qt::ISODate);
            return date >= first && date <= last;
        };
    }
    if ((field == "ai" || field == "favorite") && value != "true" && value != "false"
        && !(field == "ai" && value == "unknown"))
    {
        invalid(rule.offset, "请输入 true、false 或 AI 的 unknown");
    }
    if (field == "status" && value != "incomplete" && value != "complete" && value != "offline" && value != "pending")
    {
        invalid(rule.offset, "状态须为 incomplete、complete、offline 或 pending");
    }
    return [field, value](const Card &card)
    {
        const auto &marks = card.marks;
        if (field == "status")
        {
            return value == "incomplete" ? card.incomplete() : value == "pending" ? card.pending :
                value == "offline" ? card.cover.status == "offline" :
                card.source.value("pageCount").toInt() > 0 && !card.incomplete();
        }
        if (field == "ai")
        {
            auto ai = card.source.value("ai").toVariant().toString().toLower();
            return (ai.isEmpty() ? "unknown" : ai) == value;
        }
        if (field == "favorite")
        {
            return marks.favorite == (value == "true");
        }
        if (field == "category")
        {
            for (const auto &path : marks.categories)
            {
                if (key(path) == value || key(path).startsWith(value + '/'))
                {
                    return true;
                }
            }
            return false;
        }
        if (field == "pid" || field == "type" || field == "color")
        {
            return value == key(field == "pid" ? card.pid : field == "color" ? marks.color : card.source.value(field).toString());
        }
        if (field == "title" || field == "artist" || field == "note" || field == "description")
        {
            return key(field == "title" ? card.title : field == "artist" ? card.artist :
                field == "note" ? marks.note : card.source.value(field).toString()).contains(value);
        }
        const auto contains = [&](const QStringList &labels)
        {
            for (const auto &label : labels)
            {
                if (field == "tag" ? key(label) == value : key(label).contains(value))
                {
                    return true;
                }
            }
            return false;
        };
        return contains(card.tags) || contains(card.aliases) || contains(card.translations) || contains(marks.tags)
            || (field == "text" && (card.pid == value || contains(card.pastTags) || key(card.name()).contains(value)
                || key(card.artist).contains(value) || key(card.source.value("description").toString()).contains(value)
                || key(marks.note).contains(value)));
    };
}

QString Search::exactPid() const
{
    // 裸数字仍需同时检索标题和备注，不能提前丢弃其他匹配。
    return rules_.size() == 1 && rules_.first().field == "pid" ? key(rules_.first().value) : QString();
}

bool Search::matches(const Card &card) const
{
    return !predicate_ || predicate_(card);
}

const QList<Rule> &Search::rules() const
{
    return rules_;
}

QString Search::expression(const QList<Rule> &rules)
{
    QStringList parts;
    for (const auto &rule : rules)
    {
        if (fields().contains(rule.field))
        {
            auto value = rule.value;
            value.replace("\\", "\\\\").replace("\"", "\\\"");
            parts << rule.field + ":\"" + value + "\"";
        }
        else
        {
            parts << rule.field;
        }
    }
    return parts.join(' ');
}

namespace
{
// 各字段独立规范化，分隔符只用于缩小候选集；跨字段、别名和 PID 仍由原谓词复核。
QString document(const Card &card)
{
    QString result = card.pid;
    const auto add = [&](const QString &value)
    {
        if (!value.isEmpty())
        {
            result += QChar::Null;
            result += key(value);
        }
    };
    add(card.name());
    add(card.artist);
    add(card.source.value("description").toString());
    add(card.marks.note);
    const QStringList *lists[] =
    {
        &card.tags, &card.aliases, &card.translations, &card.marks.tags, &card.pastTags
    };
    for (const auto *labels : lists)
    {
        for (const auto &label : *labels)
        {
            add(label);
        }
    }
    return result;
}
}

const Gallery &GalleryIndex::catalog()
{
    auto &db = library_.database();
    Query version(db, "SELECT value FROM gallery_revision WHERE id=1");
    if (!version.next())
    {
        throw std::runtime_error("缺少图库修订记录。");
    }
    const auto revision = version.number();
    version.next();
    QList<qint64> offline;
    for (const auto &root : library_.roots())
    {
        if (!root.online)
        {
            offline.append(root.id);
        }
    }
    if (revision_ != revision || offline_ != offline)
    {
        invalidate();
        catalog_ = library_.gallery();
        pidIndex_.clear();
        pidIndex_.reserve(catalog_.cards.size());
        documents_.clear();
        documents_.reserve(catalog_.cards.size());
        hasHidden_ = false;
        for (qsizetype i = 0; i < catalog_.cards.size(); ++i)
        {
            const auto &card = catalog_.cards.at(i);
            hasHidden_ |= card.marks.hidden;
            documents_.append(document(card));
            const auto &pid = card.pid;
            if (!pid.isEmpty())
            {
                pidIndex_.insert(pid, i);
            }
        }
        // 记住加载前的版本，加载期间其他连接提交的变动会在下次查询时生效。
        revision_ = sqlite3_get_autocommit(db.handle()) ? revision : -1;
        offline_ = offline;
    }
    return catalog_;
}

Gallery GalleryIndex::select(const QString &scope, const QString &text, int order)
{
    const Search search(text);
    catalog();
    if (text.isEmpty() && scope == "all" && order == 0 && !hasHidden_)
    {
        return catalog_;
    }
    Gallery result;
    result.shared = catalog_.shared;
    const auto include = [&](const Card &card)
    {
        if (card.marks.hidden == (scope == "hidden") && (scope != "heart" || card.bookmarked())
            && (scope != "pending" || card.pending) && search.matches(card))
        {
            result.cards.append(card);
        }
    };
    const auto pid = search.exactPid();
    if (!pid.isEmpty())
    {
        const auto found = pidIndex_.constFind(pid);
        if (found != pidIndex_.cend())
        {
            include(catalog_.cards.at(*found));
        }
    }
    else
    {
        const auto &needle = search.requiredText();
        for (qsizetype i = 0; i < catalog_.cards.size(); ++i)
        {
            if (needle.isEmpty() || documents_.at(i).contains(needle))
            {
                include(catalog_.cards.at(i));
            }
        }
    }
    result.recount();
    const auto less = [&](const Card &a, const Card &b)
    {
        if ((a.pid == text) != (b.pid == text) && !text.isEmpty())
        {
            return a.pid == text;
        }
        if (order == 2 && a.marks.rating != b.marks.rating)
        {
            return a.marks.rating > b.marks.rating;
        }
        if (order == 3 && a.name() != b.name())
        {
            return a.name() < b.name();
        }
        const auto left = std::tie(a.added, a.id);
        const auto right = std::tie(b.added, b.id);
        return order == 1 ? left < right : left > right;
    };
    // 默认顺序已由数据库保证，普通关键词仅需把同号作品提到最前。
    if (order != 0)
    {
        std::sort(result.cards.begin(), result.cards.end(), less);
    }
    else if (pidIndex_.contains(text))
    {
        const auto match = std::find_if(result.cards.cbegin(), result.cards.cend(), [&](const Card &card)
        {
            return card.pid == text;
        });
        if (match != result.cards.cend())
        {
            result.cards.move(match - result.cards.cbegin(), 0);
        }
    }
    return result;
}
