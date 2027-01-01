#include "Tasks.h"
#include "providers/Pixiv.h"
#include "library/Recognition.h"

#include <cmath>

void Tasks::configureRefresh(QJsonObject config)
{
    const auto speed = config.value("speed").toDouble(2);
    if (!std::isfinite(speed) || speed < 0.1 || speed > 12)
    {
        throw std::invalid_argument("请设置每分钟更新 0.1 至 12 件作品。");
    }
    if (config.value("enabled").toBool())
    {
        auto accounts = config.value("workers").toArray();
        accounts.append(config.value("uid"));
        for (const auto &account : accounts)
        {
            if (!validPid(account.toString())
                || !Query(db_, "SELECT 1 FROM account WHERE uid=?", account.toString()).next())
            {
                throw std::invalid_argument("请选择已登记的更新账号。");
            }
        }
    }
    config.insert("generation", QUuid::createUuid().toString(QUuid::Id128));
    save("refresh.config", encode(config));
}

qint64 Tasks::refreshInterval(double speed)
{
    const auto interval = qint64(std::ceil(60000.0 / qBound(0.1, speed, 12.0)));
    return qMax(interval, qint64(qBound(1, networkValue("requestInterval", 3), 3600)) * 1000);
}

Request Tasks::nextRefresh()
{
    Request request;
    const auto config = decode(setting("refresh.config"));
    if (!config.value("enabled").toBool() || limited() || setting("pauseAll") == "1")
    {
        return request;
    }
    auto state = decode(setting("refresh.progress"));
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (now < state.value("last").toInteger() + refreshInterval(config.value("speed").toDouble(2))
        || now < state.value("retry").toInteger())
    {
        return request;
    }

    // 每轮只记起止主键。新入库作品下一轮加入，多页作品只发一次详情请求。
    auto cursor = state.value("cursor").toInteger();
    auto end = state.value("end").toInteger();
    if (cursor >= end || !Query(db_, "SELECT 1 FROM refresh_work WHERE id>? AND id<=? LIMIT 1",
        cursor, end).next())
    {
        Query bounds(db_, "SELECT max(id),count(*) FROM refresh_work");
        bounds.next();
        end = bounds.number();
        if (!end)
        {
            return request;
        }
        cursor = 0;
        state.insert("round", state.value("round").toInteger() + 1);
        state.insert("total", bounds.number(1));
        state.insert("cursor", cursor);
        state.insert("end", end);
        state.insert("processed", 0);
        state.insert("failed", 0);
    }
    Query row(db_, "SELECT id,external_id FROM refresh_work WHERE id>? AND id<=? ORDER BY id LIMIT 1",
        cursor, end);
    if (!row.next())
    {
        return request;
    }
    const auto pid = row.text(1);
    const auto uid = workerFor(config.value("uid").toString(), config, pid);
    request.session = library_.accounts().session(uid);
    if (!library_.accounts().active(request.session))
    {
        if (state.value("uid") != uid || state.value("message") != "等待重新登录")
        {
            state.insert("pid", pid);
            state.insert("uid", uid);
            state.insert("message", "等待重新登录");
            save("refresh.progress", encode(state));
        }
        return request;
    }
    if (!reserve(false))
    {
        return request;
    }
    request.run.id = -1; // 复用网络通道，不为每件作品生成永久任务历史。
    request.run.entry = "全库更新";
    request.run.uid = uid;
    request.run.options = config;
    request.run.options.insert("query", pid);
    request.run.options.insert("workId", row.number());
    request.run.options.insert("started", now);
    request.pid = pid;
    request.url = Pixiv::request("作品", uid, request.run.options, 0);
    state.insert("last", now);
    state.insert("pid", pid);
    state.insert("uid", uid);
    state.insert("message", "等待详情");
    save("refresh.progress", encode(state));
    return request;
}

void Tasks::receiveRefresh(const Request &request, const QJsonObject &data, int status)
{
    const auto config = decode(setting("refresh.config"));
    const auto &options = request.run.options;
    auto state = decode(setting("refresh.progress"));
    if (!config.value("enabled").toBool() || config.value("generation") != options.value("generation")
        || state.value("last") != options.value("started") || state.value("pid") != request.pid
        || state.value("cursor").toInteger() >= options.value("workId").toInteger()
        || state.value("uid") != request.session.uid || !library_.accounts().active(request.session)
        || setting("pauseAll") == "1")
    {
        return;
    }
    if (status == 401)
    {
        library_.accounts().expire(request.session);
        state.insert("message", "等待重新登录");
        save("refresh.progress", encode(state));
        return;
    }
    if (!status || status == 408 || status >= 500)
    {
        state.insert("retry", QDateTime::currentMSecsSinceEpoch() + 60000);
        state.insert("message", "网络或站点暂不可用，稍后重试");
        save("refresh.progress", encode(state));
        return;
    }

    const auto work = options.value("workId").toInteger();
    QString error;
    QJsonObject detail;
    if (status == 200)
    {
        try
        {
            detail = Pixiv::detail(request.pid, data);
        }
        catch (const std::exception &e)
        {
            error = QString::fromUtf8(e.what());
        }
    }
    else
    {
        error = QString("HTTP %1，保留原资料").arg(status);
    }
    Transaction tx(db_);
    if (!Query(db_, "SELECT 1 FROM refresh_work WHERE id=? AND external_id=?", work, request.pid).next())
    {
        error = "作品归属已变更";
    }
    if (error.isEmpty())
    {
        try
        {
            recordDetail(request, work, detail);
        }
        catch (const std::invalid_argument &e)
        {
            error = QString::fromUtf8(e.what());
        }
    }
    state.insert("cursor", work);
    state.insert("processed", state.value("processed").toInteger() + 1);
    state.insert("failed", state.value("failed").toInteger() + int(!error.isEmpty()));
    state.insert("message", error.isEmpty() ? QString("已更新") : error);
    state.remove("retry");
    save("refresh.progress", encode(state));
    tx.commit();
}
