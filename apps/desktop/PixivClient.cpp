#include "PixivClient.h"
#include "accounts/Profiles.h"
#include "providers/Pixiv.h"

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
    if (status == 200)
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
    auto *view = new LoginView(host_);
    view->hide();
    channel.view = view;
    channel.timer = new QTimer(view);
    channel.timer->setSingleShot(true);
    connect(channel.timer, &QTimer::timeout, this, [this, id]()
    {
        finish(id, QJsonObject(), 408);
    });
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
    channel.timer->start(45000);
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
