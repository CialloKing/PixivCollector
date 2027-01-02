#pragma once

#include <QString>

struct Account;

struct OAuthGrant
{
    // 公开 client_id 只标识注册项，不能作为客户端认证凭据。
    static constexpr auto androidId = "MOBrBDS8blbauoSck0ZfDbtuzpyT";

    QString clientId;
    QString refreshToken;
    QString clientSecret;

    bool valid(bool requireRefresh = true) const;
};

class Profiles
{
public:
    Profiles();
    explicit Profiles(const QString &directory);

    QString folder(const QString &profile) const;
    bool remembered(const Account &account) const;
    bool remember(const Account &account) const;
    OAuthGrant grant(const Account &account) const;
    bool remember(const Account &account, const OAuthGrant &grant) const;
    bool forget(const QString &profile) const;

private:
    QByteArray load(const Account &account) const;
    bool save(const Account &account, const QByteArray &bytes) const;
    QString root_;
};
