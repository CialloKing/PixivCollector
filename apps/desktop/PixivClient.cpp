#include "PixivClient.h"
#include "accounts/OAuth.h"
#include "accounts/Profiles.h"
#include "network/Transfer.h"
#include "providers/Pixiv.h"
#include "providers/PixivApp.h"

#include <QJsonDocument>
#include <QNetworkReply>

PixivClient::PixivClient(Engine &engine, Accounts &accounts, QWidget *parent)
    : QObject(parent), engine_(engine), accounts_(accounts), host_(parent)
{
    connect(&engine, &Engine::requestReady, this, &PixivClient::send);
    inspectionDelay_.setSingleShot(true);
    connect(&inspectionDelay_, &QTimer::timeout, this, &PixivClient::tryInspection);
    auto *check = new QTimer(this);
    connect(check, &QTimer::timeout, this, [this]()
    {
        for (const auto &id : channels_.keys())
        {
            const auto &channel = channels_[id];
            if (!accounts_.active(channel.request.session))
            {
                finish(id, QJsonObject(), 401);
            }
        }
    });
    check->start(500);
}

void PixivClient::finish(const QString &id, const QJsonObject &data, int status, int delay)
{
    if (!channels_.contains(id))
    {
        return;
    }
    auto &channel = channels_[id];
    const bool pending = channel.pending;
    const auto request = channel.request;
    channel.pending = false;
    if (!channel.view)
    {
        auto *timer = channel.timer;
        const auto reply = channel.reply;
        channels_.remove(id);
        timer->stop();
        timer->deleteLater();
        if (reply)
        {
            reply->disconnect(timer);
            if (!reply->isFinished())
            {
                reply->abort();
            }
            reply->deleteLater();
        }
    }
    else if (status == 200)
    {
        // 全库低速刷新间隔较长，保留已核验的页面，避免每次请求都重新访问首页。
        channel.timer->start(request.run.id < 0 ? 150000 : 20000);
    }
    else
    {
        channel.timer->stop();
        channel.view->disconnect(this);
        channel.view->deleteLater();
        channels_.remove(id);
    }
    if (pending && !request.run.id)
    {
        if (status == 429)
        {
            engine_.tasks.throttle(delay > 0 ? delay : 60);
        }
        emit inspected(request, data, accounts_.active(request.session) ? status : 401);
    }
    else if (pending)
    {
        engine_.receive(request, data, status, delay);
    }
}

void PixivClient::inspect(const QString &uid, const QString &pid)
{
    if (channels_.value("inspect").pending)
    {
        stopInspection();
    }
    // 运行编号从 1 开始。检查窗口借用独立的零号通道，不创建下载任务。
    Request request;
    request.session = accounts_.session(uid);
    request.pid = pid;
    QJsonObject options;
    options.insert("query", pid);
    request.url = Pixiv::request("作品", uid, options, 0);
    inspection_ = request;
    tryInspection();
}

void PixivClient::tryInspection()
{
    const auto request = inspection_;
    if (!accounts_.active(request.session) || engine_.tasks.limited())
    {
        emit inspected(request, QJsonObject(), accounts_.active(request.session) ? 429 : 401);
        return;
    }
    // 手工检查同样读取详情。等待共享间隔时保留原会话，关闭窗口即取消。
    if (!engine_.tasks.reserveRequest())
    {
        inspectionDelay_.start(250);
        return;
    }
    send(request);
}

void PixivClient::stopInspection()
{
    inspectionDelay_.stop();
    inspection_ = Request();
    if (channels_.contains("inspect"))
    {
        channels_["inspect"].pending = false;
        finish("inspect", QJsonObject(), 408);
    }
}

void PixivClient::execute(const QString &id)
{
    const auto &channel = channels_[id];
    const auto &request = channel.request;
    if (!request.addBookmark)
    {
        channel.view->read(request.url, request.session.uid);
        return;
    }
    try
    {
        if (engine_.tasks.canBookmark(request))
        {
            channel.view->bookmark(request.session.uid, request.pid, request.run.options.value("private").toBool(true));
            return;
        }
    }
    catch (const std::exception &e)
    {
        emit engine_.problem(QString::fromUtf8(e.what()));
    }
    finish(id, QJsonObject(), 0);
}

void PixivClient::sendOAuth(const QString &id, bool retry)
{
    const auto channel = channels_.value(id);
    auto *auth = accounts_.oauth(channel.request.session);
    if (!auth)
    {
        finish(id, QJsonObject(), 401);
        return;
    }
    auto *timer = channel.timer;
    const bool reserve = retry || !auth->hasAccess();
    auth->ensureAccess(timer, [this, id, timer, retry, reserve](int status, int delay)
    {
        if (channels_.value(id).timer != timer)
        {
            return;
        }
        if (status != 200)
        {
            finish(id, QJsonObject(), status, delay);
            return;
        }
        dispatchOAuth(id, retry, reserve);
    });
}

void PixivClient::dispatchOAuth(const QString &id, bool retry, bool reserve)
{
    const auto channel = channels_.value(id);
    const auto &request = channel.request;
    auto *auth = accounts_.oauth(request.session);
    if (!auth)
    {
        finish(id, QJsonObject(), 401);
        return;
    }
    auto *timer = channel.timer;
    try
    {
        if (engine_.tasks.limited())
        {
            finish(id, QJsonObject(), 408);
            return;
        }
        // 刷新可能唤醒多个任务，重新按全局时钟排队，避免它们同时发出。
        if (reserve && !engine_.tasks.reserveRequest())
        {
            QTimer::singleShot(250, timer, [this, id, timer, retry]()
            {
                if (channels_.value(id).timer == timer)
                {
                    dispatchOAuth(id, retry, true);
                }
            });
            return;
        }
        if ((request.addBookmark && !engine_.tasks.canBookmark(request))
            || (request.run.id > 0 && !engine_.tasks.current(request.session, request.run.id, "discover", request.pid)))
        {
            finish(id, QJsonObject(), 0);
            return;
        }
        const auto call = PixivApp::call(request);
        auto *reply = auth->request(call.url, call.post);
        if (!reply)
        {
            finish(id, QJsonObject(), 401);
            return;
        }
        channels_[id].reply = reply;
        timer->start(35000);
        reply->setReadBufferSize(8388609);
        connect(reply, &QNetworkReply::readyRead, timer, [reply]()
        {
            if (reply->bytesAvailable() > 8388608)
            {
                reply->abort();
            }
        });
        connect(reply, &QNetworkReply::finished, timer, [this, reply, id, retry]()
        {
            if (channels_.value(id).reply == reply)
            {
                receiveOAuth(id, reply, retry);
            }
        });
    }
    catch (const std::exception &)
    {
        finish(id, QJsonObject(), 422);
    }
}

void PixivClient::receiveOAuth(const QString &id, QNetworkReply *reply, bool retry)
{
    const auto request = channels_.value(id).request;
    auto *active = accounts_.oauth(request.session);
    if (!active)
    {
        finish(id, QJsonObject(), 401);
        return;
    }
    const auto http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (http == 401 || (http == 400 && PixivApp::accessRejected(QJsonDocument::fromJson(reply->read(65536)).object())))
    {
        const bool current = active->invalidate(reply->request());
        if (request.addBookmark || retry)
        {
            // 写操作交回调度器重查收藏状态。旧令牌的迟到响应不能让新会话退出。
            finish(id, QJsonObject(), current && retry ? 401 : 408);
            return;
        }
        reply->deleteLater();
        channels_[id].reply = nullptr;
        channels_[id].timer->start(45000);
        sendOAuth(id, true);
        return;
    }
    if (http != 200 || reply->error() != QNetworkReply::NoError)
    {
        finish(id, QJsonObject(), http == 200 ? 408 : http,
            http == 429 ? Network::retryAfter(reply->rawHeader("Retry-After")) : 0);
        return;
    }
    const auto json = QJsonDocument::fromJson(reply->readAll());
    if (!json.isObject())
    {
        finish(id, QJsonObject(), 422);
        return;
    }
    try
    {
        finish(id, PixivApp::response(request, json.object()), 200);
    }
    catch (const std::exception &)
    {
        finish(id, QJsonObject(), 422);
    }
}

void PixivClient::send(const Request &request)
{
    const auto id = request.run.id ? QString::number(request.run.id) + "/" + request.session.uid : QString("inspect");
    if (channels_.contains(id) && (channels_[id].request.session.generation != request.session.generation
        || channels_[id].request.session.uid != request.session.uid))
    {
        finish(id, QJsonObject(), 401);
    }
    auto &channel = channels_[id];
    channel.request = request;
    channel.pending = true;
    if (channel.view)
    {
        channel.timer->start(35000);
        execute(id);
        return;
    }
    const bool oauth = accounts_.oauth(request.session);
    auto *view = oauth ? nullptr : new LoginView(host_);
    channel.view = view;
    channel.timer = new QTimer(view ? static_cast<QObject *>(view) : this);
    channel.timer->setSingleShot(true);
    connect(channel.timer, &QTimer::timeout, this, [this, id]()
    {
        finish(id, QJsonObject(), 408);
    });
    channel.timer->start(45000);
    if (!accounts_.active(request.session))
    {
        finish(id, QJsonObject(), 401);
        return;
    }
    if (oauth)
    {
        sendOAuth(id);
        return;
    }
    view->hide();
    connect(view, &LoginView::failed, this, [this, id](const QString &message)
    {
        finish(id, QJsonObject(), message.contains("过期") ? 401 : 408);
    });
    connect(view, &LoginView::identity, this, [this, id, request](const QString &uid)
    {
        if (uid != request.session.uid || !accounts_.active(request.session))
        {
            finish(id, QJsonObject(), 401);
            return;
        }
        execute(id);
    }, Qt::SingleShotConnection);
    connect(view, &LoginView::response, this, [this, id](const QJsonObject &data, int status, int delay)
    {
        finish(id, data, status, delay);
    });
    for (const auto &account : accounts_.list())
    {
        if (account.uid == request.session.uid)
        {
            const auto folder = Profiles().folder(account.profile);
            if (folder.isEmpty())
            {
                finish(id, QJsonObject(), 401);
                return;
            }
            view->start(folder, LoginView::Restore);
            return;
        }
    }
    finish(id, QJsonObject(), 401);
}
