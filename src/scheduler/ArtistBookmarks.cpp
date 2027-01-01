#include "Tasks.h"
#include "providers/Pixiv.h"
#include <QJsonArray>
#include <QJsonDocument>

bool Tasks::canBookmark(const Request &request)
{
    const auto &run = request.run;
    // 核对与写入分两次取得请求名额。等待期间若同步或其他任务已看到收藏，放弃旧判断。
    if (request.addBookmark && Query(db_, R"(
        SELECT 1 FROM work w JOIN account_work a ON a.work_id=w.id JOIN work_origin o USING(uid,work_id)
        WHERE w.site='pixiv' AND w.external_id=? AND a.uid=? AND a.bookmarked=1 AND o.last_seen>=?)",
        request.pid, run.uid, request.sent).next())
    {
        return false;
    }
    // WebView2 恢复登录期间也可能换号、取消订阅或暂停。真正提交前再检查一次。
    return run.id == -3 && request.session.uid == run.uid && library_.accounts().active(request.session)
        && setting("pauseAll") != "1" && !limited() && Query(db_, R"(
            SELECT 1 FROM artist_bookmark b JOIN task_plan p ON p.id=b.plan JOIN task_run t ON t.id=b.run
            WHERE b.plan=? AND b.pid=? AND b.uid=? AND b.run=? AND b.state='waiting'
            AND p.paused=0 AND p.cancelled=0 AND t.paused=0 AND t.phase IN ('queue','done')
            AND p.artist=? AND json_extract(p.snapshot,'$.autoBookmark.uid')=b.uid
            AND json_extract(p.snapshot,'$.autoBookmark.private')=?
            AND json_extract(p.snapshot,'$.autoBookmark.since')=?
            AND EXISTS(SELECT 1 FROM task_page f WHERE f.run=b.run AND f.pid=b.pid AND f.selected))",
            run.plan, request.pid, run.uid, run.options.value("run").toInteger(), run.options.value("artist").toString(),
            run.options.value("private").toBool(true), run.options.value("since").toInteger()).next();
}

Request Tasks::nextArtistBookmark()
{
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (setting("pauseAll") == "1" || limited())
    {
        checkedBookmark_ = Request();
        return Request();
    }
    // 只有本次会话刚确认未收藏，才可发一次写请求。重启、超时和切换会话均从只读核对重新开始。
    if (checkedBookmark_.addBookmark)
    {
        if (now <= checkedBookmark_.sent + 60000 + refreshInterval(downloadSpeed()) && canBookmark(checkedBookmark_))
        {
            if (!reserveRequest())
            {
                return Request();
            }
            auto request = checkedBookmark_;
            checkedBookmark_ = Request();
            return request;
        }
        checkedBookmark_ = Request();
    }
    if (now < setting("artistBookmark.last").toLongLong() + workInterval(downloadSpeed())
        || !Query(db_, "SELECT 1 FROM artist_bookmark WHERE state='waiting' AND wake<=?", now).next())
    {
        return Request();
    }
    // 离线账号可能积压大量作品。一次筛出可用账号，避免每次调度都逐件读取离线队列。
    QJsonArray active;
    for (const auto &account : library_.accounts().list())
    {
        if (library_.accounts().active(library_.accounts().session(account.uid))
            && setting("artistBookmark.wait/" + account.uid).toLongLong() <= now)
        {
            active.append(account.uid);
        }
    }
    if (active.isEmpty())
    {
        return Request();
    }
    Query rows(db_, R"(
        SELECT b.plan,b.pid,b.uid,b.run,p.artist,json_extract(p.snapshot,'$.autoBookmark'),b.attempts
        FROM artist_bookmark b JOIN task_plan p ON p.id=b.plan JOIN task_run t ON t.id=b.run
        WHERE b.state='waiting' AND b.wake<=? AND p.paused=0 AND p.cancelled=0
        AND b.uid IN (SELECT value FROM json_each(?))
        AND t.paused=0 AND t.phase IN ('queue','done') ORDER BY b.wake,b.run)",
        now, QString::fromUtf8(QJsonDocument(active).toJson(QJsonDocument::Compact)));
    while (rows.next())
    {
        Request request;
        auto &run = request.run;
        run.id = -3;
        run.plan = rows.number();
        request.pid = rows.text(1);
        run.uid = rows.text(2);
        request.session = library_.accounts().session(run.uid);
        run.entry = "自动收藏";
        run.options = decode(rows.text(5));
        run.options.insert("query", request.pid);
        run.options.insert("run", rows.number(3));
        run.options.insert("artist", rows.text(4));
        run.attempts = int(rows.number(6));
        if (!canBookmark(request))
        {
            continue;
        }
        request.url = Pixiv::request("作品", run.uid, run.options, 0);
        if (!reserveRequest(request.pid))
        {
            break;
        }
        request.sent = now;
        save("artistBookmark.last", QString::number(now));
        return request;
    }
    return Request();
}

void Tasks::receiveArtistBookmark(const Request &request, const QJsonObject &data, int status)
{
    const auto &run = request.run;
    auto &accounts = library_.accounts();
    if (run.uid != request.session.uid || !accounts.active(request.session) || status == 429)
    {
        return;
    }
    const auto viewer = data.value("userData");
    if (status == 401 || viewer.isNull() || (viewer.isObject() && viewer.toObject().contains("id")
        && viewer.toObject().value("id").toVariant().toString() != run.uid))
    {
        accounts.expire(request.session);
        return;
    }
    if ((!request.addBookmark || !status) && !canBookmark(request))
    {
        return;
    }
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto artist = run.options.value("artist").toString();
    QString message;
    QString visibility;
    const bool transient = !status || status == 408 || status >= 500;
    if (status != 200)
    {
        message = status == 403 ? "站点拒绝访问"
            : status == 412 ? "网页验证信息不可用，请重新登录" : QString("收藏请求失败（%1）").arg(status);
        if (status == 403)
        {
            save("artistBookmark.wait/" + run.uid, QString::number(now + 6 * 3600000));
        }
    }
    else if (data.value("error") != false)
    {
        message = "站点未确认收藏状态";
    }
    else if (request.addBookmark)
    {
        visibility = run.options.value("private").toBool(true) ? "hide" : "show";
    }
    else
    {
        const auto work = data.value("body").toObject();
        const auto saved = work.value("bookmarkData");
        const auto published = QDateTime::fromString(work.value("createDate").toString(), Qt::ISODate);
        // 只有明确的 null 代表尚未收藏。缺少字段、身份不符、旧作均不可触发新增或覆盖标签。
        if (work.value("id").toVariant().toString() != request.pid || work.value("userId").toVariant().toString() != artist
            || !published.isValid() || published.toSecsSinceEpoch() <= run.options.value("since").toInteger()
            || (!saved.isObject() && !saved.isNull()))
        {
            message = "无法确认新作或收藏状态";
        }
        else if (saved.isNull())
        {
            checkedBookmark_ = request;
            checkedBookmark_.addBookmark = true;
            checkedBookmark_.url = QUrl("https://www.pixiv.net/ajax/illusts/bookmarks/add");
            return;
        }
        else if (saved.toObject().value("private").isBool())
        {
            visibility = saved.toObject().value("private").toBool() ? "hide" : "show";
        }
    }
    Transaction tx(db_);
    if (message.isEmpty())
    {
        // 已发出的写入即使遇到计划暂停也要登记实际结果，不能给下载账号添加收藏关系。
        const auto work = assignWork(db_, request.pid, -1);
        Observation source;
        source.entry = "自动收藏";
        source.artist = artist;
        source.bookmarked = true;
        accounts.observe(request.session, work, source);
        if (!visibility.isEmpty())
        {
            Query(db_, R"(
                INSERT INTO bookmark_item(uid,work_id,visibility,cycle) VALUES(?,?,?,'')
                ON CONFLICT(uid,work_id) DO UPDATE SET visibility=excluded.visibility)",
                run.uid, work, visibility).next();
        }
        Query(db_, R"(
            UPDATE artist_bookmark SET state='done',message=? WHERE plan=? AND pid=? AND uid=? AND run=?)",
            QString(request.addBookmark ? "已收藏" : "原已收藏"), run.plan, request.pid, run.uid,
            run.options.value("run").toInteger()).next();
    }
    else
    {
        const bool retry = transient && run.attempts < 3;
        Query(db_, R"(
            UPDATE artist_bookmark SET state=?,message=?,attempts=attempts+1,wake=?
            WHERE plan=? AND pid=? AND uid=? AND run=? AND state='waiting')",
            QString(retry ? "waiting" : "failed"), message, now + (60000LL << qBound(0, run.attempts, 3)),
            run.plan, request.pid, run.uid, run.options.value("run").toInteger()).next();
    }
    tx.commit();
}
