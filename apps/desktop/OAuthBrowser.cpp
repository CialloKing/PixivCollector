#include "OAuthBrowser.h"

#include <QCryptographicHash>
#include <QNetworkProxy>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>

namespace
{
QString base64Url(const QByteArray &data)
{
    return QString::fromLatin1(data.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QString nonce()
{
    quint32 bytes[8];
    QRandomGenerator::system()->fillRange(bytes);
    return base64Url(QByteArray(reinterpret_cast<const char *>(bytes), sizeof(bytes)));
}
}

QUrl OAuthBrowser::start(const QString &clientId, quint16 port)
{
    setProxy(QNetworkProxy::NoProxy);
    if (clientId.isEmpty() || !listen(QHostAddress::LocalHost, port))
    {
        return QUrl();
    }
    // 每次授权单独生成 state 和 PKCE 验证串，不注册全局协议，也不接收其他应用的回调。
    state_ = nonce();
    code_.verifier = nonce();
    code_.redirect = QString("http://127.0.0.1:%1/oauth/callback").arg(serverPort());
    const auto challenge = QCryptographicHash::hash(code_.verifier.toLatin1(), QCryptographicHash::Sha256);
    QUrl url("https://app-api.pixiv.net/web/v1/login");
    QUrlQuery query;
    query.addQueryItem("client", clientId == OAuthGrant::androidId ? QString("pixiv-android")
        : qEnvironmentVariable("PIXIVCOLLECTOR_OAUTH_CLIENT", clientId));
    query.addQueryItem("client_id", clientId);
    query.addQueryItem("response_type", "code");
    query.addQueryItem("redirect_uri", code_.redirect);
    query.addQueryItem("code_challenge_method", "S256");
    query.addQueryItem("code_challenge", base64Url(challenge));
    query.addQueryItem("state", state_);
    url.setQuery(query);
    connect(this, &QTcpServer::newConnection, this, [this]()
    {
        while (auto *socket = nextPendingConnection())
        {
            socket->setReadBufferSize(16384);
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(5000, socket, &QTcpSocket::abort);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket]()
            {
                handle(socket);
            });
        }
    });
    return url;
}

void OAuthBrowser::handle(QTcpSocket *socket)
{
    const auto bytes = socket->peek(16384);
    const auto end = bytes.indexOf("\r\n\r\n");
    if (end < 0)
    {
        return;
    }
    const auto lines = bytes.first(end).split('\n');
    const auto request = lines.first().trimmed().split(' ');
    const auto path = request.value(1);
    const auto uri = QUrl::fromEncoded(path, QUrl::StrictMode);
    const QUrlQuery query(uri);
    const auto codes = query.allQueryItemValues("code", QUrl::FullyDecoded);
    const auto errors = query.allQueryItemValues("error");
    const auto states = query.allQueryItemValues("state");
    QList<QByteArray> hosts;
    for (const auto &line : lines)
    {
        if (line.toLower().startsWith("host:"))
        {
            hosts << line.mid(5).trimmed();
        }
    }
    const bool ok = isListening() && socket->peerAddress().isLoopback() && request.size() == 3
        && request.first() == "GET" && request.last().startsWith("HTTP/1.")
        && hosts.size() == 1 && hosts.first() == "127.0.0.1:" + QByteArray::number(serverPort())
        && path.startsWith("/oauth/callback?") && uri.isValid() && !uri.hasFragment()
        && states.size() == 1 && states.first() == state_
        && ((errors.size() == 1 && codes.isEmpty())
            || (errors.isEmpty() && codes.size() == 1 && !codes.first().isEmpty() && codes.first().size() <= 4096));
    socket->readAll();
    socket->write(ok ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 400 Bad Request\r\n");
    socket->write("Connection: close\r\nContent-Type: text/plain; charset=utf-8\r\n"
        "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\n\r\n");
    socket->write(ok ? "请返回 PixivCollector 查看登录结果。" : "请求无效。");
    socket->disconnectFromHost();
    if (ok)
    {
        close();
        code_.code = codes.value(0);
        emit completed(code_);
    }
}
