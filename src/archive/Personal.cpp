#include "Backup.h"
#include "library/Media.h"
#include "scheduler/Tasks.h"
#include "filter/Rules.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QUuid>

namespace
{
QJsonArray rows(Database &db, const char *sql)
{
    QJsonArray items;
    Query query(db, sql);
    while (query.next())
    {
        items.append(decode(query.text()));
    }
    return items;
}

QJsonObject subscription(const QJsonObject &snapshot)
{
    // 不携带运行编号、原目录、导入文件、代理或账号会话。
    const QStringList fields =
    {
        "mode", "pattern", "filter", "reviewDays", "sidecar", "description", "rate", "history", "since", "days", "limit", "scope"
    };
    QJsonObject allowed;
    for (const auto &field : fields)
    {
        allowed.insert(field, snapshot.value(field));
    }
    return allowed;
}
}

void exportPersonal(Library &library, const QString &target)
{
    auto &db = library.database();
    Transaction tx(db);
    QJsonObject data;
    data.insert("schemaVersion", 1);
    data.insert("type", "PixivCollector.personal");
    data.insert("marks", rows(db, R"(
        SELECT json_object('site',w.site,'key',w.external_id,'marks',json(l.data),
            'hash',(SELECT b.sha256 FROM file_location f JOIN blob_content b ON b.id=f.content_id
                WHERE f.work_id=w.id LIMIT 1))
        FROM work w JOIN local_work l ON w.id=l.work_id)"));
    data.insert("dictionary", rows(db, "SELECT json_object('tag',original,'name',translation,'aliases',json(aliases)) FROM dictionary"));
    data.insert("collections", rows(db, "SELECT json_object('name',name,'expression',expression) FROM smart_collection"));
    data.insert("exclusions", rows(db, "SELECT json_object('kind',kind,'value',value,'page',page) FROM exclusion"));
    data.insert("filters", decode(Tasks(library).setting("filters")));
    QJsonArray plans;
    Query query(db, R"(
        SELECT json_object('uid',uid,'artist',artist,'trigger',trigger,'expression',expression,'zone',zone,
            'monthly',full_due>0,'folder',folder,'note',note),snapshot
        FROM task_plan WHERE artist<>'' AND cancelled=0)");
    while (query.next())
    {
        auto plan = decode(query.text());
        const auto snapshot = decode(query.text(1));
        plan.insert("options", subscription(snapshot));
        plan.insert("timeWindow", TimeWindow::read(snapshot.value("timeWindow")).json());
        plans.append(plan);
    }
    data.insert("subscriptions", plans);
    tx.commit();
    storeBytes(target, QJsonDocument(data).toJson());
}

QString importPersonal(Library &library, const QString &source)
{
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024 * 1024)
    {
        throw std::runtime_error("无法读取个人数据或文件超过 256 MiB。");
    }
    const auto data = QJsonDocument::fromJson(file.readAll()).object();
    if (data.value("schemaVersion") != 1 || data.value("type") != "PixivCollector.personal")
    {
        throw std::invalid_argument("无法识别个人数据版本。");
    }
    auto &db = library.database();
    if (!library.settings())
    {
        QDir().mkpath(backupFolder(library));
    }
    const auto path = QDir(backupFolder(library)).filePath("before-import-" + QUuid::createUuid().toString(QUuid::Id128) + ".db");
    saveSnapshot(db, path);
    Transaction tx(db);
    Tasks tasks(library);
    int skipped = 0;
    int imported = 0;
    for (const auto &value : data.value("marks").toArray())
    {
        const auto item = value.toObject();
        const auto site = item.value("site").toString();
        Query work(db, R"(SELECT DISTINCT w.id FROM work w LEFT JOIN file_location f ON w.id=f.work_id
            LEFT JOIN blob_content b ON b.id=f.content_id WHERE w.site=? AND
            (w.external_id=? OR (w.site='local' AND b.sha256=?)))",
            site, item.value("key").toString(), item.value("hash").toString());
        const auto id = work.next() ? work.number() : 0;
        if (!id || work.next() || Query(db, "SELECT 1 FROM local_work WHERE work_id=?", id).next())
        {
            ++skipped;
            continue;
        }
        library.setMarks(id, Marks::decode(encode(item.value("marks").toObject()), 0));
        ++imported;
    }
    for (const auto &value : data.value("dictionary").toArray())
    {
        const auto item = value.toObject();
        TagEntry entry;
        entry.translation = item["name"].toString();
        entry.aliases = item["aliases"].toVariant().toStringList();
        library.defineTag(item["tag"].toString(), entry);
    }
    for (const auto &value : data.value("collections").toArray())
    {
        const auto item = value.toObject();
        library.saveCollection(item["name"].toString(), item["expression"].toString());
    }
    for (const auto &value : data.value("exclusions").toArray())
    {
        const auto item = value.toObject();
        Query(db, "INSERT OR IGNORE INTO exclusion VALUES(?,?,?)", item["kind"].toString(),
            item["value"].toString(), item["page"].toInt(-1)).next();
    }
    auto filters = decode(tasks.setting("filters"));
    const auto presets = data.value("filters").toObject();
    for (auto it = presets.begin(); it != presets.end(); ++it)
    {
        Rules::validate(it->toObject());
        filters.insert(it.key(), it.value());
    }
    tasks.save("filters", encode(filters));
    int subscriptions = 0;
    for (const auto &value : data.value("subscriptions").toArray())
    {
        const auto item = value.toObject();
        Plan plan;
        plan.source.uid = item["uid"].toString();
        plan.source.options = subscription(item["options"].toObject());
        if (plan.source.options.value("mode") != "仅建档")
        {
            plan.source.root = writableRoot(library).id;
        }
        plan.artist = item["artist"].toString();
        plan.folder = item["folder"].toString();
        plan.note = item["note"].toString();
        plan.monthly = item["monthly"].toInt() != 0;
        plan.schedule.trigger = item["trigger"].toString();
        plan.schedule.expression = item["expression"].toString();
        plan.schedule.zone = item["zone"].toString().toUtf8();
        plan.schedule.window = TimeWindow::read(item["timeWindow"]);
        subscriptions += tasks.restoreSubscription(plan);
    }
    tx.commit();
    return QString("导入 %1 件整理信息 · 跳过已有或无法唯一匹配的 %2 件 · 新增暂停的订阅 %3 个\n导入前快照 %4")
        .arg(imported).arg(skipped).arg(subscriptions).arg(path);
}
