#include "Tasks.h"
#include "filter/Rules.h"
#include "image/Convert.h"
#include "library/Recognition.h"

namespace
{
void storeTiming(QJsonObject &options, const Schedule &schedule, Appointment next, Appointment full)
{
    // 实际到期值仍由索引查询使用，基准只在推进计划时读取。
    options.insert("timeWindow", schedule.window.json());
    options.insert("nominal", next.nominal);
    options.insert("fullNominal", full.nominal);
}

bool busy(Database &db, qint64 plan)
{
    return Query(db, R"(
        SELECT 1 FROM plan_run h JOIN task_run t ON t.id=h.run
        WHERE h.plan=? AND t.phase NOT IN ('done','cancelled'))", plan).next();
}

void configureBookmark(Database &db, QJsonObject &options, const QJsonObject &choice, qint64 now)
{
    const auto previous = options.take("autoBookmark").toObject();
    if (choice.isEmpty())
    {
        return;
    }
    const auto uid = choice.value("uid").toString();
    const auto hidden = choice.value("private").toBool(true);
    if (options.value("mode") == "仅建档" || !validPid(uid)
        || !Query(db, "SELECT 1 FROM account WHERE uid=?", uid).next())
    {
        throw std::invalid_argument("收藏并下载需要选择已登记的收藏账号和下载模式。");
    }
    QJsonObject setting;
    setting.insert("uid", uid);
    setting.insert("private", hidden);
    // 修改计划时间或备注时保留起点，换号或重新开启时不追补之前的投稿。
    const bool same = previous.value("uid") == uid && previous.value("private") == hidden;
    setting.insert("since", same ? previous.value("since").toInteger(now) : now);
    options.insert("autoBookmark", setting);
}
}

qint64 Tasks::automate(Plan plan, qint64 now)
{
    plan.source.options.remove("autoBookmark");
    Transaction tx(db_);
    const auto id = addPlan(plan, now);
    tx.commit();
    return id;
}

int Tasks::subscribe(Plan plan, const QStringList &artists)
{
    const auto now = QDateTime::currentSecsSinceEpoch();
    auto &options = plan.source.options;
    plan.source.entry = "画师";
    if (!options.contains("history"))
    {
        options.insert("history", artists.size() == 1 ? "全部历史" : "仅未来");
    }
    options.insert("since", now);
    Transaction tx(db_);
    const auto bookmark = options.take("autoBookmark").toObject();
    configureBookmark(db_, options, bookmark, now);
    int added = 0;
    for (const auto &artist : artists)
    {
        if (Query(db_, "SELECT 1 FROM task_plan WHERE uid=? AND artist=? AND cancelled=0",
            plan.source.uid, artist).next())
        {
            continue;
        }
        plan.artist = artist;
        options.insert("query", artist);
        addPlan(plan, now);
        ++added;
    }
    tx.commit();
    return added;
}

bool Tasks::restoreSubscription(Plan plan)
{
    auto &source = plan.source;
    if (!validPid(source.uid) || !validPid(plan.artist))
    {
        throw std::invalid_argument("订阅账号或画师编号无效。");
    }
    if (Query(db_, "SELECT 1 FROM task_plan WHERE uid=? AND artist=? AND cancelled=0",
        source.uid, plan.artist).next())
    {
        return false;
    }
    Query(db_, "INSERT OR IGNORE INTO account VALUES(?,?,lower(hex(randomblob(16))),0,0)",
        source.uid, source.uid).next();
    source.entry = "画师";
    source.options.remove("autoBookmark");
    source.options.insert("query", plan.artist);
    addPlan(plan, QDateTime::currentSecsSinceEpoch(), true);
    return true;
}

qint64 Tasks::addPlan(Plan plan, qint64 now, bool restoring)
{
    auto &run = plan.source;
    if (!run.id)
    {
        run.options = taskOptions(library_.settings() ? library_.settings()->values() : QJsonObject(),
            run.uid, run.options);
        run.rate = run.options.value("rate").toInt();
    }
    const auto &schedule = plan.schedule;
    const auto owner = run.options.value("owner").toString();
    const bool monitor = run.entry == "收藏" && validPid(owner);
    if (monitor)
    {
        if (!validPid(run.uid) || owner == run.uid || !run.root || run.options.value("visibility") == "hide"
            || run.options.value("limit").toInt() || !plan.artist.isEmpty() || run.id)
        {
            throw std::invalid_argument("请选择另一账号的公开收藏页、执行账号和归档目录。");
        }
        if (Query(db_, "SELECT 1 FROM task_plan WHERE cancelled=0 AND entry='收藏' AND json_extract(snapshot,'$.owner')=?",
            owner).next())
        {
            throw std::invalid_argument("此收藏页已有监控计划。");
        }
        run.options.insert("visibility", "show");
        run.options.insert("mode", "直接下载");
    }
    if (run.plan || run.options.contains("reviewOrigin") || (!run.id && !monitor && !validPid(plan.artist)))
    {
        throw std::invalid_argument("请从独立运行创建计划，或填写有效的画师编号。");
    }
    Rules::validate(run.options.value("filter").toObject());
    if (run.options.value("mode") != "仅建档")
    {
        run.options.insert("mode", "直接下载");
    }
    // 计划沿用已确认的清单内容，不能再次消费手动导入文件的变更位置。
    run.options.remove("file");
    run.options.insert("priority", 1);
    run.options.insert("rate", run.rate);
    if (run.id)
    {
        run.options.insert("previous", run.id);
    }
    const auto next = schedule.reserve(now);
    const auto full = plan.monthly ? schedule.monthly(now) : Appointment();
    storeTiming(run.options, schedule, next, full);
    Query(db_, R"(
        INSERT INTO task_plan(uid,entry,root_id,snapshot,created,trigger,expression,zone,next_due,full_due,artist,folder,note)
        VALUES(?,?,nullif(?,0),?,?,?,?,?,?,?,?,?,?))",
        run.uid, run.entry, run.root, encode(run.options), now, schedule.trigger, schedule.expression,
        QString::fromUtf8(schedule.zone), next.due, full.due,
        plan.artist, plan.folder, plan.note).next();
    const auto id = sqlite3_last_insert_rowid(db_.handle());
    if (restoring)
    {
        Query(db_, "UPDATE task_plan SET paused=1 WHERE id=?", id).next();
    }
    else if (run.id)
    {
        Query(db_, "INSERT INTO plan_run VALUES(?,?,'原任务')", run.id, id).next();
        if (run.phase == "done" || run.phase == "preview" || run.phase == "queue")
        {
            run.plan = id;
            reconcile(run);
        }
    }
    else
    {
        launch(id, now, true);
    }
    return id;
}

void Tasks::revise(qint64 plan, const Schedule &schedule, bool monthly, const QString &folder, const QString &note,
    const QJsonObject &bookmark, const QJsonObject &output)
{
    const auto now = QDateTime::currentSecsSinceEpoch();
    Transaction tx(db_);
    Query row(db_, R"(
        SELECT artist,snapshot,trigger,expression,zone,next_due,full_due
        FROM task_plan WHERE id=? AND cancelled=0)", plan);
    if (!row.next())
    {
        throw std::invalid_argument("计划不存在或已取消。");
    }
    auto options = decode(row.text(1));
    if (options.value("mode") != "仅建档" && output.contains("ugoiraFormats"))
    {
        Ugoira::selectedFormats(output.value("ugoiraFormats"));
        options.insert("ugoiraFormats", output.value("ugoiraFormats"));
        options.insert("embedTimeline", output.value("embedTimeline").toBool(true));
    }
    if (!row.text().isEmpty())
    {
        const auto old = options.value("autoBookmark");
        configureBookmark(db_, options, bookmark, now);
        if (old != options.value("autoBookmark"))
        {
            Query(db_, "DELETE FROM artist_bookmark WHERE plan=? AND state<>'done'", plan).next();
        }
    }
    const bool sameWindow = TimeWindow::read(options.value("timeWindow")) == schedule.window
        && row.text(4).toUtf8() == schedule.zone;
    Appointment next, full;
    if (sameWindow && row.text(2) == schedule.trigger && row.text(3) == schedule.expression)
    {
        next.due = row.number(5);
        next.nominal = options.value("nominal").toInteger(next.due);
    }
    else
    {
        next = schedule.reserve(now);
    }
    if (monthly && sameWindow && row.number(6))
    {
        full.due = row.number(6);
        full.nominal = options.value("fullNominal").toInteger(full.due);
    }
    else if (monthly)
    {
        full = schedule.monthly(now);
    }
    storeTiming(options, schedule, next, full);
    Query(db_, R"(
        UPDATE task_plan SET next_due=?,trigger=?,expression=?,zone=?,full_due=?,
            folder=?,note=?,snapshot=? WHERE id=? AND cancelled=0)", next.due, schedule.trigger, schedule.expression,
        QString::fromUtf8(schedule.zone), full.due, folder, note, encode(options), plan).next();
    tx.commit();
}

void Tasks::queueArtistBookmarks(qint64 run)
{
    // 只在下载选择已确定后按作品入队。对照运行与计划两份设置，防止旧运行在换号后补发。
    Query(db_, R"(
        INSERT OR IGNORE INTO artist_bookmark(plan,pid,uid,run)
        SELECT p.id,d.pid,json_extract(p.snapshot,'$.autoBookmark.uid'),t.id
        FROM task_run t JOIN plan_run h ON h.run=t.id JOIN task_plan p ON p.id=h.plan
        JOIN discovery d ON d.run=t.id
        WHERE t.id=? AND t.phase='queue' AND p.artist<>'' AND p.cancelled=0
        AND json_extract(p.snapshot,'$.autoBookmark')=json_extract(t.snapshot,'$.autoBookmark')
        AND json_extract(t.snapshot,'$.autoBookmark.since')>0
        AND d.state='ready' AND json_extract(d.detail,'$.artistId')=p.artist
        AND unixepoch(json_extract(d.detail,'$.publishedAt'))>json_extract(t.snapshot,'$.autoBookmark.since')
        AND EXISTS(SELECT 1 FROM task_page f WHERE f.run=t.id AND f.pid=d.pid AND f.selected AND f.state='queued')
        )", run).next();
}

void Tasks::manage(qint64 plan, const QString &action)
{
    Transaction tx(db_);
    if (action == "取消")
    {
        Query(db_, "UPDATE task_plan SET cancelled=1 WHERE id=?", plan).next();
        Query(db_, "DELETE FROM artist_bookmark WHERE plan=? AND state<>'done'", plan).next();
        Query(db_, R"(
            UPDATE task_run SET phase='cancelled',paused=0 WHERE phase<>'done'
            AND id IN (SELECT run FROM plan_run WHERE plan=?))", plan).next();
        Query(db_, R"(
            UPDATE reevaluation SET state='stopped',active=NULL WHERE state='waiting'
            AND origin IN (SELECT run FROM plan_run WHERE plan=?))", plan).next();
    }
    else if (action == "重试收藏")
    {
        Query(db_, R"(
            UPDATE artist_bookmark SET state='waiting',attempts=0,wake=0,message=''
            WHERE plan=? AND state='failed')", plan).next();
    }
    else if (action == "暂停" || action == "继续")
    {
        Query(db_, "UPDATE task_plan SET paused=? WHERE id=?", action == "暂停", plan).next();
    }
    else if (action == "立即执行" || action == "完整核对")
    {
        launch(plan, QDateTime::currentSecsSinceEpoch(), action == "完整核对");
    }
    tx.commit();
}

void Tasks::startup()
{
    const auto now = QDateTime::currentSecsSinceEpoch();
    Transaction tx(db_);
    // 频繁重启时保留尚未执行的启动预约，避免重复顺延。
    Query plans(db_, "SELECT id,snapshot FROM task_plan WHERE trigger='启动' AND cancelled=0 AND next_due=0");
    while (plans.next())
    {
        const auto window = TimeWindow::read(decode(plans.text(1)).value("timeWindow"));
        Query(db_, "UPDATE task_plan SET next_due=? WHERE id=?",
            window.pick(now, now, now + window.late), plans.number()).next();
    }
    tx.commit();
}

bool Tasks::tick(qint64 now)
{
    if (setting("pauseAll") == "1")
    {
        return false;
    }
    QList<qint64> due;
    Query rows(db_, R"(
        SELECT id FROM task_plan p WHERE cancelled=0 AND paused=0
        AND (next_due BETWEEN 1 AND ? OR full_due BETWEEN 1 AND ?)
        AND NOT EXISTS(SELECT 1 FROM plan_run h JOIN task_run t ON t.id=h.run
            WHERE h.plan=p.id AND t.phase NOT IN ('done','cancelled'))
        ORDER BY id LIMIT 32)", now, now);
    while (rows.next())
    {
        due << rows.number();
    }
    for (auto id : std::as_const(due))
    {
        // 领取时点和运行快照在同一事务内落盘。正在执行时保留原到期值即可合并多次触发。
        Transaction tx(db_);
        launch(id, now, false);
        tx.commit();
    }
    return reviewDue(now) || !due.isEmpty();
}

void Tasks::launch(qint64 plan, qint64 now, bool full)
{
    Query row(db_, R"(
        SELECT uid,entry,root_id,snapshot,trigger,expression,zone,next_due,full_due
        FROM task_plan WHERE id=? AND cancelled=0 AND paused=0)", plan);
    if (!row.next() || setting("pauseAll") == "1" || busy(db_, plan))
    {
        throw std::invalid_argument("计划已暂停、已取消或仍有运行未结束。");
    }
    Schedule schedule;
    schedule.trigger = row.text(4);
    schedule.expression = row.text(5);
    schedule.zone = row.text(6).toUtf8();
    auto options = decode(row.text(3));
    schedule.window = TimeWindow::read(options.value("timeWindow"));
    Appointment next, monthly;
    next.due = row.number(7);
    next.nominal = options.value("nominal").toInteger(next.due);
    monthly.due = row.number(8);
    monthly.nominal = options.value("fullNominal").toInteger(monthly.due);
    if (next.due && next.due <= now)
    {
        next = schedule.reserve(now, next.nominal);
    }
    if (monthly.due && monthly.due <= now)
    {
        full = true;
        monthly = schedule.monthly(now, monthly.nominal);
    }
    storeTiming(options, schedule, next, monthly);
    Query(db_, "UPDATE task_plan SET next_due=?,full_due=?,snapshot=? WHERE id=?",
        next.due, monthly.due, encode(options), plan).next();
    options.remove("timeWindow");
    options.remove("nominal");
    options.remove("fullNominal");
    if (options.contains("history") && !Query(db_, "SELECT 1 FROM plan_run WHERE plan=?", plan).next())
    {
        options.insert("priority", 0);
        options.insert("initial", true);
    }
    if (options.contains("owner"))
    {
        // 空收藏也可建立基线。分页异常、取消或断电均不能把下一次启动变成补历史。
        const bool baseline = !Query(db_, R"(
            SELECT 1 FROM plan_run h JOIN task_run t ON h.run=t.id
            WHERE h.plan=? AND t.complete=1 AND t.phase='done' AND json_extract(t.snapshot,'$.baseline')=1)",
            plan).next();
        options.insert("baseline", baseline);
    }
    const auto run = insert(row.text(1), row.text(), row.number(2), options);
    Query(db_, "INSERT INTO plan_run VALUES(?,?,?)", run, plan, QString(full ? "完整核对" : "增量")).next();
}

bool Tasks::outsideHistory(const Request &request, const QDateTime &published)
{
    const auto &run = request.run;
    const auto &options = run.options;
    const auto scope = options.value("history").toString();
    if (scope == "全部历史" || scope == "仅建档")
    {
        return false;
    }
    if (scope == "最新 N 件")
    {
        Query known(db_, R"(
            SELECT d.state FROM plan_item i JOIN discovery d ON d.run=i.last_run AND d.pid=i.pid
            WHERE i.plan=? AND i.pid=?)", run.plan, request.pid);
        if (known.next())
        {
            return known.text() == "excluded";
        }
        if (options.value("initial").toBool())
        {
            return Query(db_, "SELECT 1 FROM discovery WHERE run=? AND pid=? AND position>?",
                run.id, request.pid, options.value("latest").toInt()).next();
        }
    }
    if (!published.isValid())
    {
        throw std::runtime_error("缺少有效投稿时间，无法确认订阅范围。");
    }
    if (published.toSecsSinceEpoch() >= options.value("since").toInteger())
    {
        return false;
    }
    const auto day = published.toLocalTime().date().toString(Qt::ISODate);
    return scope != "日期范围" || day < options.value("begin").toString() || day > options.value("end").toString();
}

void Tasks::reconcile(const Run &run)
{
    if (!run.plan || run.kind == "热度重评")
    {
        return;
    }
    if (run.options.contains("owner"))
    {
        if (!run.options.value("baseline").toBool() || run.complete == 1)
        {
            Query(db_, R"(
                INSERT OR IGNORE INTO plan_item(plan,pid,last_run)
                SELECT ?,pid,run FROM discovery WHERE run=? AND state IN ('ready','started','excluded'))",
                run.plan, run.id).next();
        }
        return;
    }
    // 仅登记确实看见的关系。失败、分页不全、截断和可见性不明都不能据此取消收藏或订阅。
    const bool following = run.entry == "关注";
    if (following)
    {
        Query(db_, R"(
            INSERT INTO plan_item(plan,pid,last_run) SELECT ?,uid,run FROM task_artist WHERE run=?
            ON CONFLICT(plan,pid) DO UPDATE SET last_run=excluded.last_run,missing=0
            WHERE last_run<=excluded.last_run)", run.plan, run.id).next();
    }
    else
    {
        Query(db_, R"(
            INSERT INTO plan_item(plan,pid,last_run)
            SELECT ?,pid,run FROM discovery WHERE run=? AND state IN ('ready','started','excluded')
            ON CONFLICT(plan,pid) DO UPDATE SET last_run=excluded.last_run,missing=0
            WHERE last_run<=excluded.last_run)", run.plan, run.id).next();
    }
    if (run.complete != 1 || Query(db_, "SELECT 1 FROM discovery WHERE run=? AND state='failed'", run.id).next())
    {
        Query(db_, "UPDATE task_run SET message='未核对完，保留原记录 · '||message WHERE id=?", run.id).next();
        return;
    }
    if (run.options.value("limit").toInt() || (run.entry != "画师" && run.entry != "收藏" && !following))
    {
        return;
    }
    Query(db_, R"(
        UPDATE plan_item AS i SET missing=1 WHERE plan=? AND missing=0 AND last_run<?
        AND NOT EXISTS(SELECT 1 FROM discovery d WHERE d.run=? AND d.pid=i.pid)
        AND NOT EXISTS(SELECT 1 FROM discovery d WHERE d.run=i.last_run AND d.pid=i.pid AND d.state='excluded'))",
        run.plan, run.id, run.id).next();
    const auto missing = sqlite3_changes(db_.handle());
    if (missing)
    {
        Query(db_, "UPDATE task_run SET message=? WHERE id=?",
            QString("清单未见 %1 项，待核查。已保留原记录和文件。").arg(missing), run.id).next();
    }
}
