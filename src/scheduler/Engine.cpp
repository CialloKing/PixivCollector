#include "Engine.h"

#include <QDateTime>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QLocale>
#include <QSet>
#include <QtConcurrentRun>

namespace
{
QNetworkProxy loadProxy(const QString &text)
{
    const auto obj = decode(text);
    const auto type = obj.value("type").toInt();
    return QNetworkProxy(QNetworkProxy::ProxyType(type), obj.value("host").toString(),
        quint16(obj.value("port").toInt()));
}

QString proxySettings(const QNetworkProxy &proxy)
{
    QJsonObject obj;
    obj.insert("type", int(proxy.type()));
    obj.insert("host", proxy.hostName());
    obj.insert("port", proxy.port());
    return encode(obj);
}
}

Engine::Engine(Library &library, QObject *parent, bool standalone)
    : QObject(parent), tasks(library), library_(library), standalone_(standalone)
{
    globalProxy = loadProxy(tasks.setting("globalProxy"));
    pixivProxy = loadProxy(tasks.setting("pixivProxy"));
    if (!standalone_)
    {
        tasks.startup();
    }
    connect(&timer_, &QTimer::timeout, this, &Engine::schedule);
    timer_.start(500);
    refillTimer_.setSingleShot(true);
    connect(&refillTimer_, &QTimer::timeout, this, &Engine::schedule);
    sample_.start();
}

void Engine::selectRun(qint64 id)
{
    if (standalone_)
    {
        if (selected_ && selected_ != id)
        {
            throw std::runtime_error("独立命令行正在执行其他任务。");
        }
        for (const auto &run : tasks.list(true))
        {
            if (run.id != id)
            {
                continue;
            }
            auto accounts = run.options.value("workers").toArray();
            accounts.prepend(run.uid);
            for (const auto &uid : std::as_const(accounts))
            {
                if (!library_.accounts().active(library_.accounts().session(uid.toString())))
                {
                    emit restoreAccount(uid.toString());
                }
            }
            break;
        }
        selected_ = id;
    }
    schedule();
}

Engine::~Engine()
{
    stop();
    pool_.waitForDone();
}

void Engine::stop()
{
    stopped_ = true;
    timer_.stop();
    refillTimer_.stop();
    requests_.clear();
    for (const auto &job : std::as_const(jobs_))
    {
        job.budget->stop = true;
    }
}

void Engine::pauseAll(bool paused)
{
    // 全局暂停是独立开关，不重写用户对某次运行或某个计划的选择。
    tasks.save("pauseAll", paused ? "1" : "0");
    schedule();
    emit changed();
}

void Engine::updateNetwork(const QNetworkProxy &global, const QNetworkProxy &source)
{
    // 认证只在本次进程中使用。便携图库不保存代理用户名和密码。
    tasks.save("globalProxy", proxySettings(global));
    tasks.save("pixivProxy", proxySettings(source));
    globalProxy = global;
    pixivProxy = source;
    downloadDue_.clear();
}

void Engine::receive(const Request &request, const QJsonObject &data, int status, int delay)
{
    const auto pending = requests_.find(request.run.id);
    if (pending == requests_.end() || pending->session.generation != request.session.generation
        || pending->url != request.url || pending->session.uid != request.session.uid
        || pending->pid != request.pid || pending->run.plan != request.run.plan
        || pending->addBookmark != request.addBookmark || pending->sent != request.sent)
    {
        return;
    }
    requests_.erase(pending);
    try
    {
        const bool expired = status == 401 && library_.accounts().active(request.session);
        tasks.receive(request, data, status, delay);
        if (expired && !library_.accounts().active(request.session))
        {
            emit notification("账号 " + request.session.uid + " 需要重新登录", true);
        }
        emit changed();
    }
    catch (const std::exception &e)
    {
        emit problem(QString::fromUtf8(e.what()));
    }
}

void Engine::schedule()
{
    if (stopped_)
    {
        return;
    }
    try
    {
        dispatch();
    }
    catch (const std::exception &e)
    {
        emit problem(QString::fromUtf8(e.what()));
    }
}

void Engine::report(const Run &run)
{
    Query row(library_.database(), R"(
        SELECT complete<0 OR EXISTS(SELECT 1 FROM discovery WHERE run=t.id AND state='failed')
            OR EXISTS(SELECT 1 FROM task_page WHERE run=t.id AND state IN ('failed','repair'))
        FROM task_run t WHERE id=? AND phase='done')", run.id);
    if (row.next())
    {
        const bool errors = row.number() != 0;
        emit notification(QString("#%1 %2 · %3").arg(run.id).arg(run.entry,
            errors ? "有异常，请查看下载管理" : "已完成"), errors);
    }
}

void Engine::balance()
{
    const auto global = qint64(tasks.networkValue("rate", 0)) * 1024;
    QHash<qint64, int> count;
    for (const auto &job : std::as_const(jobs_))
    {
        ++count[job.run.id];
    }
    for (const auto &job : std::as_const(jobs_))
    {
        const auto perTask = qint64(job.run.rate) * 1024 / count.value(job.run.id);
        const auto share = global / jobs_.size();
        job.budget->bytesPerSecond = share && perTask ? qMin(share, perTask) : qMax(share, perTask);
    }
}

void Engine::dispatch()
{
    const auto now = QDateTime::currentSecsSinceEpoch();
    if (!standalone_ && now != tick_)
    {
        tick_ = now;
        if (tasks.tick(now))
        {
            emit changed();
        }
    }
    auto runs = tasks.list(true);
    if (standalone_)
    {
        runs.removeIf([this](const Run &run)
        {
            return run.id != selected_;
        });
    }
    timer_.setInterval(runs.isEmpty() ? 1000 : 200);
    const auto nowMs = QDateTime::currentMSecsSinceEpoch();
    downloadDue_.removeIf([nowMs](QHash<qint64, qint64>::iterator entry)
    {
        return entry.value() <= nowMs;
    });
    QSet<qint64> busy;
    for (const auto &request : std::as_const(requests_))
    {
        busy.insert(request.run.id);
    }
    for (auto &job : jobs_)
    {
        busy.insert(job.run.id);
        if (!tasks.current(sessions_.value(job.id), job.run.id, "queue", job.pid))
        {
            job.budget->stop = true;
        }
        for (const auto &run : std::as_const(runs))
        {
            if (job.run.id == run.id)
            {
                job.run.rate = run.rate;
            }
        }
    }
    if (sample_.elapsed() >= 500 && (working_ || !runs.isEmpty()))
    {
        qint64 bytes = finishedBytes_;
        for (const auto &job : std::as_const(jobs_))
        {
            bytes += job.budget->bytes.load();
        }
        const auto speed = (bytes - sampledBytes_) * 1000 / sample_.restart();
        sampledBytes_ = bytes;
        working_ = !runs.isEmpty();
        QString note;
        if (tasks.limited())
        {
            note = " · 站点限流";
        }
        else
        {
            qint64 due = 0;
            for (const auto &run : std::as_const(runs))
            {
                const auto time = downloadDue_.value(run.id);
                if (time && (!due || time < due))
                {
                    due = time;
                }
            }
            if (due)
            {
                note = QString(" · 等待间隔 %1 秒").arg((due - nowMs + 999) / 1000);
            }
        }
        emit activity(working_ ? QString("任务 %1 · 传输 %2 · %3/s%4").arg(runs.size()).arg(jobs_.size())
            .arg(QLocale().formattedDataSize(speed), note) : "队列空闲");
    }
    const auto taskLimit = qBound(1, tasks.networkValue("parallelTasks", 2), 8);
    const auto refreshLibrary = [&]()
    {
        if (standalone_ || busy.size() >= taskLimit)
        {
            return;
        }
        // 首次启动给收藏同步留出恢复登录的时间。三种后台任务轮流尝试，共用前台的请求间隔。
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            const int kind = (backgroundNext_ + attempt) % 3;
            if (requests_.contains(-1 - kind) || (kind == 1 && !bookmarksStart_.hasExpired()))
            {
                continue;
            }
            const auto refresh = kind == 0 ? tasks.nextRefresh() : kind == 1 ? tasks.nextBookmarks() : tasks.nextArtistBookmark();
            if (!refresh.url.isEmpty())
            {
                backgroundNext_ = (kind + 1) % 3;
                refreshLast_ = true;
                requests_.insert(refresh.run.id, refresh);
                busy.insert(refresh.run.id);
                emit requestReady(refresh);
                break;
            }
        }
    };
    // 更新周期短于全局请求间隔时，给前台任务保留下一次机会。
    const bool foregroundFirst = refreshLast_ && !runs.isEmpty();
    if (!foregroundFirst)
    {
        refreshLibrary();
    }
    balance();
    if (runs.isEmpty() || tasks.limited())
    {
        return;
    }
    const auto fileLimit = tasks.parallelFiles();
    pool_.setMaxThreadCount(fileLimit);
    // 同级任务轮流领取一个文件，避免先枚举的大画师占满所有空位。
    const auto last = std::find_if(runs.begin(), runs.end(), [&](const Run &run)
    {
        return run.id == last_;
    });
    if (last != runs.end())
    {
        std::rotate(runs.begin(), last + 1, runs.end());
        std::stable_sort(runs.begin(), runs.end(), [](const Run &a, const Run &b)
        {
            return a.priority > b.priority;
        });
    }
    QList<Run> refill;
    for (const auto &run : std::as_const(runs))
    {
        if ((!busy.contains(run.id) && busy.size() >= taskLimit) || requests_.contains(run.id) || downloadDue_.contains(run.id)
            || run.wake > QDateTime::currentSecsSinceEpoch()
            || !library_.accounts().active(library_.accounts().session(run.uid)))
        {
            continue;
        }
        if (run.phase == "discover")
        {
            const auto request = tasks.next(run);
            if (!request.url.isEmpty())
            {
                qint64 due = 0;
                if (!tasks.reserveRequest(request.work.isEmpty() ? request.pid : QString(), &due))
                {
                    if (due)
                    {
                        downloadDue_.insert(run.id, due);
                    }
                    continue;
                }
                refreshLast_ = false;
                requests_.insert(run.id, request);
                busy.insert(run.id);
                last_ = run.id;
                emit requestReady(request);
            }
            else if (request.pid.isEmpty())
            {
                report(run);
                emit changed();
            }
        }
        else if (run.phase == "queue" && jobs_.size() < fileLimit && start(run))
        {
            busy.insert(run.id);
            refill.append(run);
        }
    }
    // 每轮先给其他任务一次机会。还有空位时，优先并行核验已有原图和断点，缺失时仍需申请联网名额。
    while (!refill.isEmpty() && jobs_.size() < fileLimit)
    {
        auto run = refill.takeFirst();
        if (start(run, true))
        {
            refill.append(std::move(run));
        }
    }
    if (foregroundFirst)
    {
        refreshLibrary();
    }
}

bool Engine::start(const Run &run, bool preferLocal)
{
    auto &db = library_.database();
    Job job;
    {
        // 派发后其他线程可能立即写入，先结束读快照再确认目录或启动工作线程。
        Query rows(db, R"(
            SELECT id,pid,page,digest FROM task_page INDEXED BY queued_page
            WHERE run=? AND state='queued' AND wake<=? ORDER BY id)",
            run.id, QDateTime::currentSecsSinceEpoch());
        while (rows.next())
        {
            job.pid = rows.text(1);
            job.page = int(rows.number(2));
            if (std::any_of(jobs_.cbegin(), jobs_.cend(), [&](const Job &other)
                {
                    return other.pid == job.pid && other.page == job.page;
                }))
            {
                continue;
            }
            if (preferLocal && rows.text(3).isEmpty() && !Query(db, R"(
                SELECT 1 FROM work w JOIN original o ON o.work_id=w.id
                WHERE w.site='pixiv' AND w.external_id=? AND o.page_no=?)", job.pid, job.page).next())
            {
                return false;
            }
            job.id = rows.number();
            break;
        }
    }
    if (job.id)
    {
        // 命令行、恢复的计划和热度重评也必须经过首次目录确认。
        if (tasks.needsConfirmation(run))
        {
            Transaction tx(db);
            Query(db, "UPDATE task_page SET state='preview' WHERE run=? AND state='queued'", run.id).next();
            Query(db, "UPDATE task_run SET phase='preview',message='请确认归档目录和命名模板' WHERE id=?", run.id).next();
            tx.commit();
            emit changed();
            return false;
        }
        const auto session = library_.accounts().session(workerFor(run.uid, run.options, job.pid));
        if (!library_.accounts().active(session))
        {
            return false;
        }
        job.run = run;
        job.database = library_.databasePath();
        if (const auto *settings = library_.settings())
        {
            if (!settings->values().value("cache").toObject().value("temporary").toString().trimmed().isEmpty())
            {
                job.scratch = settings->path("cache", "temporary", QString());
            }
        }
        job.global = globalProxy;
        job.source = pixivProxy;
        sessions_.insert(job.id, session);
        jobs_.insert(job.id, job);
        balance();
        auto *watcher = new QFutureWatcher<Network::Result>(this);
        connect(watcher, &QFutureWatcher<Network::Result>::finished, this, [this, watcher, job]()
        {
            watcher->deleteLater();
            finishedBytes_ += job.budget->bytes.load();
            jobs_.remove(job.id);
            sessions_.remove(job.id);
            try
            {
                finish(job, watcher->result());
                // 合并同时完成的通知，下一次事件循环就补位，避免每页额外等待一次轮询。
                if (!stopped_)
                {
                    refillTimer_.start(0);
                }
                emit changed();
            }
            catch (const std::exception &e)
            {
                emit problem(QString::fromUtf8(e.what()));
            }
        });
        watcher->setFuture(QtConcurrent::run(&pool_, archive, job, transfer));
        return true;
    }
    if (preferLocal || std::any_of(jobs_.cbegin(), jobs_.cend(), [&](const Job &other)
        {
            return other.run.id == run.id;
        }))
    {
        return false;
    }
    if (!Query(db, "SELECT 1 FROM task_page WHERE run=? AND state='queued'", run.id).next())
    {
        Query(db, "UPDATE task_run SET phase='done' WHERE id=? AND phase='queue'", run.id).next();
        if (sqlite3_changes(db.handle()))
        {
            report(run);
        }
        emit changed();
    }
    return false;
}

void Engine::finish(const Job &job, const Network::Result &result)
{
    using Network::Result;
    if (result.state == Result::Deferred)
    {
        // 等待时释放线程，保持原队列顺序，不消耗重试次数。重启后从库中重新核算。
        downloadDue_.insert(job.run.id, result.resumeAt);
        return;
    }
    // 没有取得名额的任务仍应优先于上一轮已执行的同级任务。
    last_ = job.run.id;
    Query(library_.database(), "UPDATE task_page SET received=received+? WHERE id=?",
        job.budget->bytes.load(), job.id).next();
    if (result.state == Result::Stopped || result.state == Result::Success)
    {
        return;
    }
    auto &db = library_.database();
    const bool retry = result.state == Result::Transient;
    Query attempts(db, "SELECT attempts FROM task_page WHERE id=?", job.id);
    attempts.next();
    const int count = int(attempts.number());
    attempts.next();
    const bool failed = result.state == Result::Failed || result.state == Result::Restart || (retry && count >= 3);
    if (result.state == Result::Limited)
    {
        tasks.throttle(result.seconds);
    }
    const auto delay = retry ? 2 << qMin(count, 3) : result.seconds;
    Query(db, "UPDATE task_page SET state=?,message=?,wake=?,attempts=attempts+? WHERE id=? AND state='queued'",
        QString(failed ? "failed" : "queued"), result.message, QDateTime::currentSecsSinceEpoch() + delay,
        retry, job.id).next();
}
