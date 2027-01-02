#include "OAuth.h"
#include "library/Recognition.h"
#include "network/Transfer.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>

namespace
{
QNetworkRequest secure(const QUrl &url)
{
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setTransferTimeout(25000);
    request.setRawHeader("User-Agent", "PixivCollector/1.0");
    request.setRawHeader("Accept", "application/json");
    return request;
}

QNetworkReply *send(QNetworkAccessManager *network, const QNetworkRequest &request, const QByteArray &post)
{
    network->setProxy(Network::proxyFor(request.url(), QNetworkProxy(), QNetworkProxy()));
    if (post.isEmpty())
    {
        return network->get(request);
    }
    auto form = request;
    form.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
    return network->post(form, post);
}
}

OAuth *OAuth::create(Accounts &accounts, const Verification &login, const Profiles &profiles, QObject *parent,
    QNetworkAccessManager *network)
{
    // 登录成功会转移对象所有权，不能在调用方栈上构造。
    return new OAuth(accounts, login, profiles, parent, network);
}

OAuth::OAuth(Accounts &accounts, const Verification &login, const Profiles &profiles, QObject *parent,
    QNetworkAccessManager *network)
    : QObject(parent), accounts_(accounts), login_(login), profiles_(profiles),
      network_(network ? network : new QNetworkAccessManager(this))
{
}

void OAuth::login(const OAuthGrant &grant, const OAuthCode &code)
{
    if (!grant.valid(code.code.isEmpty()) || (!code.code.isEmpty() && (code.verifier.isEmpty() || code.redirect.isEmpty())))
    {
        fail("授权参数无效，请检查客户端配置。");
        return;
    }
    grant_ = grant;
    exchange(code);
}

void OAuth::exchange(const OAuthCode &code)
{
    QByteArray body;
    // 表单中的加号必须编码，否则服务器会把它当作空格。
    const auto add = [&](const char *name, const QString &value)
    {
        if (!body.isEmpty())
        {
            body += '&';
        }
        body += name;
        body += '=';
        body += QUrl::toPercentEncoding(value);
    };
    add("client_id", grant_.clientId);
    add("get_secure_url", "1");
    add("include_policy", "true");
    if (!grant_.clientSecret.isEmpty())
    {
        add("client_secret", grant_.clientSecret);
    }
    if (code.code.isEmpty())
    {
        add("grant_type", "refresh_token");
        add("refresh_token", grant_.refreshToken);
    }
    else
    {
        add("grant_type", "authorization_code");
        add("code", code.code);
        add("code_verifier", code.verifier);
        add("redirect_uri", code.redirect);
    }
    auto *reply = send(network_, secure(QUrl("https://oauth.secure.pixiv.net/auth/token")), body);
    refreshing_ = reply;
    reply->setReadBufferSize(65537);
    connect(reply, &QNetworkReply::readyRead, reply, [reply]()
    {
        if (reply->bytesAvailable() > 65536)
        {
            reply->abort();
        }
    });
    QTimer::singleShot(30000, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::finished, this, [this, reply]()
    {
        reply->deleteLater();
        received(reply);
    });
}

void OAuth::fail(const QString &reason, int status, int delay)
{
    if (account_.uid.isEmpty())
    {
        accounts_.cancel(login_);
        emit finished(QString(), reason);
    }
    else
    {
        emit refreshed(status, delay);
    }
}

void OAuth::received(QNetworkReply *reply)
{
    refreshing_ = nullptr;
    const auto http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (http == 429)
    {
        fail("授权请求受限，请稍后再试。", 429, Network::retryAfter(reply->rawHeader("Retry-After")));
        return;
    }
    if (http != 200 || reply->error() != QNetworkReply::NoError)
    {
        // 不回显响应、错误地址或服务器提供的描述，避免包含授权材料。
        if (http == 400 || http == 401)
        {
            const auto error = QJsonDocument::fromJson(reply->readAll()).object().value("error").toString();
            if (error == "invalid_client" || error == "unauthorized_client")
            {
                fail("Pixiv 未接受此客户端。请核对自己的客户端配置或改用网页登录。");
                return;
            }
            if (error == "invalid_grant")
            {
                fail(grant_.refreshToken.isEmpty() ? "授权码已失效或回调地址不符，请重新授权或改用网页登录。"
                                                   : "刷新授权已失效，请重新登录。");
                return;
            }
        }
        const bool transient = !http || http >= 500 || http == 408 || http == 200;
        fail(transient ? "暂时无法连接 Pixiv 授权服务，请稍后重试。"
            : "Pixiv 拒绝了授权，请核对客户端配置或重新授权。", transient ? 408 : 401);
        return;
    }
    auto data = QJsonDocument::fromJson(reply->readAll()).object();
    if (data.value("response").isObject())
    {
        data = data.value("response").toObject();
    }
    const auto user = data.value("user").toObject();
    // 条款确认只能由用户在 Pixiv 完成，不能把待确认的授权交给后台任务。
    if (user.value("require_policy_agreement").toBool())
    {
        fail("Pixiv 要求确认使用条款。请在 Pixiv 网页中查看并处理后重新登录。");
        return;
    }
    const auto uid = user.value("id").toVariant().toString();
    const auto type = data.value("token_type").toString();
    const auto lifetime = data.value("expires_in").toInt();
    const auto token = data.value("access_token").toString();
    auto renewed = grant_;
    if (data.contains("refresh_token"))
    {
        renewed.refreshToken = data.value("refresh_token").toString();
    }
    static const QRegularExpression bearer(R"(\A[A-Za-z0-9._~+/-]{1,4096}=*\z)");
    if (!validPid(uid) || (!account_.uid.isEmpty() && uid != account_.uid)
        || !renewed.valid() || type.compare("bearer", Qt::CaseInsensitive) != 0
        || lifetime < 1 || !bearer.match(token).hasMatch())
    {
        fail("授权响应缺少有效凭据或身份不符，请重新登录。");
        return;
    }
    if (!account_.uid.isEmpty())
    {
        const auto session = accounts_.session(uid);
        if (session.generation != login_.attempt || accounts_.oauth(session) != this)
        {
            return;
        }
        if (grant_.refreshToken != renewed.refreshToken && !profiles_.remember(account_, renewed))
        {
            fail("无法更新本机授权，请重新登录。");
            return;
        }
    }
    grant_ = renewed;
    access_ = token.toLatin1();
    expires_ = QDateTime::currentSecsSinceEpoch() + lifetime - qMin(60, lifetime / 5);
    if (!account_.uid.isEmpty())
    {
        emit refreshed(200, 0);
        return;
    }

    // 首次验证前归登录窗口所有。只有 UID 和验证代次都通过才交给账号管理器。
    setParent(nullptr);
    std::shared_ptr<OAuth> self(this, [](OAuth *auth)
    {
        // 退出可能发生在网络回调栈中。立即断开刷新，稍后再销毁网络管理器。
        if (auth->refreshing_)
        {
            auth->refreshing_->disconnect(auth);
            auth->refreshing_->abort();
        }
        auth->deleteLater();
    });
    try
    {
        account_ = accounts_.verify(login_, uid, user.value("name").toString(), self);
    }
    catch (const std::exception &e)
    {
        fail(QString::fromUtf8(e.what()));
        return;
    }
    const bool saved = profiles_.remember(account_, grant_);
    emit finished(uid, saved ? "已通过 OAuth 验证 " + account_.label() + "。"
        : "已登录，但无法保存本机授权。下次启动需重新登录。");
}

bool OAuth::hasAccess() const
{
    return expires_ > QDateTime::currentSecsSinceEpoch();
}

void OAuth::ensureAccess(QObject *context, std::function<void(int, int)> ready)
{
    if (hasAccess())
    {
        ready(200, 0);
        return;
    }
    // 同账号的检查、同步和下载共用一次刷新，取消的任务不再接收结果。
    connect(this, &OAuth::refreshed, context, std::move(ready), Qt::SingleShotConnection);
    if (!refreshing_)
    {
        exchange(OAuthCode());
    }
}

QNetworkReply *OAuth::request(const QUrl &url, const QByteArray &post)
{
    const auto session = accounts_.session(account_.uid);
    if (session.generation != login_.attempt || accounts_.oauth(session) != this
        || !url.isValid() || url.scheme() != "https" || url.authority() != "app-api.pixiv.net"
        || url.hasFragment() || (!post.isEmpty() && url.path() != "/v2/illust/bookmark/add"))
    {
        return nullptr;
    }
    auto request = secure(url);
    request.setRawHeader("Authorization", "Bearer " + access_);
    return send(network_, request, post);
}

bool OAuth::invalidate(const QNetworkRequest &request)
{
    // 较早请求的迟到拒绝不能让刚换到的令牌再次失效。
    if (request.rawHeader("Authorization") == "Bearer " + access_)
    {
        expires_ = 0;
        return true;
    }
    return false;
}
