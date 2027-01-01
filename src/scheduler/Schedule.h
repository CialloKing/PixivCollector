#pragma once

#include <QTimeZone>

struct Schedule
{
    QString trigger = "手动";
    QString expression;
    QByteArray zone = QTimeZone::systemTimeZoneId();

    // 返回严格晚于 after 的 UTC 秒。手动和启动由事件驱动。
    qint64 next(qint64 after, qint64 anchor = 0) const;
};
