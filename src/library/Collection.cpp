#include "Library.h"
#include "Search.h"

#include <QJsonArray>
#include <QJsonDocument>

namespace
{
QString compact(const QJsonDocument &doc)
{
    return QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
}

QStringList unique(QStringList values)
{
    for (auto &value : values)
    {
        value = value.trimmed();
    }
    values.removeAll(QString());
    values.removeDuplicates();
    return values;
}
}

int Card::total() const
{
    const int count = source.value("pageCount").toInt();
    return qMax(count, highest < INT_MAX ? highest + 1 : INT_MAX);
}

bool Card::incomplete() const
{
    return present < total();
}

bool Card::bookmarked(const QString &uid) const
{
    // 一个账号可能通过多个入口取得同一件作品，来源本身不代表已收藏。
    return std::any_of(origins.cbegin(), origins.cend(), [&](const Origin &origin)
    {
        return origin.bookmarked == true && (uid.isEmpty() || origin.uid == uid);
    });
}

QString Card::link() const
{
    return pid.isEmpty() ? QString() : "https://www.pixiv.net/artworks/" + pid;
}

QString Card::name() const
{
    if (!title.isEmpty())
    {
        return title;
    }
    return pid.isEmpty() ? cover.relative.section('/', -1) : "PID " + pid;
}

void saveSource(Database &db, qint64 work, const QString &pid, const QJsonObject &source)
{
    // 人工归属优先，不能把原文件的另一部作品资料挂在用户确认的 PID 上。
    Query row(db, R"(
        SELECT data,past_tags FROM work w LEFT JOIN source_info s ON w.id=s.work_id
        WHERE w.id=? AND site='pixiv' AND external_id=?)", work, pid);
    if (!row.next())
    {
        return;
    }
    const auto data = compact(QJsonDocument(source));
    if (row.text() == data)
    {
        return;
    }
    auto past = QJsonDocument::fromJson(row.text(1).toUtf8()).array().toVariantList();
    const auto old = QJsonDocument::fromJson(row.text().toUtf8()).object().value("tags").toArray();
    const auto current = source.value("tags").toArray();
    for (const auto &tag : old)
    {
        if (!current.contains(tag) && !past.contains(tag.toVariant()))
        {
            past.append(tag.toVariant());
        }
    }
    Query(db, "INSERT OR REPLACE INTO source_info VALUES(?,?,?)",
        work, data, compact(QJsonDocument(QJsonArray::fromVariantList(past)))).next();
}

QString Marks::encode() const
{
    QJsonObject data;
    data.insert("favorite", favorite);
    data.insert("hidden", hidden);
    data.insert("rating", rating);
    data.insert("note", note);
    data.insert("color", color);
    data.insert("tags", QJsonArray::fromStringList(unique(tags)));
    data.insert("categories", QJsonArray::fromStringList(unique(categories)));
    return compact(QJsonDocument(data));
}

Marks Marks::decode(const QString &data, qint64 revision)
{
    const auto json = QJsonDocument::fromJson(data.toUtf8()).object();
    Marks value;
    value.favorite = json.value("favorite").toBool();
    value.hidden = json.value("hidden").toBool();
    value.rating = json.value("rating").toInt();
    value.note = json.value("note").toString();
    value.color = json.value("color").toString();
    value.tags = json.value("tags").toVariant().toStringList();
    value.categories = json.value("categories").toVariant().toStringList();
    value.revision = revision;
    return value;
}

void Library::setMarks(qint64 work, const Marks &value)
{
    if (value.rating < 0 || value.rating > 5)
    {
        throw std::runtime_error("评分须在 0～5 之间。");
    }
    for (const auto &path : value.categories)
    {
        for (const auto &part : path.split('/'))
        {
            if (part.trimmed().isEmpty())
            {
                throw std::runtime_error("分类层级不能为空。");
            }
        }
    }
    // 比较版本而非字段值，避免一次撤销覆盖中间发生过的编辑。
    Query(*db_, R"(
        INSERT INTO local_work SELECT ?,?,1 WHERE ?=0 OR EXISTS(SELECT 1 FROM local_work WHERE work_id=?)
        ON CONFLICT(work_id) DO UPDATE SET data=excluded.data,revision=revision+1 WHERE revision=?)",
        work, value.encode(), value.revision, work, value.revision).next();
    if (!sqlite3_changes(db_->handle()))
    {
        throw std::runtime_error("作品已被修改，已跳过。");
    }
}

void carryLocalMarks(Database &db, qint64 file, qint64 work)
{
    // 未识别文件确认后会释放临时作品，先把本地整理带到目标作品。
    Query row(db, R"(
        SELECT l.data,t.data FROM file_location f JOIN work w ON f.work_id=w.id
        JOIN local_work l ON w.id=l.work_id LEFT JOIN local_work t ON t.work_id=?
        WHERE f.id=? AND w.id<>? AND w.site='local')", work, file, work);
    if (!row.next())
    {
        return;
    }
    auto from = Marks::decode(row.text(), 0);
    auto to = Marks::decode(row.text(1), 0);
    to.favorite |= from.favorite;
    to.hidden |= from.hidden;
    to.tags += from.tags;
    to.categories += from.categories;
    if (!to.rating)
    {
        to.rating = from.rating;
    }
    if (to.color.isEmpty())
    {
        to.color = from.color;
    }
    if (!from.note.isEmpty() && to.note != from.note)
    {
        to.note += (to.note.isEmpty() ? QString() : "\n") + from.note;
    }
    Query(db, "INSERT INTO local_work VALUES(?,?,1) ON CONFLICT(work_id) DO UPDATE SET data=excluded.data,revision=revision+1",
        work, to.encode()).next();
}

QMap<QString, TagEntry> Library::dictionary()
{
    QMap<QString, TagEntry> result;
    Query row(*db_, "SELECT original,translation,aliases FROM dictionary ORDER BY original");
    while (row.next())
    {
        auto &entry = result[row.text()];
        entry.translation = row.text(1);
        entry.aliases = QJsonDocument::fromJson(row.text(2).toUtf8()).toVariant().toStringList();
    }
    return result;
}

void Library::defineTag(const QString &tag, const TagEntry &entry)
{
    if (tag.trimmed().isEmpty())
    {
        throw std::runtime_error("原始标签不能为空。");
    }
    Query(*db_, "INSERT OR REPLACE INTO dictionary VALUES(?,?,?)", tag.trimmed(), entry.translation.trimmed(),
        compact(QJsonDocument(QJsonArray::fromStringList(unique(entry.aliases))))).next();
}

QMap<QString, QString> Library::collections()
{
    QMap<QString, QString> result;
    Query row(*db_, "SELECT name,expression FROM smart_collection");
    while (row.next())
    {
        result.insert(row.text(), row.text(1));
    }
    return result;
}

void Library::saveCollection(const QString &name, const QString &expression)
{
    if (name.trimmed().isEmpty() || expression.trimmed().isEmpty())
    {
        throw std::runtime_error("智能分类名称与条件不能为空。");
    }
    const Search validated(expression);
    Query(*db_, "INSERT OR REPLACE INTO smart_collection VALUES(?,?)", name.trimmed(), expression).next();
}

void Library::removeCollection(const QString &name)
{
    Query(*db_, "DELETE FROM smart_collection WHERE name=?", name).next();
}
