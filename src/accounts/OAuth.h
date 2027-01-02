#pragma once

#include "Accounts.h"
#include "Profiles.h"

#include <QNetworkAccessManager>
#include <QPointer>
#include <functional>

// 仅在本次授权中使用，浏览器回调结束后销毁。
struct OAuthCode
{
    QString code;
    QString verifier;
    QString redirect;
};

class OAuth final : public QObject
{
    Q_OBJECT
public:
    static OAuth *create(Accounts &accounts, const Verification &login, const Profiles &profiles, QObject *parent,
        QNetworkAccessManager *network = nullptr);

    void login(const OAuthGrant &grant, const OAuthCode &code = OAuthCode());
    bool hasAccess() const;
    void ensureAccess(QObject *context, std::function<void(int, int)> ready);
    QNetworkReply *request(const QUrl &url, const QByteArray &post);
    bool invalidate(const QNetworkRequest &request);

signals:
    void finished(const QString &uid, const QString &message);
    void refreshed(int status, int delay);

private:
    OAuth(Accounts &accounts, const Verification &login, const Profiles &profiles, QObject *parent,
        QNetworkAccessManager *network);
    void exchange(const OAuthCode &code);
    void received(QNetworkReply *reply);
    void fail(const QString &reason, int status = 401, int delay = 0);

    Accounts &accounts_;
    Verification login_;
    Profiles profiles_;
    Account account_;
    OAuthGrant grant_;
    QNetworkAccessManager *network_;
    QByteArray access_;
    qint64 expires_ = 0;
    QPointer<QNetworkReply> refreshing_;
};
