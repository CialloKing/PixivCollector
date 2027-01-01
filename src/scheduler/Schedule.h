#pragma once

#include <QJsonObject>
#include <QTimeZone>

struct Appointment
{
    qint64 nominal = 0;
    qint64 due = 0;
};

struct TimeWindow
{
    bool whole = false;
    int early = 0;
    int late = 0;

    static constexpr int limit = 365 * 86400;
    static TimeWindow read(const QJsonValue &value);
    QJsonObject json() const;
    bool operator==(const TimeWindow &) const = default;
    qint64 pick(qint64 nominal, qint64 first, qint64 last) const;
    Appointment interval(qint64 after, qint64 seconds, qint64 previous = 0) const;
};

struct Schedule
{
    QString trigger = "手动";
    QString expression;
    QByteArray zone = QTimeZone::systemTimeZoneId();
    TimeWindow window;

    static Schedule read(const QJsonObject &obj);
    QJsonObject json() const;

    // 返回严格晚于 after 的 UTC 秒。手动和启动由事件驱动。
    qint64 next(qint64 after, qint64 anchor = 0) const;
    Appointment reserve(qint64 after, qint64 previous = 0) const;
    Appointment monthly(qint64 after, qint64 previous = 0) const;
};
