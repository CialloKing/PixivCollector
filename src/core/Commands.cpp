#include "Commands.h"
#include "archive/Inspection.h"
#include "download/Input.h"
#include "library/Animation.h"
#include <QCoreApplication>
#include <QDir>
#include <QFutureWatcher>
#include <QLocalSocket>
#include <QPointer>
#include <QRegularExpression>
#include <QtConcurrentRun>

QString Commands::endpoint(const QString &database)
{
    const auto key = canonicalDatabase(database).toCaseFolded();
    return "PixivCollector-ipc-" + Ugoira::hash(key.toUtf8());
}

QJsonObject Commands::reply(int code, const QString &message)
{
    QJsonObject response;
    response.insert("schemaVersion", 1);
    response.insert("code", code);
    response.insert("items", QJsonArray());
    response.insert("message", message);
    QJsonArray errors;
    if (code && !message.isEmpty())
    {
        errors.append(message);
    }
    response.insert("errors", errors);
    return response;
}

Commands::Commands(Library &library, Engine &engine, QObject *parent)
    : QObject(parent), library_(library), engine_(engine)
{
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&server_, &QLocalServer::newConnection, this, [this]()
    {
        while (auto *socket = server_.nextPendingConnection())
        {
            socket->setReadBufferSize(65537);
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            const auto read = [this, socket]()
            {
                if (socket->property("received").toBool())
                {
                    return;
                }
                if (socket->bytesAvailable() > 65536)
                {
                    socket->abort();
                    return;
                }
                if (!socket->canReadLine())
                {
                    return;
                }
                socket->setProperty("received", true);
                const auto request = decode(QString::fromUtf8(socket->readLine()));
                QPointer<QLocalSocket> guard(socket);
                const auto answer = submit(request);
                if (guard)
                {
                    socket->write(encode(answer).toUtf8() + '\n');
                    socket->disconnectFromServer();
                }
            };
            connect(socket, &QLocalSocket::readyRead, socket, read);
            read();
        }
    });
    server_.listen(endpoint(library.databasePath()));
    connect(qApp, &QCoreApplication::aboutToQuit, this, &Commands::interrupt);
}

bool Commands::listening() const
{
    return server_.isListening();
}

void Commands::interrupt()
{
    interrupted_ = true;
    server_.close();
    if (library_.maintenance)
    {
        library_.maintenance->pause = true;
    }
}

QJsonObject Commands::submit(const QJsonObject &request)
{
    const auto id = request.value("requestId").toString();
    const auto name = request.value("command").toString();
    static const QRegularExpression token(R"(\A[a-zA-Z0-9_.-]{1,100}\z)");
    if (request.value("schemaVersion") != 1 || !token.match(id).hasMatch()
        || request.value("library") != server_.serverName())
    {
        return reply(2, "协议、图库或请求编号不符。");
    }
    auto &db = library_.database();
    auto result = reply(1);
    const bool log = name != "task list";
    bool claimed = false;
    try
    {
        if (log)
        {
            const auto digest = Ugoira::hash(encode(request).toUtf8());
            Query old(db, "SELECT digest,result FROM command_log WHERE request=?", id);
            if (old.next())
            {
                if (old.text() != digest)
                {
                    return reply(2, "该请求编号已用于不同参数。");
                }
                if (!old.text(1).isEmpty())
                {
                    return decode(old.text(1));
                }
                auto pending = reply(3, "已受理或上次中断，请查看原操作进度。");
                pending.insert("requestId", id);
                return pending;
            }
            // 先占用请求号，进程异常退出后也不能自动重放可能已提交的操作。
            Query(db, "INSERT INTO command_log(request,digest,started) VALUES(?,?,?)",
                id, digest, QDateTime::currentSecsSinceEpoch()).next();
            claimed = true;
        }
        result = execute(request);
    }
    catch (const std::invalid_argument &e)
    {
        result = reply(2, QString::fromUtf8(e.what()));
    }
    catch (const std::exception &e)
    {
        result = reply(1, QString::fromUtf8(e.what()));
    }
    result.insert("command", name);
    result.insert("requestId", id);
    if (claimed)
    {
        try
        {
            Query(db, "UPDATE command_log SET result=? WHERE request=?", encode(result), id).next();
        }
        catch (const std::exception &e)
        {
            return reply(1, "操作可能已完成，记录结果失败。" + QString::fromUtf8(e.what()));
        }
        emit updated();
    }
    return result;
}

QJsonObject Commands::execute(const QJsonObject &request)
{
    const auto name = request.value("command").toString();
    if (name == "work update")
    {
        const auto id = request.value("id").toInteger();
        const auto revision = request.value("if_revision").toInteger(-1);
        if (id <= 0 || revision < 0 || (!request.contains("rating") && !request.contains("favorite"))
            || (request.contains("rating") && request.value("rating").toInt(-1) < 0)
            || (request.contains("favorite") && !request.value("favorite").isBool()))
        {
            return reply(2, "请提供作品编号、修订号和要更新的评分或收藏状态。");
        }
        // 在持锁实例内读取并合并，保留未指定的分类、个人标签和笔记。
        auto &db = library_.database();
        Transaction tx(db);
        Query row(db, R"(
            SELECT l.data,l.revision FROM work w LEFT JOIN local_work l ON l.work_id=w.id
            WHERE w.id=? AND (EXISTS(SELECT 1 FROM file_ref WHERE work_id=w.id AND active=1)
                OR EXISTS(SELECT 1 FROM media WHERE work_id=w.id)
                OR (EXISTS(SELECT 1 FROM source_info WHERE work_id=w.id)
                    AND EXISTS(SELECT 1 FROM work_origin WHERE work_id=w.id))))", id);
        if (!row.next())
        {
            return reply(2, "找不到对应的记录。");
        }
        auto marks = Marks::decode(row.text(), row.number(1));
        if (marks.hidden)
        {
            return reply(2, "找不到对应的记录。");
        }
        if (revision != marks.revision)
        {
            return reply(3, "作品已被修改，请重新读取修订号。");
        }
        marks.rating = request.value("rating").toInt(marks.rating);
        marks.favorite = request.value("favorite").toBool(marks.favorite);
        library_.setMarks(id, marks);
        tx.commit();
        auto result = reply(0, "本地标记已更新。");
        result.insert("id", id);
        result.insert("revision", revision + 1);
        return result;
    }
    if (name.startsWith("task "))
    {
        return tasks(request);
    }
    if (name == "archive pause")
    {
        if (!library_.maintenance)
        {
            return reply(3, "没有正在执行的维护任务。");
        }
        library_.maintenance->pause = true;
        return reply(0, "已请求暂停");
    }
    if (name != "library scan" && name != "archive verify")
    {
        return reply(2, "不支持的命令。");
    }
    if (library_.maintenance)
    {
        return reply(3, "当前已有扫描或巡检。");
    }
    qint64 root = 0;
    if (name == "library scan" && request.contains("id"))
    {
        // 受限调用只接受已登记的根编号，不能借扫描注册任意本机目录。
        root = request.value("id").toInteger();
        if (root <= 0 || !Query(library_.database(), "SELECT 1 FROM library_root WHERE id=?", root).next())
        {
            return reply(2, "找不到已登记的图库目录。");
        }
    }
    else if (name == "library scan")
    {
        const auto path = QFileInfo(request.value("root").toString()).canonicalFilePath();
        if (path.isEmpty() || directoryIdentity(path).isEmpty())
        {
            throw std::invalid_argument("请提供可访问的 --root 目录。");
        }
        for (const auto &item : library_.roots())
        {
            if (item.identity == directoryIdentity(path))
            {
                root = item.id;
            }
        }
        if (!root)
        {
            root = library_.addRoot(path);
        }
    }
    ScanControl control;
    const auto database = library_.databasePath();
    QEventLoop wait;
    QTimer timer;
    QFutureWatcher<QJsonObject> watcher;
    connect(&watcher, &QFutureWatcher<QJsonObject>::finished, &wait, &QEventLoop::quit);
    connect(&timer, &QTimer::timeout, &wait, [&]()
    {
        emit progress(QString("已处理 %1 项").arg(control.processed + control.skipped));
    });
    library_.maintenance = &control;
    emit maintenanceChanged(true);
    timer.start(1000);
    watcher.setFuture(QtConcurrent::run([&, root, request, database]()
    {
        try
        {
            if (root)
            {
                const auto scan = scanRoot(database, root, request.value("full").toBool(), control);
                auto result = reply(control.pause ? 5 : scan.failures ? 4 : scan.state == "offline" ? 3 : 0, scan.message);
                result.insert("operationId", root);
                result.insert("processed", control.processed.load());
                result.insert("skipped", control.skipped.load());
                return result;
            }
            Inspection options;
            options.deep = request.value("full").toBool();
            options.resume = request.value("resume").toInteger();
            options.rate = request.value("rate").toInt();
            const auto run = inspectLibrary(database, options, control);
            Database db(database);
            const auto items = findings(db, run);
            auto result = reply(control.pause ? 5 : items.isEmpty() ? 0 : 4,
                control.pause ? "巡检已暂停" : QString("巡检完成，%1 项待核实").arg(items.size()));
            result.insert("operationId", run);
            result.insert("items", items);
            return result;
        }
        catch (const std::invalid_argument &e)
        {
            return reply(2, QString::fromUtf8(e.what()));
        }
        catch (const std::exception &e)
        {
            return reply(1, QString::fromUtf8(e.what()));
        }
    }));
    wait.exec();
    control.pause = true;
    watcher.waitForFinished();
    library_.maintenance = nullptr;
    emit maintenanceChanged(false);
    return watcher.result();
}

QJsonObject Commands::tasks(const QJsonObject &request)
{
    const auto name = request.value("command").toString();
    auto id = request.value("id").toInteger();
    auto &db = library_.database();
    auto &tasks = engine_.tasks;
    if (name == "task list")
    {
        QJsonArray items;
        for (const auto &run : tasks.list())
        {
            Query pages(db, "SELECT count(*),sum(state IN ('stored','reused','archived','skipped')) FROM task_page WHERE run=?", run.id);
            pages.next();
            QJsonObject row;
            row.insert("id", run.id);
            row.insert("state", run.held || run.paused ? "paused" : run.phase);
            row.insert("completed", pages.number(1));
            row.insert("total", pages.number());
            row.insert("entry", run.entry);
            row.insert("uid", run.uid);
            row.insert("message", run.stats);
            items.append(row);
        }
        auto response = reply(0);
        response.insert("items", items);
        return response;
    }
    if (name == "task create")
    {
        const auto uid = request.value("uid").toString();
        if (!Query(db, "SELECT 1 FROM account WHERE uid=?", uid).next())
        {
            return reply(3, "请先在桌面端添加该账号。");
        }
        Query root(db, "SELECT id FROM library_root WHERE writable=1");
        const auto target = root.next() ? root.number() : 0;
        root.next();
        QJsonObject options;
        options.insert("input", parseInput(request.value("input").toString()).pages);
        QJsonObject overrides;
        const QStringList keys =
        {
            "rate", "priority", "mode", "sidecar", "description", "pattern", "embedTimeline", "ugoiraFormats"
        };
        for (const auto &key : keys)
        {
            overrides.insert(key, request.value(key));
        }
        id = tasks.create("作品", uid, target, options, overrides);
    }
    if (id <= 0 || !Query(db, "SELECT 1 FROM task_run WHERE id=?", id).next())
    {
        return reply(2, "任务不存在。");
    }
    if (name == "task pause" || name == "task resume" || name == "task cancel")
    {
        tasks.control(id, name == "task pause" ? "暂停" : name == "task cancel" ? "取消" : "继续");
    }
    else if (name != "task run" && name != "task create")
    {
        return reply(2, "未知任务命令。");
    }
    emit engine_.changed();
    const auto report = [&](int code, const QString &message)
    {
        auto result = reply(code, message);
        result.insert("operationId", id);
        return result;
    };
    if (name == "task pause" || name == "task cancel")
    {
        return report(0, "任务状态已更新");
    }
    engine_.selectRun(id);
    while (!interrupted_)
    {
        for (const auto &run : tasks.list())
        {
            if (run.id != id)
            {
                continue;
            }
            if (run.phase == "done")
            {
                const bool errors = run.complete < 0 || Query(db, R"(
                    SELECT 1 FROM task_page WHERE run=? AND state IN ('failed','repair')
                    UNION ALL SELECT 1 FROM discovery WHERE run=? AND state='failed')", id, id).next();
                const bool any = Query(db, "SELECT 1 FROM task_page WHERE run=? AND state IN ('stored','reused','archived')", id).next();
                return report(errors ? (any ? 4 : 1) : 0, run.stats);
            }
            if (run.phase == "cancelled")
            {
                return report(5, "任务已取消");
            }
            if (run.phase == "preview" || run.paused || run.held)
            {
                return report(3, run.phase == "preview" ? "请在下载管理确认预览。" : "任务或计划已暂停。");
            }
            if (!library_.accounts().active(library_.accounts().session(run.uid)))
            {
                return report(3, "需在桌面端登录或核验绑定账号，任务已保留。");
            }
            if (!engine_.standalone())
            {
                return report(0, "桌面端已接管任务。");
            }
            for (const auto &worker : run.options.value("workers").toArray())
            {
                if (!library_.accounts().active(library_.accounts().session(worker.toString())))
                {
                    return report(3, "请在桌面端核验分工账号，任务已保留。");
                }
            }
        }
        QEventLoop loop;
        QTimer::singleShot(250, &loop, &QEventLoop::quit);
        loop.exec();
        if (QCoreApplication::closingDown())
        {
            break;
        }
    }
    return report(5, "已中断，进度保留。");
}
