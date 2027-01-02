#pragma once

#include <QNetworkProxy>
#include <QUrl>
#include <atomic>
#include <functional>

namespace Network
{
struct Budget
{
    std::atomic<bool> stop = false;
    std::atomic<qint64> bytes = 0;
    std::atomic<qint64> bytesPerSecond = 0;
};

struct Result
{
    enum State
    {
        Success, Stopped, Deferred, Transient, Offline, Storage, Limited, Failed, Restart
    };
    State state = Success;
    QString message;
    int seconds = 0;
    qint64 resumeAt = 0;
    QString sha256;
};

QNetworkProxy proxyFor(const QUrl &url, const QNetworkProxy &global, const QNetworkProxy &overrideProxy);
int retryAfter(const QByteArray &header);
Result fetch(const QUrl &url, const QString &path, const QNetworkProxy &proxy, Budget &budget,
             const QByteArray &etag, const std::function<void(const QByteArray &)> &checkpoint);
}
