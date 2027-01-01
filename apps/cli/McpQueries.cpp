#include "Mcp.h"
#include "library/Search.h"
#include "scheduler/Tasks.h"

#include <QJsonArray>

namespace
{
// 逐行筛选，只保留当前页。查询不调用会刷新缓存、检查磁盘或写入快照的 Library::gallery。
template<typename Project>
QJsonObject page(Query &rows, const QJsonObject &args, Project project, bool single = false)
{
    const auto offset = args.value("offset").toInteger();
    const auto limit = args.value("limit").toInt(20);
    qint64 skipped = 0;
    QJsonArray items;
    QJsonObject result;
    while (rows.next())
    {
        auto item = project();
        if (item.isEmpty() || skipped++ < offset)
        {
            continue;
        }
        if (single)
        {
            return item;
        }
        if (items.size() == limit)
        {
            result.insert("nextOffset", offset + limit);
            break;
        }
        items.append(item);
    }
    if (single)
    {
        throw std::invalid_argument("找不到对应的记录。");
    }
    result.insert("items", items);
    return result;
}

QJsonObject works(Database &db, const QJsonObject &args)
{
    const Search search(args.value("query").toString());
    static const QStringList allowed =
    {
        "text", "pid", "title", "artist", "tag", "type", "ai", "pages", "bookmarks",
        "date", "rating", "favorite", "(", ")", "AND", "OR", "NOT"
    };
    for (const auto &rule : search.rules())
    {
        if (!allowed.contains(rule.field))
        {
            throw std::invalid_argument("此字段不支持通过 MCP 查询。");
        }
    }
    const auto id = args.value("id").toInteger();
    // 不依赖桌面端上次生成的 gallery_group，CLI 刚扫描的作品也要立即可查。
    Query rows(db, R"(
        SELECT w.id,CASE WHEN w.site='pixiv' THEN w.external_id END,s.data,l.data,l.revision,
            (SELECT CASE WHEN f.work_id=w.id THEN f.title ELSE x.title END
             FROM file_ref x JOIN file_location f ON f.id=x.file_id
             WHERE x.work_id=w.id AND x.active=1 ORDER BY x.page,x.file_id LIMIT 1),
            (SELECT CASE WHEN f.work_id=w.id THEN f.artist ELSE x.artist END
             FROM file_ref x JOIN file_location f ON f.id=x.file_id
             WHERE x.work_id=w.id AND x.active=1 ORDER BY x.page,x.file_id LIMIT 1)
        FROM work w LEFT JOIN local_work l ON l.work_id=w.id LEFT JOIN source_info s ON s.work_id=w.id
        WHERE w.id BETWEEN ? AND ? AND (
            EXISTS(SELECT 1 FROM file_ref WHERE work_id=w.id AND active=1)
            OR EXISTS(SELECT 1 FROM media WHERE work_id=w.id)
            OR (s.work_id IS NOT NULL AND EXISTS(SELECT 1 FROM work_origin WHERE work_id=w.id)))
        ORDER BY w.id DESC)", id, id ? id : INT64_MAX);
    return page(rows, args, [&]()
    {
        Card card;
        card.marks = Marks::decode(rows.text(3), rows.number(4));
        if (card.marks.hidden)
        {
            return QJsonObject();
        }
        // 全文搜索也不能借命中结果推测私人备注和个人标签。
        card.marks.note.clear();
        card.marks.tags.clear();
        card.id = rows.number();
        card.pid = rows.text(1);
        card.source = decode(rows.text(2));
        card.title = card.source.value("title").toString(rows.text(5));
        card.artist = card.source.value("artistName").toString(rows.text(6));
        card.tags = card.source.value("tags").toVariant().toStringList();
        card.translations = card.source.value("tagsTranslOnly").toVariant().toStringList();
        if (!search.matches(card))
        {
            return QJsonObject();
        }
        QJsonObject item;
        item.insert("id", card.id);
        item.insert("pid", card.pid);
        item.insert("title", card.title.left(512));
        item.insert("artist", card.artist.left(256));
        item.insert("favorite", card.marks.favorite);
        item.insert("rating", card.marks.rating);
        item.insert("revision", card.marks.revision);
        static const QStringList fields =
        {
            "artistId", "type", "pageCount", "bookmarks", "ai", "publishedAt"
        };
        for (const auto &field : fields)
        {
            item.insert(field, card.source.value(field));
        }
        if (id)
        {
            item.insert("tags", QJsonArray::fromStringList(card.tags));
            item.insert("url", card.link());
        }
        return item;
    }, id != 0);
}
}

QJsonObject queryLibrary(const QString &path, const QString &tool, const QJsonObject &args)
{
    Database db(canonicalDatabase(path), false, true);
    const auto id = args.value("id").toInteger();
    if (tool == "work_search" || tool == "work_get")
    {
        return works(db, args);
    }
    if (tool == "library_status")
    {
        Query row(db, "SELECT (SELECT count(*) FROM library_root),(SELECT count(*) FROM account),"
            "(SELECT count(*) FROM task_run),(SELECT count(*) FROM task_plan WHERE cancelled=0)");
        row.next();
        QJsonObject result;
        result.insert("roots", row.number());
        result.insert("accounts", row.number(1));
        result.insert("tasks", row.number(2));
        result.insert("plans", row.number(3));
        return result;
    }
    if (tool == "root_list")
    {
        Query rows(db, "SELECT id,writable,state FROM library_root JOIN scan_run ON root_id=id ORDER BY id");
        return page(rows, args, [&]()
        {
            QJsonObject item;
            item.insert("id", rows.number());
            item.insert("default", bool(rows.number(1)));
            item.insert("state", rows.text(2));
            return item;
        });
    }
    if (tool == "account_list")
    {
        Query rows(db, "SELECT uid,name,selected FROM account ORDER BY rowid");
        return page(rows, args, [&]()
        {
            QJsonObject item;
            item.insert("uid", rows.text());
            item.insert("name", rows.text(1));
            item.insert("selected", bool(rows.number(2)));
            return item;
        });
    }
    if (tool == "plan_list")
    {
        Query rows(db, "SELECT id,uid,entry,artist,trigger,next_due,paused FROM task_plan WHERE cancelled=0 ORDER BY id DESC");
        return page(rows, args, [&]()
        {
            QJsonObject item;
            item.insert("id", rows.number());
            item.insert("uid", rows.text(1));
            item.insert("entry", rows.text(2));
            item.insert("artist", rows.text(3));
            item.insert("trigger", rows.text(4));
            item.insert("nextDue", rows.number(5));
            item.insert("paused", bool(rows.number(6)));
            return item;
        });
    }
    if (tool == "task_pages")
    {
        Query rows(db, "SELECT pid,page,state,selected FROM task_page WHERE run=? ORDER BY id", id);
        return page(rows, args, [&]()
        {
            QJsonObject item;
            item.insert("pid", rows.text());
            item.insert("page", rows.number(1));
            item.insert("state", rows.text(2));
            item.insert("selected", bool(rows.number(3)));
            return item;
        });
    }
    if (tool == "task_list" || tool == "task_get")
    {
        Query rows(db, R"(
            SELECT t.id,t.uid,t.entry,t.phase,t.paused OR coalesce(p.paused,0)
                OR EXISTS(SELECT 1 FROM download_setting WHERE key='pauseAll' AND value='1'),
                (SELECT count(*) FROM task_page WHERE run=t.id),
                (SELECT count(*) FROM task_page WHERE run=t.id AND state IN ('stored','reused','archived','skipped'))
            FROM task_run t LEFT JOIN plan_run h ON h.run=t.id LEFT JOIN task_plan p ON p.id=h.plan
            WHERE t.id BETWEEN ? AND ? ORDER BY t.id DESC)", id, id ? id : INT64_MAX);
        return page(rows, args, [&]()
        {
            QJsonObject item;
            item.insert("id", rows.number());
            item.insert("uid", rows.text(1));
            item.insert("entry", rows.text(2));
            item.insert("phase", rows.text(3));
            item.insert("paused", bool(rows.number(4)));
            item.insert("total", rows.number(5));
            item.insert("completed", rows.number(6));
            return item;
        }, id != 0);
    }
    throw std::invalid_argument("未知查询。");
}
