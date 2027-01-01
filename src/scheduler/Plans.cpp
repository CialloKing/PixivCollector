#include "Tasks.h"
#include "filter/Rules.h"
#include "library/Recognition.h"

namespace
{
qint64 nextMonth(qint64 now, const Schedule &schedule)
{
    return QDateTime::fromSecsSinceEpoch(now, QTimeZone(schedule.zone)).addMonths(1).toSecsSinceEpoch();
}

bool busy(Database &db, qint64 plan)
{
    return Query(db, R"(
        SELECT 1 FROM plan_run h JOIN task_run t ON t.id=h.run
        WHERE h.plan=? AND t.phase NOT IN ('done','cancelled'))", plan).next();
}
}

qint64 Tasks::automate(Plan plan, qint64 now)
{
    auto &run = plan.source;
    const auto &schedule = plan.schedule;
    if (run.plan || (!run.id && !validPid(plan.artist)))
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
    Transaction tx(db_);
    Query(db_, R"(
        INSERT INTO task_plan(uid,entry,root_id,snapshot,created,trigger,expression,zone,next_due,full_due,artist,folder,note)
        VALUES(?,?,nullif(?,0),?,?,?,?,?,?,?,?,?,?))",
        run.uid, run.entry, run.root, encode(run.options), now, schedule.trigger, schedule.expression,
        QString::fromUtf8(schedule.zone), schedule.next(now), plan.monthly ? nextMonth(now, schedule) : 0,
        plan.artist, plan.folder, plan.note).next();
    const auto id = sqlite3_last_insert_rowid(db_.handle());
    if (run.id)
    {
        Query(db_, "INSERT INTO plan_run VALUES(?,?,'原任务')", run.id, id).next();
    }
    else
    {
        launch(id, now, true);
    }
    tx.commit();
    return id;
}

void Tasks::revise(qint64 plan, const Schedule &schedule, bool monthly, const QString &folder, const QString &note)
{
    const auto now = QDateTime::currentSecsSinceEpoch();
    Query(db_, R"(
        UPDATE task_plan SET next_due=CASE WHEN trigger=? AND expression=? AND zone=? THEN next_due ELSE ? END,
            trigger=?,expression=?,zone=?,full_due=CASE WHEN ? THEN coalesce(nullif(full_due,0),?) ELSE 0 END,
            folder=?,note=? WHERE id=? AND cancelled=0)", schedule.trigger, schedule.expression,
        QString::fromUtf8(schedule.zone), schedule.next(now), schedule.trigger, schedule.expression,
        QString::fromUtf8(schedule.zone), monthly, nextMonth(now, schedule), folder, note, plan).next();
}

void Tasks::manage(qint64 plan, const QString &action)
{
    Transaction tx(db_);
    if (action == "取消")
    {
        Query(db_, "UPDATE task_plan SET cancelled=1 WHERE id=?", plan).next();
        Query(db_, R"(
            UPDATE task_run SET phase='cancelled',paused=0 WHERE phase<>'done'
            AND id IN (SELECT run FROM plan_run WHERE plan=?))", plan).next();
        Query(db_, R"(
            UPDATE reevaluation SET state='stopped',active=NULL WHERE state='waiting'
            AND origin IN (SELECT run FROM plan_run WHERE plan=?))", plan).next();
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
    Query(db_, "UPDATE task_plan SET next_due=? WHERE trigger='启动' AND cancelled=0",
        QDateTime::currentSecsSinceEpoch()).next();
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
    return !due.isEmpty();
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
    auto due = row.number(7);
    auto monthly = row.number(8);
    if (due && due <= now)
    {
        due = schedule.next(now, due);
    }
    if (monthly && monthly <= now)
    {
        full = true;
        monthly = nextMonth(now, schedule);
    }
    const auto run = insert(row.text(1), row.text(), row.number(2), decode(row.text(3)));
    Query(db_, "INSERT INTO plan_run VALUES(?,?,?)", run, plan, QString(full ? "完整核对" : "增量")).next();
    Query(db_, "UPDATE task_plan SET next_due=?,full_due=? WHERE id=?", due, monthly, plan).next();
}
