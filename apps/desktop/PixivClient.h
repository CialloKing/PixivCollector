#pragma once

#include "scheduler/Engine.h"
#include "LoginView.h"
#include <QPointer>

class QNetworkReply;

// 按任务和执行账号隔离请求。空闲、退出账号或切换会话代次即释放。
class PixivClient final : public QObject
{
    Q_OBJECT
public:
    PixivClient(Engine &engine, Accounts &accounts, QWidget *parent);
    void inspect(const QString &uid, const QString &pid);
    void stopInspection();

signals:
    void inspected(const Request &request, const QJsonObject &data, int status);

private:
    void send(const Request &request);
    void execute(const QString &id);
    void sendOAuth(const QString &id, bool retry = false);
    void dispatchOAuth(const QString &id, bool retry, bool reserve);
    void receiveOAuth(const QString &id, QNetworkReply *reply, bool retry);
    void tryInspection();
    void finish(const QString &id, const QJsonObject &data, int status, int delay = 0);

    struct Channel
    {
        QPointer<LoginView> view;
        QPointer<QNetworkReply> reply;
        Request request;
        QTimer *timer = nullptr;
        bool pending = false;
    };

    QTimer inspectionDelay_;
    Request inspection_;
    QHash<QString, Channel> channels_;
    Engine &engine_;
    Accounts &accounts_;
    QWidget *host_;
};
