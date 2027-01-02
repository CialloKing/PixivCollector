#include "Tasks.h"
#include "download/Input.h"
#include "filter/Rules.h"
#include "providers/Pixiv.h"
#include "providers/PixivApp.h"
#include "library/Recognition.h"
#include "library/Content.h"
#include "library/Animation.h"

#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QThread>
#include <cmath>

namespace
{
QString readSetting(Database &db, const QString &key)
{
    Query row(db, "SELECT value FROM download_setting WHERE key=?", key);
    return row.next() ? row.text() : QString();
}

void writeSetting(Database &db, const QString &key, const QString &value)
{
    Query(db, "INSERT OR REPLACE INTO download_setting VALUES(?,?)", key, value).next();
}

double readDownloadSpeed(Database &db)
{
    const auto speed = readSetting(db, "downloadSpeed").toDouble();
    return speed >= 0.1 && speed <= 12 ? speed : 2;
}

// 只在调用方的写事务内登记，其他条件不满足时一并回滚。返回 0 表示可以立即继续。
qint64 reserveWork(Database &db, const QString &key, const QString &pid, qint64 now)
{
    const auto last = decode(readSetting(db, key));
    const auto due = last.value("time").toInteger() + workInterval(readDownloadSpeed(db));
    if (due > now)
    {
        return last.value("pid") == pid ? 0 : due;
    }
    QJsonObject work;
    work.insert("time", now);
    work.insert("pid", pid);
    writeSetting(db, key, encode(work));
    return 0;
}
}

qint64 workInterval(double speed)
{
    return qint64(std::ceil(60000.0 / qBound(0.1, speed, 12.0)));
}

QString encode(const QJsonObject &obj)
{
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

QJsonObject decode(const QString &text)
{
    return QJsonDocument::fromJson(text.toUtf8()).object();
}

Tasks::Tasks(Library &library) : library_(library), db_(library.database())
{
}

QString Tasks::setting(const QString &key)
{
    return readSetting(db_, key);
}

void Tasks::save(const QString &key, const QString &value)
{
    writeSetting(db_, key, value);
}

QString Tasks::namingKey(qint64 root, const QString &pattern)
{
    Query row(db_, "SELECT path,identity FROM library_root WHERE id=?", root);
    if (!row.next())
    {
        throw std::invalid_argument("请先选择归档目录。");
    }
    return "naming/" + row.text(1) + "/" + row.text() + "/" + pattern;
}

bool Tasks::needsConfirmation(const Run &run)
{
    const auto pattern = run.options.value("pattern").toString(legacyPattern);
    return run.root && setting(namingKey(run.root, pattern)) != "1";
}

int Tasks::networkValue(const QString &key, int fallback)
{
    bool ok = false;
    const auto value = setting(key).toInt(&ok);
    return ok && value >= 0 ? value : fallback;
}

bool Tasks::reserveRequest(const QString &detailPid, qint64 *workDue)
{
    // 各账号、计划与命令行共享出发时间。只记录实际启动，不补发休眠期间积攒的请求。
    const auto interval = qint64(qBound(1, networkValue("requestInterval", 3), 3600)) * 1000;
    const QString key = "pixiv.lastRequest";
    if (workDue)
    {
        *workDue = 0;
    }
    // 轮询期间先只读，取得写锁后按实际时刻再核对，避免等待锁的时间缩短下一次间隔。
    if (setting(key).toLongLong() > QDateTime::currentMSecsSinceEpoch() - interval)
    {
        return false;
    }
    Transaction tx(db_);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (limited() || setting(key).toLongLong() > now - interval)
    {
        return false;
    }
    // 批量任务先取得整批详情，后传原图。两个阶段分别按作品计时，避免预览时密集读取详情。
    if (!detailPid.isEmpty())
    {
        const auto due = reserveWork(db_, "pixiv.lastDetail", detailPid, now);
        if (due)
        {
            if (workDue)
            {
                *workDue = due;
            }
            return false;
        }
    }
    save(key, QString::number(now));
    tx.commit();
    return true;
}

double Tasks::downloadSpeed()
{
    return readDownloadSpeed(db_);
}

int Tasks::parallelFiles()
{
    // 并发只允许慢传输和本地校验重叠，作品和文件的启动间隔仍由 reserveDownload 统一控制。
    const auto automatic = qBound(1, QThread::idealThreadCount() - 1, 3);
    return qBound(1, networkValue("parallelFiles", automatic), 12);
}

qint64 Tasks::reserveDownload(Database &db, qint64 run, const QString &pid)
{
    // 多个传输线程共用图库。检查和登记必须在同一次写事务中，等待期间不持锁。
    Transaction tx(db);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto interval = readSetting(db, "fileInterval").toInt();
    const auto nextFile = readSetting(db, "pixiv.lastFile").toLongLong()
        + 1000LL * qBound(1, interval > 0 ? interval : 5, 3600);
    const auto resume = readSetting(db, "pixiv.wait").toLongLong() * 1000;

    // 按运行与 PID 标记首次联网，跨页、暂停、重试和重启沿用。同一间隔内其他任务的同一 PID 也只计一次。
    const bool started = Query(db, "SELECT 1 FROM discovery WHERE run=? AND pid=? AND state='started'", run, pid).next();
    const auto nextWork = started ? 0 : reserveWork(db, "pixiv.lastWork", pid, now);
    const auto due = qMax(resume, qMax(nextWork, nextFile));
    if (due > now)
    {
        return due;
    }
    if (!started)
    {
        Query(db, "UPDATE discovery SET state='started' WHERE run=? AND pid=? AND state='ready'", run, pid).next();
    }
    writeSetting(db, "pixiv.lastFile", QString::number(now));
    tx.commit();
    return 0;
}

void Tasks::throttle(int seconds)
{
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto previous = setting("pixiv.wait").toLongLong();
    // 参考下载器的 200 秒等待。短期内再次限流时加倍，站点要求的更长等待优先。
    const int backoff = previous + 600 > now ? 2 * qBound(100, setting("pixiv.backoff").toInt(), 1800) : 200;
    save("pixiv.backoff", QString::number(backoff));
    save("pixiv.wait", QString::number(qMax(previous, now + qMax(backoff, seconds))));
}

bool Tasks::limited()
{
    return setting("pixiv.wait").toLongLong() > QDateTime::currentSecsSinceEpoch();
}

QList<Run> Tasks::list(bool activeOnly)
{
    const bool suspended = setting("pauseAll") == "1";
    if (activeOnly && suspended)
    {
        return QList<Run>();
    }
    Query rows(db_, R"(
        SELECT t.id,t.uid,t.entry,t.root_id,t.snapshot,phase,t.paused,priority,rate,cursor,complete,message,attempts,wake,
               h.plan,h.kind,p.paused
        FROM task_run t LEFT JOIN plan_run h ON h.run=t.id LEFT JOIN task_plan p ON p.id=h.plan
        WHERE ?=0 OR (phase IN ('discover','queue') AND t.paused=0 AND coalesce(p.paused,0)=0)
        ORDER BY priority DESC,t.id DESC)", activeOnly);
    QList<Run> result;
    while (rows.next())
    {
        Run run;
        run.id = rows.number();
        run.uid = rows.text(1);
        run.entry = rows.text(2);
        run.root = rows.number(3);
        run.options = decode(rows.text(4));
        run.phase = rows.text(5);
        run.paused = rows.number(6);
        run.priority = int(rows.number(7));
        run.rate = int(rows.number(8));
        run.cursor = int(rows.number(9));
        run.complete = int(rows.number(10));
        run.message = rows.text(11);
        run.attempts = int(rows.number(12));
        run.wake = rows.number(13);
        run.plan = rows.number(14);
        run.kind = rows.text(15);
        run.held = suspended || rows.number(16);
        if (!activeOnly)
        {
            Query stats(db_, R"(
                SELECT count(*),sum(state='stored'),sum(state='reused'),sum(state='skipped'),
                       sum(state IN ('failed','repair'))+(SELECT count(*) FROM discovery WHERE run=? AND state='failed'),
                       (SELECT count(*) FROM discovery WHERE run=?),
                       (SELECT count(*) FROM reevaluation WHERE origin=? AND state='waiting')
                FROM task_page WHERE run=?)", run.id, run.id, run.id, run.id);
            stats.next();
            run.stats = QString("发现 %1 件 · %2 页 · 新增 %3 · 复用 %4 · 排除 %5 · 异常 %6")
                .arg(stats.number(5)).arg(stats.number()).arg(stats.number(1)).arg(stats.number(2))
                .arg(stats.number(3)).arg(stats.number(4));
            if (stats.number(6))
            {
                run.stats += QString(" · 待重评 %1").arg(stats.number(6));
            }
        }
        result << run;
    }
    return result;
}

qint64 Tasks::create(const QString &entry, const QString &uid, qint64 root, QJsonObject options, const QJsonObject &once)
{
    options = taskOptions(library_.settings() ? library_.settings()->values() : QJsonObject(), uid, options, once);
    Transaction tx(db_);
    const auto run = insert(entry, uid, root, options);
    tx.commit();
    return run;
}

qint64 Tasks::insert(const QString &entry, const QString &uid, qint64 root, QJsonObject options)
{
    const auto mode = options.value("mode").toString("预览");
    const bool manual = entry == "作品" || entry == "清单" || options.contains("reviewOrigin");
    const auto input = options.value("input").toObject();
    if (!validPid(uid) || (manual && input.isEmpty()) || (entry == "搜索" && options.value("query").toString().isEmpty()))
    {
        throw std::invalid_argument("请选择账号并填写有效的任务范围。");
    }
    if (!root && mode != "仅建档" && entry != "关注")
    {
        throw std::invalid_argument("请先在归档管理中添加目标目录。");
    }
    if (options.contains("workers"))
    {
        if (entry == "收藏" || entry == "关注" || entry == "关注新作" || !options.value("workers").isArray())
        {
            throw std::invalid_argument("账号专属入口只能由绑定账号执行。");
        }
        for (const auto &worker : options.value("workers").toArray())
        {
            if (!validPid(worker.toString()) || !Query(db_, "SELECT 1 FROM account WHERE uid=?", worker.toString()).next())
            {
                throw std::invalid_argument("分工账号未登记。");
            }
        }
    }
    Rules::validate(options.value("filter").toObject());
    reviewDays(options.value("reviewDays").toString(defaultReview));
    options.insert("today", QDate::currentDate().toString(Qt::ISODate));
    options.remove("appCursor");
    options.insert("mode", mode);
    const auto priority = options.value("priority").toInt(2);
    Query(db_, R"(
        INSERT INTO task_run(uid,entry,root_id,snapshot,created,phase,priority,rate,complete)
        VALUES(?,?,nullif(?,0),?,?,'discover',?,?,?))",
        uid, entry, root, encode(options), QDateTime::currentMSecsSinceEpoch(), priority,
        options.value("rate").toInt(), manual).next();
    const auto run = sqlite3_last_insert_rowid(db_.handle());
    int added = 0;
    if (manual)
    {
        const auto key = "list/" + uid + "/" + options.value("file").toString();
        const bool incremental = !options.value("file").toString().isEmpty();
        const auto old = incremental ? decode(setting(key)) : QJsonObject();
        for (auto it = input.begin(); it != input.end(); ++it)
        {
            if (!validPid(it.key()) || !it->isArray())
            {
                throw std::invalid_argument("作品清单内容无效。");
            }
            if (old.value(it.key()) != it.value())
            {
                Query(db_, "INSERT INTO discovery(run,pid,position) VALUES(?,?,?)", run, it.key(), ++added).next();
            }
        }
        if (!added)
        {
            throw std::invalid_argument("清单没有新增或修改的作品。");
        }
        if (incremental)
        {
            save(key, encode(input));
        }
    }
    return run;
}

QString workerFor(const QString &uid, const QJsonObject &options, const QString &pid)
{
    const auto workers = options.value("workers").toArray();
    if (workers.isEmpty() || pid.isEmpty())
    {
        return uid;
    }
    // PID 固定分工，列表仍由主账号获取。重试、重启、重评与同一作品的所有页都不能自动换号。
    qsizetype index = 0;
    for (const auto ch : pid)
    {
        index = (index * 10 + ch.digitValue()) % (workers.size() + 1);
    }
    return index == 0 ? uid : workers.at(index - 1).toString();
}

bool Tasks::current(const Session &session, qint64 run, const QString &phase, const QString &pid)
{
    if (!library_.accounts().active(session) || setting("pauseAll") == "1")
    {
        return false;
    }
    Query row(db_, R"(
        SELECT t.uid,CASE WHEN ? THEN json_extract(t.snapshot,'$.workers') END FROM task_run t
        LEFT JOIN plan_run h ON h.run=t.id LEFT JOIN task_plan p ON p.id=h.plan
        WHERE t.id=? AND phase=? AND t.paused=0 AND coalesce(p.paused,0)=0)", !pid.isEmpty(), run, phase);
    if (!row.next())
    {
        return false;
    }
    QJsonObject options;
    if (!row.text(1).isEmpty())
    {
        options.insert("workers", QJsonDocument::fromJson(row.text(1).toUtf8()).array());
    }
    return workerFor(row.text(), options, pid) == session.uid;
}

Request Tasks::next(const Run &run)
{
    Request request;
    request.run = run;
    request.sent = QDateTime::currentMSecsSinceEpoch();
    request.session = library_.accounts().session(run.uid);
    if (!current(request.session, run.id, "discover") || limited() || run.wake > QDateTime::currentSecsSinceEpoch())
    {
        return request;
    }
    Query pending(db_, R"(
        SELECT pid,detail FROM discovery WHERE run=? AND state='pending' ORDER BY position LIMIT 1)", run.id);
    if (pending.next())
    {
        request.pid = pending.text();
        request.session = library_.accounts().session(workerFor(run.uid, run.options, request.pid));
        if (!library_.accounts().active(request.session))
        {
            return request;
        }
        request.work = decode(pending.text(1));
        QJsonObject options;
        options.insert("query", request.pid);
        const auto kind = request.work.isEmpty() ? "作品" : request.work.value("type") == "ugoira" ? "动图" : "页";
        request.url = Pixiv::request(kind, request.session.uid, options, 0);
    }
    else if (!run.complete)
    {
        // 网页页号和 App API 的偏移量不能混用。换方式后从首页按已登记的 PID 去重。
        if (run.cursor && run.options.contains("appCursor") != bool(library_.accounts().oauth(request.session)))
        {
            request.run.cursor = 0;
            request.run.options.remove("appCursor");
        }
        request.url = Pixiv::request(run.entry, run.uid, run.options, request.run.cursor);
    }
    else
    {
        const auto mode = run.options.value("mode").toString();
        const bool preview = Query(db_, "SELECT 1 FROM task_page WHERE run=? AND state='preview'", run.id).next();
        const auto phase = preview ? "preview" : mode == "仅建档" || run.entry == "关注"
            || run.options.value("baseline").toBool() ? "done" : "queue";
        Transaction tx(db_);
        reconcile(run);
        Query(db_, "UPDATE task_run SET phase=? WHERE id=?", QString(phase), run.id).next();
        if (run.options.contains("autoBookmark") && !preview && !needsConfirmation(run))
        {
            queueArtistBookmarks(run.id);
        }
        tx.commit();
    }
    return request;
}

void Tasks::expand(const Request &request, const QJsonObject &data)
{
    const auto &run = request.run;
    Query count(db_, "SELECT count(*) FROM discovery WHERE run=?", run.id);
    count.next();
    int seen = int(count.number());
    auto options = run.options;
    options.insert("seen", seen);
    const bool oauth = library_.accounts().oauth(request.session);
    auto batch = oauth ? PixivApp::list(request, data) : Pixiv::list(run.entry, options, data, run.cursor);
    const int limit = options.value("limit").toInt();
    const bool monitor = options.contains("owner");
    const bool baseline = options.value("baseline").toBool();
    bool overlap = false;
    for (const auto &pid : std::as_const(batch.ids))
    {
        if (monitor)
        {
            // 收藏按新增时间倒序。只对比 PID，不能以作品投稿时间判断是否新收藏。
            const bool known = !baseline && Query(db_, "SELECT 1 FROM plan_item WHERE plan=? AND pid=?",
                run.plan, pid).next();
            overlap |= known;
            Query(db_, "INSERT OR IGNORE INTO discovery(run,pid,position,state,message) VALUES(?,?,?,?,?)",
                run.id, pid, seen + 1, QString(baseline ? "excluded" : known ? "known" : "pending"),
                QString(baseline ? "首次登记，不下载历史收藏" : known ? "已登记" : "")).next();
            seen += sqlite3_changes(db_.handle());
            continue;
        }
        // 列表总是从头核对稳定 ID，旧作品今天被收藏也能进入队列。重查最近一批以捕捉增页和修订。
        const bool known = run.kind == "增量" && run.entry != "排行" && Query(db_, R"(
            SELECT 1 FROM plan_item i JOIN discovery d ON i.last_run=d.run AND i.pid=d.pid
            WHERE i.plan=? AND i.pid=? AND i.missing=0 AND (? >= 24 OR d.state='excluded') AND NOT EXISTS(
                SELECT 1 FROM task_page p WHERE p.run=i.last_run AND p.pid=i.pid AND state IN ('failed','repair','queued'))
            )", run.plan, pid, seen).next();
        const bool beyond = options.value("initial").toBool() && options.value("history") == "最新 N 件"
            && seen >= options.value("latest").toInt();
        Query(db_, "INSERT OR IGNORE INTO discovery(run,pid,position,state,message) VALUES(?,?,?,?,?)",
            run.id, pid, batch.ranks.value(pid, seen + 1), QString(known ? "known" : beyond ? "excluded" : "pending"),
            QString(known ? "已记录，完整核对时刷新" : beyond ? "超出首次补历史范围" : "")).next();
        seen += sqlite3_changes(db_.handle());
        if (run.entry != "排行" && limit && seen >= limit)
        {
            batch.complete = true;
            break;
        }
    }
    for (auto it = batch.artists.begin(); it != batch.artists.end(); ++it)
    {
        Query(db_, "INSERT OR IGNORE INTO task_artist VALUES(?,?,?)", run.id, it.key(), it.value()).next();
        Query(db_, "INSERT OR REPLACE INTO account_artist VALUES(?,?,1)", run.uid, it.key()).next();
    }
    if (overlap && run.kind == "增量")
    {
        // 遇到已记录的收藏后不再逐页扫描旧列表，完整核对才遍历所有页。
        batch.complete = true;
    }
    else if (run.plan && batch.complete && !limit && (run.entry == "收藏" || run.entry == "关注" || run.entry == "画师"))
    {
        const auto total = data.value("body").toObject().value("total").toInt(-1);
        Query artists(db_, "SELECT count(*) FROM task_artist WHERE run=?", run.id);
        artists.next();
        if (total >= 0 && total != (run.entry == "关注" ? artists.number() : seen))
        {
            batch.complete = false;
            batch.warning = "去重后清单与声明数量不符";
        }
    }
    if (oauth && !batch.complete)
    {
        Query(db_, "UPDATE task_run SET snapshot=json_set(snapshot,'$.appCursor',?) WHERE id=?",
            batch.nextBookmark, run.id).next();
    }
    else
    {
        Query(db_, "UPDATE task_run SET snapshot=json_remove(snapshot,'$.appCursor') WHERE id=? AND json_type(snapshot,'$.appCursor') IS NOT NULL",
            run.id).next();
    }
    Query(db_, "UPDATE task_run SET cursor=?,complete=?,message=? WHERE id=?",
        batch.next, batch.complete ? 1 : batch.warning.isEmpty() ? 0 : -1, batch.warning, run.id).next();
}

void Tasks::recordDetail(const Request &request, qint64 id, QJsonObject &work)
{
    const auto &run = request.run;
    Observation source;
    source.entry = run.options.contains("owner") ? "公开收藏监控" : run.options.contains("history") ? "订阅" : run.entry;
    source.artist = work.value("artistId").toString();
    if (work.value("saved").isBool() || (run.entry == "收藏" && !run.options.contains("owner")))
    {
        source.bookmarked = work.take("saved").toBool(true);
        // 早于自动收藏发出的详情可能稍后才返回，不能用旧状态撤销已确认的收藏。
        if (source.bookmarked == false && Query(db_, R"(
            SELECT 1 FROM work_origin WHERE uid=? AND work_id=? AND kind='自动收藏' AND last_seen>=?)",
            request.session.uid, id, request.sent).next())
        {
            source.bookmarked.reset();
        }
    }
    if (work.value("followed").isBool())
    {
        source.following = work.take("followed").toBool();
    }
    if (run.entry == "排行" && !run.options.contains("reviewOrigin"))
    {
        Query rank(db_, "SELECT position FROM discovery WHERE run=? AND pid=?", run.id, request.pid);
        if (rank.next())
        {
            work.insert("rank", rank.number());
        }
    }
    library_.accounts().observe(request.session, id, source);
    // 详情与原图分开提交。页清单不可见或下载失败也不丢失简介与统计。
    Query previous(db_, "SELECT data FROM source_info WHERE work_id=?", id);
    if (previous.next())
    {
        const auto old = decode(previous.text());
        const auto cover = work.value("original");
        // 缺失字段保留上次有效值。明确返回空简介时则按站点内容更新。
        for (auto it = old.constBegin(); it != old.constEnd(); ++it)
        {
            if (!work.contains(it.key()) && it.key() != "ugoiraInfo")
            {
                work.insert(it.key(), it.value());
            }
        }
        if (work.value("type") == "ugoira" && old.contains("ugoiraInfo")
            && (cover.isUndefined() || old.value("ugoiraInfo").toObject().value("originalThumbnail") == cover))
        {
            // 详情仅返回封面，不能用封面地址覆盖此前已核实的动图包。
            work.insert("ugoiraInfo", old.value("ugoiraInfo"));
            work.insert("original", old.value("original"));
            work.insert("regular", old.value("regular"));
            work.insert("small", old.value("small"));
        }
    }
    saveSource(db_, id, request.pid, work);
}

void Tasks::plan(const Request &request, const QJsonArray &pages)
{
    const auto &run = request.run;
    const auto &options = run.options;
    const auto &pid = request.pid;
    auto work = request.work;
    const auto uid = work.value("artistId").toString();
    const auto selected = options.value("input").toObject().value(pid).toArray();
    const auto mode = options.value("mode").toString();
    const bool archive = mode == "仅建档";
    for (const auto &number : selected)
    {
        if (number.toInt(-1) < 0 || number.toInt() >= pages.size())
        {
            throw std::invalid_argument("指定页号超出作品范围。");
        }
    }
    const auto id = assignWork(db_, pid, -1);
    // 作品档案以 p0 为基准，即使本次只下载了后面的页面。
    const auto first = pages.first().toObject();
    if (first.contains("url"))
    {
        if (work.value("type") == "ugoira")
        {
            QJsonObject animation;
            animation.insert("frames", first.value("frames"));
            animation.insert("mime_type", first.value("mime_type").toString());
            animation.insert("originalThumbnail", work.value("ugoiraInfo").toObject()
                .value("originalThumbnail").toString(work.value("original").toString()));
            work.insert("ugoiraInfo", animation);
            work.insert("regular", first.value("regular"));
            work.insert("small", first.value("regular"));
        }
        work.insert("original", first.value("url"));
        if (first.value("width").toInt() > 0 && first.value("height").toInt() > 0)
        {
            work.insert("fullWidth", first.value("width"));
            work.insert("fullHeight", first.value("height"));
        }
        if (work.value("thumb").toString().isEmpty())
        {
            work.insert("thumb", first.value("thumb"));
        }
        Query(db_, "UPDATE discovery SET detail=? WHERE run=? AND pid=?", encode(work), run.id, pid).next();
    }
    saveSource(db_, id, pid, work);
    const auto published = QDateTime::fromString(work.value("publishedAt").toString(), Qt::ISODate);
    const auto today = QDate::fromString(options.value("today").toString(), Qt::ISODate);
    if (published.isValid())
    {
        const auto age = qMax<qint64>(0, published.toLocalTime().date().daysTo(today));
        work.insert("age", age);
        if (work.value("bookmarks").isDouble())
        {
            work.insert("daily", work.value("bookmarks").toDouble() / qMax<qint64>(1, age));
        }
    }
    auto enriched = pages;
    const auto locations = library_.locations(id);
    for (int i = 0; i < pages.size(); ++i)
    {
        auto page = pages.at(i).toObject();
        QString state = locations.isEmpty() ? "未下载" : "缺页";
        Query version(db_, R"(
            SELECT o.file_id FROM original o JOIN file_location f ON f.id=o.file_id AND f.content_id=o.content_id
            JOIN file_ref x ON x.file_id=f.id AND x.work_id=o.work_id AND x.page=o.page_no AND x.active=1
            WHERE o.work_id=? AND o.page_no=? AND version=?)", id, i, page.value("version").toString());
        const auto file = version.next() ? version.number() : 0;
        if (Query(db_, "SELECT 1 FROM original WHERE work_id=? AND page_no=? AND version<>?",
            id, i, page.value("version").toString()).next())
        {
            page.insert("revision", true);
        }
        for (const auto &location : locations)
        {
            if (location.page == i && location.available())
            {
                state = location.id == file ? "已下载" : "旧版本";
                if (location.id == file)
                {
                    break;
                }
            }
        }
        if (page.contains("frames"))
        {
            for (const auto &asset : versions(db_, id))
            {
                if (asset.kind != "ugoira")
                {
                    continue;
                }
                const bool same = asset.details.value("source") == page.value("version")
                    && asset.details.value("timelineHash") == page.value("timelineHash");
                if (same)
                {
                    state = asset.file.available() && Ugoira::table(asset).available() ? "已下载" : "缺页";
                    break;
                }
                state = "旧版本";
                page.insert("revision", true);
            }
        }
        page.insert("local", state);
        enriched.replace(i, page);
    }
    Query marks(db_, "SELECT data,revision FROM local_work WHERE work_id=?", id);
    if (marks.next() && Marks::decode(marks.text(), marks.number(1)).hidden)
    {
        work.insert("hidden", true);
    }
    else
    {
        work.insert("hidden", false);
    }
    const auto decisions = Rules::evaluate(options.value("filter").toObject(), work, enriched);
    const auto previous = options.value("previous").toInteger();
    const bool ignored = run.plan && Query(db_, R"(
        SELECT 1 FROM reevaluation r JOIN plan_run h ON h.run=r.origin
        WHERE h.plan=? AND r.pid=? AND r.state='ignored')", run.plan, pid).next();
    bool passed = false;
    QString reviewReason;
    for (int i = 0; i < pages.size(); ++i)
    {
        const auto page = enriched.at(i).toObject();
        auto decision = decisions.at(i);
        const bool skipped = !selected.isEmpty() && !selected.contains(i);
        const bool excluded = previous && Query(db_, R"(
            SELECT 1 FROM task_page WHERE run=? AND pid=? AND page=? AND selected=0 AND reason LIKE '手动排除%')",
            previous, pid, i).next();
        const auto reason = exclusionReason(db_, pid, uid, i);
        if (!reason.isEmpty())
        {
            decision.match = 0;
            decision.reason = reason;
        }
        else if (skipped || excluded || ignored)
        {
            decision.match = 0;
            decision.reason = ignored ? "本计划永久排除" : excluded ? "手动排除 · 沿用上次选择" : "清单未选中此页";
        }
        else if (decision.match == 0 && decision.mayPass && reviewReason.isEmpty())
        {
            reviewReason = decision.reason;
        }
        passed |= decision.match == 1;
        if (work.value("aiTag").toBool())
        {
            decision.reason += " · 含 AI 标签，站点标记 " + work.value("ai").toString();
        }
        QString target;
        QString state = !reason.isEmpty() ? "skipped" : archive ? "archived" : mode == "预览" || decision.match < 0
            ? "preview" : decision.match ? "queued" : "skipped";
        if (!archive)
        {
            target = targetName(options.value("pattern").toString(legacyPattern), work, page, options.value("today").toString());
        }
        Query(db_, R"(
            INSERT INTO task_page(run,pid,page,data,target,reason,selected,state,part)
            VALUES(?,?,?,?,?,?,?,?,?))", run.id, pid, i, encode(page), target, decision.reason,
            decision.match == 1, state, QUuid::createUuid().toString(QUuid::Id128)).next();
    }
    if (!archive && !ignored)
    {
        recordReview(request, published, reviewReason, passed);
    }
    Query(db_, "UPDATE discovery SET state='ready' WHERE run=? AND pid=?", run.id, pid).next();
}

void Tasks::receive(const Request &request, const QJsonObject &data, int status, int delay)
{
    const auto &run = request.run;
    if (status == 429)
    {
        // 即使用户刚暂停任务，已到达的站点限流信号仍对其他任务有效。
        throttle(delay);
    }
    if (run.id == -3)
    {
        receiveArtistBookmark(request, data, status);
        return;
    }
    if (run.id == -2)
    {
        receiveBookmarks(request, data, status);
        return;
    }
    if (status == 429)
    {
        return;
    }
    if (run.id == -1)
    {
        receiveRefresh(request, data, status);
        return;
    }
    if (!current(request.session, run.id, "discover", request.pid))
    {
        return;
    }
    if (status == 401)
    {
        library_.accounts().expire(request.session);
        return;
    }
    if (status == 0 || ((status >= 500 || status == 408) && run.attempts < 3))
    {
        Query(db_, "UPDATE task_run SET attempts=attempts+?,wake=?,message=? WHERE id=?",
            status != 0, QDateTime::currentSecsSinceEpoch() + (status ? 2 << run.attempts : 15),
            QString(status ? "等待重试" : "等待网络"), run.id).next();
        return;
    }
    try
    {
        if (status != 200)
        {
            throw std::runtime_error(status == 403 ? "无权访问" : status == 404 ? "未找到，待核查" : "站点请求失败");
        }
        Transaction tx(db_);
        Query(db_, "UPDATE task_run SET attempts=0,wake=0,message=CASE WHEN complete<0 THEN message ELSE '' END WHERE id=?", run.id).next();
        if (request.pid.isEmpty())
        {
            expand(request, data);
        }
        else if (request.work.isEmpty())
        {
            auto work = Pixiv::detail(request.pid, data);
            const auto published = QDateTime::fromString(work.value("publishedAt").toString(), Qt::ISODate);
            const auto date = published.toLocalTime().date().toString(Qt::ISODate);
            const auto begin = run.options.value("begin").toString();
            const auto end = run.options.value("end").toString();
            if (date.isEmpty() && (!begin.isEmpty() || !end.isEmpty()))
            {
                throw std::runtime_error("缺少有效的投稿日期，无法核对范围。");
            }
            const bool outside = run.options.contains("history") ? outsideHistory(request, published)
                : (!begin.isEmpty() && date < begin) || (!end.isEmpty() && date > end);
            const bool catalog = run.options.value("mode") == "仅建档";
            if (run.entry == "画师" && run.options.value("query") != work.value("artistId"))
            {
                throw std::runtime_error("返回作品的画师与任务不符。");
            }
            if (!outside)
            {
                recordDetail(request, assignWork(db_, request.pid, -1), work);
            }
            Query(db_, "UPDATE discovery SET detail=?,state=?,message=? WHERE run=? AND pid=?",
                encode(work), QString(outside ? "excluded" : "pending"), QString(outside ? "不在所选历史范围内" : ""),
                run.id, request.pid).next();
            if (outside && run.options.contains("reviewOrigin"))
            {
                Query(db_, "UPDATE reevaluation SET state='stopped',active=NULL WHERE active=?", run.id).next();
            }
            if (!outside && catalog)
            {
                auto item = request;
                item.work = work;
                QJsonArray pages;
                for (int i = 0; i < work.value("pageCount").toInt(); ++i)
                {
                    QJsonObject page;
                    page.insert("page", i);
                    pages.append(page);
                }
                plan(item, pages);
            }
            else if (!outside && library_.accounts().oauth(request.session) && work.value("type") != "ugoira")
            {
                // App API 的详情已含页地址。先提交资料，避免原图不可见时连简介和统计也被回滚。
                tx.commit();
                Transaction files(db_);
                auto item = request;
                item.work = work;
                QJsonObject pages;
                pages.insert("body", data.value("pages"));
                plan(item, Pixiv::pages(work, pages));
                files.commit();
                return;
            }
        }
        else
        {
            plan(request, Pixiv::pages(request.work, data));
        }
        tx.commit();
    }
    catch (const std::exception &e)
    {
        if (request.pid.isEmpty())
        {
            Query(db_, "UPDATE task_run SET complete=-1,message=? WHERE id=?", QString::fromUtf8(e.what()), run.id).next();
        }
        else
        {
            Query(db_, "UPDATE discovery SET state='failed',message=? WHERE run=? AND pid=?",
                QString::fromUtf8(e.what()), run.id, request.pid).next();
            Query(db_, "UPDATE task_run SET attempts=0,wake=0 WHERE id=?", run.id).next();
            Query(db_, "UPDATE reevaluation SET state='stopped',active=NULL,reason=? WHERE active=?",
                QString::fromUtf8(e.what()), run.id).next();
        }
    }
}

void Tasks::choose(qint64 run, qint64 page, bool selected)
{
    Transaction tx(db_);
    Query(db_, R"(
        UPDATE task_page SET selected=?,reason=?
        WHERE run=? AND id=? AND state='preview' AND EXISTS(SELECT 1 FROM task_run WHERE id=? AND phase='preview'))",
        selected, QString(selected ? "手动选中" : "手动排除"), run, page, run).next();
    if (sqlite3_changes(db_.handle()))
    {
        Query(db_, R"(
            UPDATE reevaluation SET state='stopped',active=NULL WHERE state='waiting'
            AND (origin=? OR active=?) AND pid=(SELECT pid FROM task_page WHERE id=?))", run, run, page).next();
    }
    tx.commit();
}

void Tasks::control(qint64 run, const QString &action)
{
    Transaction tx(db_);
    if (action == "确认")
    {
        Query(db_, "UPDATE task_run SET phase='queue' WHERE id=? AND phase='preview'", run).next();
        if (sqlite3_changes(db_.handle()))
        {
            Query(db_, R"(
                UPDATE task_page SET state=CASE WHEN selected THEN 'queued' ELSE 'skipped' END
                WHERE run=? AND state='preview')", run).next();
            queueArtistBookmarks(run);
        }
    }
    else if (action == "取消")
    {
        Query(db_, "UPDATE task_run SET phase='cancelled',paused=0 WHERE id=? AND phase!='done'", run).next();
        Query(db_, R"(
            DELETE FROM artist_bookmark WHERE run=? AND state<>'done'
            AND EXISTS(SELECT 1 FROM task_run WHERE id=? AND phase='cancelled'))", run, run).next();
        Query(db_, R"(
            UPDATE task_run SET phase='cancelled',paused=0 WHERE phase<>'done' AND id IN
                (SELECT active FROM reevaluation WHERE origin=? AND state='waiting'))", run).next();
        Query(db_, R"(
            UPDATE reevaluation SET state='stopped',active=NULL WHERE state='waiting' AND (origin=? OR active=?))",
            run, run).next();
    }
    else if (action == "重试失败")
    {
        if (Query(db_, R"(
            SELECT 1 FROM plan_run a JOIN plan_run b USING(plan) JOIN task_run t ON t.id=b.run
            JOIN task_plan p ON p.id=b.plan
            WHERE a.run=? AND (p.cancelled OR t.phase NOT IN ('done','cancelled')))", run).next())
        {
            throw std::invalid_argument("关联计划已取消或正在执行。");
        }
        Query(db_, R"(
            UPDATE task_run SET phase='discover',complete=max(complete,0),wake=0,attempts=0,message=''
            WHERE id=? AND phase='done')", run).next();
        if (sqlite3_changes(db_.handle()))
        {
            Query(db_, "UPDATE discovery SET state='pending',detail='',message='' WHERE run=? AND state='failed'", run).next();
            Query(db_, R"(
                UPDATE task_page SET state='queued',attempts=0,wake=0,message=''
                WHERE run=? AND state IN ('failed','repair'))", run).next();
        }
    }
    else if (action == "暂停" || action == "继续")
    {
        Query(db_, "UPDATE task_run SET paused=? WHERE id=? AND phase IN ('discover','queue')", action == "暂停", run).next();
        if (action == "继续")
        {
            Query(db_, "UPDATE task_page SET wake=0 WHERE run=? AND state='queued'", run).next();
        }
    }
    tx.commit();
}

void Tasks::tune(qint64 run, int priority, int rate)
{
    Query(db_, "UPDATE task_run SET priority=?,rate=? WHERE id=?", priority, rate, run).next();
}
