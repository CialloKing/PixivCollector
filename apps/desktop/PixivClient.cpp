#include "PixivClient.h"
#include "accounts/Profiles.h"

PixivClient::PixivClient(Engine &engine, Accounts &accounts, QWidget *parent)
    : QObject(parent), engine_(engine), accounts_(accounts), host_(parent)
{
    connect(&engine, &Engine::requestReady, this, &PixivClient::send);
    auto *check = new QTimer(this);
    connect(check, &QTimer::timeout, this, [this]()
    {
        for (const auto id : channels_.keys())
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

void PixivClient::finish(qint64 id, const QJsonObject &data, int status, int delay)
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
        channel.timer->start(10000);
    }
    else
    {
        channel.timer->stop();
        channel.view->disconnect(this);
        channel.view->deleteLater();
        channels_.remove(id);
    }
    if (pending)
    {
        engine_.receive(request, data, status, delay);
    }
}

void PixivClient::send(const Request &request)
{
    const auto id = request.run.id;
    if (channels_.contains(id) && channels_[id].request.session.generation != request.session.generation)
    {
        finish(id, QJsonObject(), 401);
    }
    auto &channel = channels_[id];
    channel.request = request;
    channel.pending = true;
    if (channel.view)
    {
        channel.timer->start(35000);
        channel.view->read(request.url, request.session.uid);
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
    connect(view, &LoginView::identity, this, [this, id, request, view](const QString &uid)
    {
        if (uid != request.session.uid || !accounts_.active(request.session))
        {
            finish(id, QJsonObject(), 401);
            return;
        }
        view->read(request.url, uid);
    });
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
