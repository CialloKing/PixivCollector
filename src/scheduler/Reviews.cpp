#include "Tasks.h"

#include <QJsonArray>

QList<int> reviewDays(const QString &text)
{
    QList<int> result;
    if (!text.trimmed().isEmpty())
    {
        for (const auto &token : QString(text).replace("，", ",").split(','))
        {
            const auto day = token.toInt();
            if (day < 1 || day > 3650)
            {
                throw std::invalid_argument("重评日请填 1 至 3650 的整数，以逗号隔开，留空关闭。");
            }
            if (!result.contains(day))
            {
                result << day;
            }
        }
        std::sort(result.begin(), result.end());
    }
    return result;
}

void Tasks::recordReview(const Request &request, const QDateTime &published, const QString &reason, bool passed)
{
    const auto &run = request.run;
    const auto &pid = request.pid;
    auto origin = run.options.value("reviewOrigin").toInteger(run.id);
    if (run.plan)
    {
        Query existing(db_, R"(
            SELECT r.origin,r.state FROM reevaluation r JOIN plan_run h ON h.run=r.origin
            WHERE h.plan=? AND r.pid=? ORDER BY r.origin DESC LIMIT 1)", run.plan, pid);
        if (existing.next())
        {
            if (existing.text(1) != "waiting")
            {
                return;
            }
            origin = existing.number();
        }
    }
    qint64 due = 0;
    if (!passed && !reason.isEmpty() && published.isValid())
    {
        // 登录、离线或暂停可能跨过多个时点，以本次实际判断为准。
        const auto now = qMax(QDateTime::currentSecsSinceEpoch(), run.options.value("reviewAt").toInteger());
        const auto days = reviewDays(run.options.value("reviewDays").toString(defaultReview));
        for (int day : days)
        {
            const auto at = published.toSecsSinceEpoch() + qint64(day) * 86400;
            if (at > now)
            {
                due = at;
                break;
            }
        }
    }
    if (due)
    {
        Query(db_, R"(
            INSERT INTO reevaluation(origin,pid,due,reason) VALUES(?,?,?,?)
            ON CONFLICT(origin,pid) DO UPDATE SET due=excluded.due,reason=excluded.reason
            WHERE state='waiting')", origin, pid, due, reason).next();
    }
    else
    {
        Query(db_, R"(
            UPDATE reevaluation SET state=?,active=NULL WHERE origin=? AND pid=? AND state='waiting')",
            QString(passed ? "matched" : "stopped"), origin, pid).next();
    }
}

bool Tasks::reviewDue(qint64 now)
{
    Query due(db_, R"(
        SELECT r.origin,r.pid FROM reevaluation r JOIN task_run t ON t.id=r.origin
        LEFT JOIN plan_run h ON h.run=r.origin LEFT JOIN task_plan p ON p.id=h.plan
        WHERE r.state='waiting' AND r.due<=? AND t.phase='done'
        AND (r.active IS NULL OR EXISTS(SELECT 1 FROM task_run a WHERE a.id=r.active AND a.phase='done'))
        AND coalesce(p.paused,0)=0 AND coalesce(p.cancelled,0)=0
        AND NOT EXISTS(SELECT 1 FROM plan_run b JOIN task_run u ON u.id=b.run
            WHERE b.plan=h.plan AND u.phase NOT IN ('done','cancelled'))
        ORDER BY r.due LIMIT 32)", now);
    QList<QPair<qint64, QString>> pending;
    while (due.next())
    {
        pending << qMakePair(due.number(), due.text(1));
    }
    bool added = false;
    for (const auto &[origin, pid] : std::as_const(pending))
    {
        Transaction tx(db_);
        Query row(db_, R"(
            SELECT t.entry,t.uid,t.root_id,t.snapshot,h.plan FROM task_run t LEFT JOIN plan_run h ON h.run=t.id
            WHERE t.id=? AND NOT EXISTS(SELECT 1 FROM plan_run h2 JOIN task_run t2 ON t2.id=h2.run
                WHERE h2.plan=h.plan AND t2.phase NOT IN ('done','cancelled')))", origin);
        if (!row.next())
        {
            continue;
        }
        auto options = decode(row.text(3));
        QJsonObject input;
        input.insert(pid, options.value("input").toObject().value(pid).toArray());
        options.insert("input", input);
        options.insert("reviewOrigin", origin);
        options.insert("reviewAt", now);
        options.insert("mode", "直接下载");
        options.insert("priority", 1);
        options.remove("file");
        // 只重取目标作品，保留原入口与规则。运行和领取记录一起提交，重启沿用原运行。
        const auto run = insert(row.text(), row.text(1), row.number(2), options);
        Query(db_, "UPDATE reevaluation SET active=? WHERE origin=? AND pid=?", run, origin, pid).next();
        if (row.number(4))
        {
            Query(db_, "INSERT INTO plan_run VALUES(?,?,'热度重评')", run, row.number(4)).next();
        }
        tx.commit();
        added = true;
    }
    return added;
}

void Tasks::exclude(qint64 origin, const QString &pid)
{
    Transaction tx(db_);
    Query(db_, R"(
        UPDATE task_run SET phase='cancelled',paused=0 WHERE phase<>'done' AND id=(
            SELECT active FROM reevaluation WHERE origin=? AND pid=? AND state='waiting'))", origin, pid).next();
    Query(db_, "UPDATE reevaluation SET state='ignored',active=NULL WHERE origin=? AND pid=? AND state='waiting'",
        origin, pid).next();
    tx.commit();
}
