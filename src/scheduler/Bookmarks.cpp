#include "Tasks.h"
#include "providers/Pixiv.h"
#include "providers/PixivApp.h"

namespace
{
constexpr qint64 minute = 60000;
constexpr qint64 checkInterval = 30 * minute;
constexpr qint64 auditInterval = 7 * 24 * 60 * minute;

QString syncKey(const QString &uid)
{
    return "bookmarks/" + uid;
}

void reserveSync(QJsonObject &state, bool full, qint64 now, bool reset = false)
{
    const auto window = TimeWindow::read(state.value(full ? "auditWindow" : "checkWindow"));
    const auto step = full ? auditInterval : checkInterval;
    const auto due = full ? "auditDue" : "next";
    const auto anchor = full ? "auditNominal" : "checkNominal";
    if (window == TimeWindow())
    {
        state.remove(anchor);
        state.insert(due, now + step);
        return;
    }
    // 手工核对可能早于原预约，不能把尚未到期的基准再往后推一个周期。
    const bool consumed = state.contains(due) && state.value(due).toInteger() <= now;
    const auto previous = !reset && consumed ? state.value(anchor).toInteger() : 0;
    const auto slot = window.interval(now / 1000, step / 1000, previous);
    state.insert(anchor, slot.nominal);
    state.insert(due, slot.due * 1000);
}

bool auditDue(const QJsonObject &state, qint64 now)
{
    return now >= state.value("auditDue").toInteger(state.value("verified").toInteger() + auditInterval);
}

bool recordBookmark(Library &library, const Request &request, const QJsonObject &item, const QString &cycle)
{
    auto &db = library.database();
    const auto &uid = request.session.uid;
    auto summary = Pixiv::bookmarkSummary(item);
    const auto pid = summary.value("id").toString();
    const auto work = assignWork(db, pid, -1);
    Query previous(db, R"(
        SELECT data,EXISTS(SELECT 1 FROM work_origin WHERE work_id=? AND kind<>'收藏同步')
            OR EXISTS(SELECT 1 FROM file_ref WHERE work_id=? AND active=1)
        FROM source_info WHERE work_id=?)", work, work, work);
    if (previous.next())
    {
        // 列表省略简介、统计和原图地址，不能让它覆盖详情、已导入的 JSON 或 TXT。
        const auto old = decode(previous.text());
        for (auto it = old.begin(); it != old.end(); ++it)
        {
            if (!summary.contains(it.key()) || (previous.number(1) && !it.value().isNull()
                && !(it.value().isString() && it.value().toString().isEmpty())))
            {
                summary.insert(it.key(), it.value());
            }
        }
    }
    Observation source;
    source.entry = "收藏同步";
    source.artist = summary.value("artistId").toString();
    // 同时收到更新的作品详情时，迟到的清单不应重新勾选刚取消的收藏。
    if (Query(db, R"(
        SELECT 1 FROM account_work JOIN work_origin USING(uid,work_id)
        WHERE uid=? AND work_id=? AND bookmarked=0 AND last_seen>?)",
        uid, work, request.run.options.value("sent").toInteger()).next())
    {
        throw std::invalid_argument("收藏状态已变化，稍后重新核对");
    }
    source.bookmarked = true;
    library.accounts().observe(request.session, work, source);
    saveSource(db, work, pid, summary);
    Query(db, R"(
        INSERT INTO bookmark_item(uid,work_id,visibility,cycle) VALUES(?,?,?,?)
        ON CONFLICT(uid,work_id) DO UPDATE SET visibility=excluded.visibility,cycle=excluded.cycle
        WHERE bookmark_item.cycle<>excluded.cycle)", uid, work, request.run.options.value("visibility").toString(), cycle).next();
    return sqlite3_changes(db.handle()) != 0;
}
}

QJsonObject Tasks::bookmarkStatus(const QString &uid)
{
    return decode(setting(syncKey(uid)));
}

void Tasks::setBookmarkSync(const QString &uid, bool enabled, bool full)
{
    if (!Query(db_, "SELECT 1 FROM account WHERE uid=?", uid).next())
    {
        throw std::invalid_argument("请选择已登记的账号。");
    }
    auto state = bookmarkStatus(uid);
    state.insert("paused", !enabled);
    state.remove("ticket");
    if (full)
    {
        state.remove("pass");
        state.insert("audit", true);
        state.remove("next");
    }
    state.insert("message", enabled ? "等待同步" : "已暂停");
    save(syncKey(uid), encode(state));
}

void Tasks::setBookmarkWindows(const QString &uid, const TimeWindow &check, const TimeWindow &audit)
{
    if (!Query(db_, "SELECT 1 FROM account WHERE uid=?", uid).next())
    {
        throw std::invalid_argument("请选择已登记的账号。");
    }
    auto state = bookmarkStatus(uid);
    const auto change = [&](const TimeWindow &window, bool full)
    {
        const auto key = full ? "auditWindow" : "checkWindow";
        if (TimeWindow::read(state.value(key)) == window)
        {
            return;
        }
        state.insert(key, window.json());
        const auto last = state.value(full ? "verified" : "checked").toInteger();
        // 不动在途分页、异常复核和手动请求，只调整正常的周期预约。
        if (last && (full || !state.value("audit").toBool()))
        {
            reserveSync(state, full, last, true);
        }
    };
    change(check, false);
    change(audit, true);
    save(syncKey(uid), encode(state));
}

Request Tasks::nextBookmarks()
{
    const auto now = QDateTime::currentMSecsSinceEpoch();
    // 所有账号合用一个分页时钟，切换账号、唤醒和重启都不补发请求。
    if (setting("pauseAll") == "1" || limited() || now < setting("bookmarks.last").toLongLong() + 30000)
    {
        return Request();
    }
    Request request;
    QJsonObject state;
    for (const auto &account : library_.accounts().list())
    {
        const auto session = library_.accounts().session(account.uid);
        if (!library_.accounts().active(session))
        {
            continue;
        }
        const auto candidate = bookmarkStatus(account.uid);
        const bool waiting = candidate.value("pass").toObject().isEmpty()
            && candidate.value("next").toInteger() > now
            && (candidate.value("audit").toBool() || !auditDue(candidate, now));
        if (candidate.value("paused").toBool() || waiting
            || candidate.value("retry").toInteger() > now
            || (!request.run.uid.isEmpty() && state.value("last").toInteger() <= candidate.value("last").toInteger()))
        {
            continue;
        }
        request.session = session;
        request.run.uid = account.uid;
        state = candidate;
    }
    if (request.run.uid.isEmpty() || !reserveRequest())
    {
        return Request();
    }

    auto pass = state.value("pass").toObject();
    const bool oauth = library_.accounts().oauth(request.session);
    if (pass.value("oauth").toBool() != oauth)
    {
        pass = QJsonObject();
    }
    if (pass.isEmpty())
    {
        pass.insert("oauth", oauth);
        pass.insert("cycle", QUuid::createUuid().toString(QUuid::Id128));
        pass.insert("start", now);
        pass.insert("full", state.value("audit").toBool() || auditDue(state, now) || state.value("oauth").toBool() != oauth);
        pass.insert("visibility", "show");
    }
    request.run.id = -2;
    request.run.entry = "收藏同步";
    request.run.cursor = pass.value("cursor").toInt();
    request.run.options.insert("visibility", pass.value("visibility"));
    request.run.options.insert("appCursor", pass.value("appCursor"));
    request.run.options.insert("sent", now);
    request.run.options.insert("ticket", QUuid::createUuid().toString(QUuid::Id128));
    request.url = Pixiv::request("收藏", request.run.uid, request.run.options, request.run.cursor);
    state.insert("pass", pass);
    state.insert("last", now);
    state.insert("ticket", request.run.options.value("ticket"));
    state.insert("message", "读取收藏清单");
    save("bookmarks.last", QString::number(now));
    save(syncKey(request.run.uid), encode(state));
    return request;
}

void Tasks::receiveBookmarks(const Request &request, const QJsonObject &data, int status)
{
    const auto &uid = request.run.uid;
    auto state = bookmarkStatus(uid);
    if (!library_.accounts().active(request.session) || uid != request.session.uid
        || state.value("paused").toBool() || setting("pauseAll") == "1"
        || !state.contains("ticket") || state.value("ticket") != request.run.options.value("ticket"))
    {
        return;
    }
    state.remove("ticket");
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (status == 429)
    {
        state.insert("message", "等待限流结束后续查");
    }
    else if (status == 401)
    {
        library_.accounts().expire(request.session);
        state.insert("message", "等待重新登录");
    }
    else if (status != 200)
    {
        state.insert("retry", now + (status == 403 ? 6 * 60 : 5) * minute);
        state.insert("message", QString("请求失败（%1），保留进度").arg(status));
    }
    else
    {
        try
        {
            // 一页的资料、账号关系与下一页位置必须一起落盘。
            Transaction tx(db_);
            bookmarkPage(request, data, state);
            state.remove("retry");
            save(syncKey(uid), encode(state));
            tx.commit();
            return;
        }
        catch (const std::exception &e)
        {
            state = bookmarkStatus(uid);
            state.remove("ticket");
            state.remove("pass");
            state.insert("retry", now + checkInterval);
            state.insert("audit", true);
            state.insert("message", QString::fromUtf8(e.what()));
        }
    }
    save(syncKey(uid), encode(state));
}

void Tasks::bookmarkPage(const Request &request, const QJsonObject &data, QJsonObject &state)
{
    const auto &run = request.run;
    const bool oauth = library_.accounts().oauth(request.session);
    const auto batch = oauth ? PixivApp::list(request, data) : Pixiv::list("收藏", run.options, data, run.cursor);
    const auto body = data.value("body").toObject();
    const auto total = body.value("total").toInt(-1);
    auto pass = state.value("pass").toObject();
    const auto scope = pass.value("visibility").toString();
    const int previous = pass.value(scope).toObject().value("total").toInt();
    const bool shifted = !oauth && run.cursor && total != previous;
    if (scope != run.options.value("visibility") || run.cursor != pass.value("cursor").toInt()
        || !batch.warning.isEmpty() || batch.ids.size() > 48
        || (!oauth && (total < 0 || (batch.next > total && !(shifted && batch.ids.isEmpty())))))
    {
        throw std::invalid_argument("收藏分页不完整，稍后重新核对");
    }
    if (shifted)
    {
        // 长清单核对时新增收藏会挤动后续页。继续收录，等清单稳定后再确认移除。
        pass.insert("unstable", true);
        auto head = pass.value(scope).toObject();
        head.insert("total", total);
        pass.insert(scope, head);
    }
    const auto works = oauth ? data.value("illusts").toArray() : body.value("works").toArray();
    for (const auto &value : works)
    {
        const auto item = oauth ? PixivApp::bookmark(value.toObject()) : value.toObject();
        const auto hidden = item.value("bookmarkData").toObject().value("private");
        if (hidden.isBool() && hidden.toBool() != (scope == "hide"))
        {
            throw std::invalid_argument("收藏可见性不符，稍后重新核对");
        }
        if (!recordBookmark(library_, request, item, pass.value("cycle").toString()) && !shifted)
        {
            throw std::invalid_argument("收藏分页重复，保留上次记录");
        }
    }
    if (!run.cursor)
    {
        QJsonObject head;
        head.insert("total", total);
        head.insert("pid", batch.ids.value(0));
        pass.insert(scope, head);
        // 只有旧首项恰好后移了新增数量时，才可用首屏覆盖本次增量。
        const auto old = state.value(scope).toObject();
        const auto before = old.value("total").toInt();
        const auto delta = total - before;
        const bool gap = oauth ? !batch.complete && !batch.ids.contains(old.value("pid").toString())
            : delta < 0 || (before && batch.ids.value(delta) != old.value("pid")) || (!before && !batch.complete);
        if (!pass.value("full").toBool() && gap)
        {
            pass.insert("audit", true);
        }
    }
    pass.insert("cursor", shifted ? qMax(batch.next, total - (previous - run.cursor)) : batch.next);
    pass.insert("appCursor", batch.nextBookmark);
    if (!batch.complete && pass.value("full").toBool())
    {
        state.insert("pass", pass);
        state.insert("message", "等待下一页");
        return;
    }
    if (!batch.complete)
    {
        pass.insert("partial", true);
    }
    if (scope == "show")
    {
        pass.insert("visibility", "hide");
        pass.remove("appCursor");
        pass.insert("cursor", 0);
        state.insert("pass", pass);
        state.insert("message", "等待非公开清单");
        return;
    }

    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (pass.value("unstable").toBool())
    {
        state.remove("pass");
        state.insert("audit", true);
        state.insert("next", now + checkInterval);
        state.insert("message", "收藏有变化，已保留原记录，稍后复核");
        return;
    }
    // App API 不声明总数，无法从不可见作品和缺项推断取消收藏。以作品详情的明确状态为准。
    if (!oauth && !pass.value("partial").toBool())
    {
        // 只有两份列表全部成功才能确认取消收藏。期间从详情新得到的记录留到下一轮复核。
        Query confirmed(db_, "SELECT count(*) FROM bookmark_item WHERE uid=? AND cycle=?",
            run.uid, pass.value("cycle").toString());
        confirmed.next();
        if (confirmed.number() != pass.value("show").toObject().value("total").toInteger() + total)
        {
            throw std::invalid_argument("清单与已登记作品数不符，保留上次记录");
        }
        Query(db_, R"(
            UPDATE account_work AS a SET bookmarked=0 WHERE a.uid=? AND a.bookmarked=1
            AND NOT EXISTS(SELECT 1 FROM bookmark_item b WHERE b.uid=a.uid AND b.work_id=a.work_id AND b.cycle=?)
            AND NOT EXISTS(SELECT 1 FROM work_origin o WHERE o.uid=a.uid AND o.work_id=a.work_id
                AND o.kind<>'收藏同步' AND o.last_seen>=?))",
            run.uid, pass.value("cycle").toString(), pass.value("start").toInteger()).next();
        Query(db_, R"(
            DELETE FROM bookmark_item AS b WHERE uid=? AND cycle<>?
            AND NOT EXISTS(SELECT 1 FROM work_origin o WHERE o.uid=b.uid AND o.work_id=b.work_id
                AND o.kind='自动收藏' AND o.last_seen>=?))",
            run.uid, pass.value("cycle").toString(), pass.value("start").toInteger()).next();
    }
    if (!pass.value("partial").toBool())
    {
        state.insert("verified", now);
        // 短清单增量时也能读完，两次正式完整核对之间保留原来的随机预约。
        if (pass.value("full").toBool() || !state.contains("auditNominal"))
        {
            reserveSync(state, true, now);
        }
        state.remove("audit");
    }
    else if (pass.value("audit").toBool())
    {
        state.insert("audit", true);
    }
    const bool audit = state.value("audit").toBool();
    state.insert("oauth", oauth);
    state.insert("show", pass.value("show"));
    state.insert("hide", pass.value("hide"));
    state.insert("checked", now);
    if (audit)
    {
        state.insert("next", now);
    }
    else
    {
        reserveSync(state, false, now);
    }
    state.insert("message", audit ? "清单有变化，等待完整核对" : oauth ? "已同步可见收藏" : "已同步");
    state.remove("pass");
}
