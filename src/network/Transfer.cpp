#include "Transfer.h"
#include "library/Library.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTimer>
#include <qt_windows.h>

namespace Network
{
QNetworkProxy proxyFor(const QUrl &url, const QNetworkProxy &global, const QNetworkProxy &overrideProxy)
{
    const auto proxy = overrideProxy.type() == QNetworkProxy::DefaultProxy ? global : overrideProxy;
    if (proxy.type() == QNetworkProxy::DefaultProxy)
    {
        return QNetworkProxyFactory::systemProxyForQuery(QNetworkProxyQuery(url)).value(0, QNetworkProxy::NoProxy);
    }
    return proxy;
}

int retryAfter(const QByteArray &header)
{
    const auto value = QString::fromLatin1(header);
    bool numeric = false;
    auto delay = value.toLongLong(&numeric);
    if (!numeric)
    {
        const auto until = QDateTime::fromString(value, Qt::RFC2822Date);
        delay = until.isValid() ? QDateTime::currentDateTimeUtc().secsTo(until) : 60;
    }
    return int(qBound(1LL, delay, qint64(INT_MAX)));
}

namespace
{
Result error(Result::State state, const QString &message, int seconds = 0)
{
    Result result;
    result.state = state;
    result.message = message;
    result.seconds = seconds;
    return result;
}

Result classify(QNetworkReply *reply, int status)
{
    const auto code = reply->error();
    if (status == 429)
    {
        return error(Result::Limited, "来源限流", retryAfter(reply->rawHeader("Retry-After")));
    }
    if (status == 407 || (code >= QNetworkReply::ProxyConnectionRefusedError && code <= QNetworkReply::UnknownProxyError))
    {
        return error(Result::Failed, "代理连接或认证失败");
    }
    if (code == QNetworkReply::SslHandshakeFailedError)
    {
        return error(Result::Failed, "证书或 TLS 校验失败");
    }
    if (code == QNetworkReply::HostNotFoundError || code == QNetworkReply::NetworkSessionFailedError
        || code == QNetworkReply::TemporaryNetworkFailureError)
    {
        return error(Result::Offline, "等待网络恢复", 15);
    }
    if (status == 408 || status >= 500 || code == QNetworkReply::TimeoutError
        || code == QNetworkReply::RemoteHostClosedError || code == QNetworkReply::ConnectionRefusedError)
    {
        return error(Result::Transient, "传输超时或暂时中断");
    }
    return error(Result::Failed, status == 403 ? "无权下载" : status == 404 ? "原图未找到，待核查"
        : QString("原图请求失败（HTTP %1，网络错误 %2）").arg(status).arg(int(code)));
}

bool strong(const QByteArray &tag)
{
    static const QRegularExpression pattern(R"(^"[\x21\x23-\x7e]{1,256}"$)");
    return pattern.match(QString::fromLatin1(tag)).hasMatch();
}

bool rangeMatches(QNetworkReply *reply, qint64 offset, qint64 &total)
{
    static const QRegularExpression range(R"(^bytes (\d+)-(\d+)/(\d+)$)");
    const auto match = range.match(QString::fromLatin1(reply->rawHeader("Content-Range")));
    total = match.captured(3).toLongLong();
    const auto length = reply->header(QNetworkRequest::ContentLengthHeader);
    return match.hasMatch() && total > offset && match.captured(1).toLongLong() == offset
        && match.captured(2).toLongLong() == total - 1 && (!length.isValid() || length.toLongLong() == total - offset);
}

bool singleFile(const QString &path)
{
    const auto handle = CreateFileW(QDir::toNativeSeparators(path).toStdWString().c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info;
    const bool ok = GetFileInformationByHandle(handle, &info) && info.nNumberOfLinks == 1
        && !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
    CloseHandle(handle);
    return ok;
}

Result attempt(const QUrl &url, const QString &path, const QNetworkProxy &proxy, Budget &budget,
               const QByteArray &etag, const std::function<void(const QByteArray &)> &checkpoint)
{
    QFile file(path);
    const auto offset = strong(etag) ? file.size() : 0;
    QNetworkAccessManager manager;
    manager.setProxy(proxy);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("Referer", "https://www.pixiv.net/");
    request.setRawHeader("Accept-Encoding", "identity");
    if (offset > 0)
    {
        request.setRawHeader("Range", "bytes=" + QByteArray::number(offset) + "-");
        request.setRawHeader("If-Range", etag);
    }
    auto *reply = manager.get(request);
    QByteArray buffer(128 * 1024, Qt::Uninitialized);
    reply->setReadBufferSize(buffer.size());
    QCryptographicHash digest(QCryptographicHash::Sha256);
    QEventLoop loop;
    QTimer timer;
    QElapsedTimer last, elapsed;
    elapsed.start();
    last.start();
    Result result;
    qint64 total = -1;
    double available = 0;
    const auto pump = [&]()
    {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (budget.stop)
        {
            return error(Result::Stopped, "已停止");
        }
        if (last.elapsed() > 30000 && !reply->bytesAvailable())
        {
            return error(Result::Transient, "传输超时");
        }
        if (!file.isOpen() && (reply->bytesAvailable() || reply->isFinished()))
        {
            const auto tag = reply->rawHeader("ETag");
            if ((status == 206 && (!offset || etag != tag || !rangeMatches(reply, offset, total)))
                || (offset && status == 416))
            {
                return error(Result::Restart, "版次或区间变化");
            }
            if (status != 200 && status != 206)
            {
                return classify(reply, status);
            }
            if (status == 200 && reply->hasRawHeader("Content-Length"))
            {
                total = reply->rawHeader("Content-Length").toLongLong();
            }
            if (file.exists() && !singleFile(path))
            {
                return error(Result::Failed, "临时文件不是独立的普通文件");
            }
            // 先截断旧内容再登记新验证器，崩溃时不能拿新版本的依据续写旧字节。
            const auto mode = file.exists() ? QIODevice::ExistingOnly : QIODevice::NewOnly;
            if (!file.open(QIODevice::WriteOnly | mode | (status == 206 ? QIODevice::Append : QIODevice::Truncate))
                || (status == 206 && file.size() != offset))
            {
                return error(Result::Storage, "临时文件不可写，等待存储", 30);
            }
            checkpoint(strong(tag) ? tag : QByteArray());
        }
        const auto rate = budget.bytesPerSecond.load();
        // readyRead 可能在同一毫秒内触发多次。不限速期间不积攒额度，方便随时启用上限。
        const auto seconds = elapsed.nsecsElapsed() / 1.0e9;
        elapsed.restart();
        available = rate ? qMin(double(rate), available + rate * seconds) : 0;
        auto remaining = rate ? qMin(reply->bytesAvailable(), qint64(available)) : reply->bytesAvailable();
        while (remaining > 0)
        {
            const auto count = reply->read(buffer.data(), qMin<qint64>(buffer.size(), remaining));
            if (count <= 0)
            {
                break;
            }
            if (file.write(buffer.constData(), count) != count)
            {
                return error(Result::Storage, "空间不足或写入失败", 30);
            }
            // 只有完整响应能给出整份文件的摘要。206 缺少本地前缀，仍由归档端读取全文件。
            if (status == 200)
            {
                digest.addData(QByteArrayView(buffer.constData(), count));
            }
            remaining -= count;
            if (rate)
            {
                available -= count;
            }
            budget.bytes += count;
            last.restart();
        }
        if (reply->isFinished() && !reply->bytesAvailable())
        {
            if (reply->error() != QNetworkReply::NoError)
            {
                return classify(reply, status);
            }
            if (!file.flush())
            {
                return error(Result::Storage, "无法提交临时文件", 30);
            }
            if (total >= 0 && file.size() != total)
            {
                return error(Result::Transient, "响应长度不符");
            }
            loop.quit();
        }
        return Result();
    };
    const auto drain = [&]()
    {
        try
        {
            result = pump();
        }
        catch (const std::exception &e)
        {
            result = error(Result::Failed, QString::fromUtf8(e.what()));
        }
        if (result.state != Result::Success)
        {
            reply->abort();
            loop.quit();
        }
    };
    // 数据到达即可写盘，定时器只负责补充限速额度以及检查停止和超时。
    QObject::connect(reply, &QNetworkReply::readyRead, &loop, drain, Qt::QueuedConnection);
    QObject::connect(reply, &QNetworkReply::finished, &loop, drain, Qt::QueuedConnection);
    QObject::connect(&timer, &QTimer::timeout, &loop, drain);
    timer.start(10);
    loop.exec();
    if (result.state == Result::Success && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200)
    {
        result.sha256 = QString::fromLatin1(digest.result().toHex());
    }
    return result;
}
}

Result fetch(const QUrl &url, const QString &path, const QNetworkProxy &proxy, Budget &budget,
             const QByteArray &etag, const std::function<void(const QByteArray &)> &checkpoint)
{
    auto result = attempt(url, path, proxy, budget, etag, checkpoint);
    if (result.state == Result::Restart && !budget.stop)
    {
        result = attempt(url, path, proxy, budget, QByteArray(), checkpoint);
    }
    return result;
}
}
