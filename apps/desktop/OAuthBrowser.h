#pragma once

#include "accounts/OAuth.h"

#include <QTcpServer>

class OAuthBrowser final : public QTcpServer
{
    Q_OBJECT
public:
    using QTcpServer::QTcpServer;
    QUrl start(const QString &clientId, quint16 port = 0);

signals:
    void completed(const OAuthCode &result);

private:
    void handle(QTcpSocket *socket);
    OAuthCode code_;
    QString state_;
};
