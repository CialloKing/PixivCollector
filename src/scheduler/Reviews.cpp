#include "Tasks.h"

#include <QJsonArray>

namespace
{
qint64 reviewTime(const TimeWindow &window, qint64 nominal, qint64 now)
{
    // 重评按投稿后整天编号。窗口不过相邻日的基准，避免跨过另一个重评日。
    const auto first = window.whole ? nominal : qMax(now + 1, nominal - 86399);
    return window.pick(nominal, first, nominal + 86399);
}
}

void Tasks::setReviewWindow(const TimeWindow &window)
{
    if (TimeWindow::read(decode(setting("review.window"))) == window)
    {
        return;
    }
    Transaction tx(db_);
    const auto now = QDateTime::currentSecsSinceEpoch();
    // 先取完再更新排序索引，避免同一行反复被取到。已到期和正在执行的重评不改期。
    Query rows(db_, R"(
        SELECT rowid,coalesce(nullif(nominal,0),due) FROM reevaluation
        WHERE state='waiting' AND due>? AND (nominal=0 OR nominal>?)
        AND (active IS NULL OR EXISTS(SELECT 1 FROM task_run WHERE id=active AND phase='done')))", now, now);
    QList<QPair<qint64, qint64>> pending;
    while (rows.next())
    {
        pending << qMakePair(rows.number(), rows.number(1));
    }
    for (const auto &[id, nominal] : std::as_const(pending))
    {
        Query(db_, "UPDATE reevaluation SET nominal=?,due=? WHERE rowid=?",
            nominal, reviewTime(window, nominal, now), id).next();
    }
    save("review.window", encode(window.json()));
    tx.commit();
}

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
            SELECT r.origin,r.state,r.due FROM reevaluation r JOIN plan_run h ON h.run=r.origin
            WHERE h.plan=? AND r.pid=? ORDER BY r.origin DESC LIMIT 1)", run.plan, pid);
        if (existing.next())
        {
            if (existing.text(1) != "waiting")
            {
                return;
            }
            origin = existing.number();
            if (!passed && !reason.isEmpty() && !run.options.contains("reviewOrigin")
                && existing.number(2) > QDateTime::currentSecsSinceEpoch())
            {
                // 普通订阅核对又遇到同一件作品时保留已排好的重评。
                Query(db_, "UPDATE reevaluation SET reason=? WHERE origin=? AND pid=?", reason, origin, pid).next();
                return;
            }
        }
    }
    qint64 nominal = 0;
    const auto now = qMax(QDateTime::currentSecsSinceEpoch(), run.options.value("reviewAt").toInteger());
    if (!passed && !reason.isEmpty() && published.isValid())
    {
        // 登录、离线或暂停可能跨过多个时点，以本次实际判断为准。
        const auto days = reviewDays(run.options.value("reviewDays").toString(defaultReview));
        for (int day : days)
        {
            const auto at = published.toSecsSinceEpoch() + qint64(day) * 86400;
            if (at > now)
            {
                nominal = at;
                break;
            }
        }
    }
    if (nominal)
    {
        const auto window = TimeWindow::read(decode(setting("review.window")));
        Query(db_, R"(
            INSERT INTO reevaluation(origin,pid,nominal,due,reason) VALUES(?,?,?,?,?)
            ON CONFLICT(origin,pid) DO UPDATE SET nominal=excluded.nominal,due=excluded.due,reason=excluded.reason
            WHERE state='waiting')", origin, pid, nominal, reviewTime(window, nominal, now), reason).next();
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
            SELECT t.entry,t.uid,t.root_id,t.snapshot,h.plan,r.nominal FROM task_run t
            JOIN reevaluation r ON r.origin=t.id AND r.pid=? LEFT JOIN plan_run h ON h.run=t.id
            WHERE t.id=? AND NOT EXISTS(SELECT 1 FROM plan_run h2 JOIN task_run t2 ON t2.id=h2.run
                WHERE h2.plan=h.plan AND t2.phase NOT IN ('done','cancelled')))", pid, origin);
        if (!row.next())
        {
            continue;
        }
        auto options = decode(row.text(3));
        QJsonObject input;
        input.insert(pid, options.value("input").toObject().value(pid).toArray());
        options.insert("input", input);
        options.insert("reviewOrigin", origin);
        // 提前重评也算完成这个重评日，否则未达标时会再次排到同一天。
        options.insert("reviewAt", qMax(now, row.number(5)));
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
