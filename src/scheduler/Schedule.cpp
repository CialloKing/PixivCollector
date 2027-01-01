#include "Schedule.h"

#include <QDateTime>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <stdexcept>

namespace
{
int intervalSeconds(const QString &expression)
{
    const auto minutes = expression.toInt();
    if (minutes < 1 || minutes > 525600)
    {
        throw std::invalid_argument("间隔应为 1 至 525600 分钟。");
    }
    return minutes * 60;
}

QList<int> values(const QString &field, int low, int high)
{
    static const QRegularExpression syntax(R"(^(\*|[0-9]+)(?:-([0-9]+))?(?:/([0-9]+))?$)");
    QList<int> result;
    for (const auto &item : field.split(','))
    {
        const auto m = syntax.match(item);
        const bool star = m.captured(1) == "*";
        const int first = star ? low : m.captured(1).toInt();
        const int last = m.hasCaptured(2) ? m.captured(2).toInt() : star || m.hasCaptured(3) ? high : first;
        const int step = m.hasCaptured(3) ? m.captured(3).toInt() : 1;
        if (!m.hasMatch() || (star && m.hasCaptured(2)) || first < low || last > high
            || first > last || step < 1 || step > high - low + 1)
        {
            throw std::invalid_argument("请检查 Cron 字段、范围和步长。");
        }
        for (int i = first; i <= last; i += step)
        {
            if (!result.contains(i))
            {
                result << i;
            }
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}
}

TimeWindow TimeWindow::read(const QJsonValue &value)
{
    const auto obj = value.toObject();
    TimeWindow result;
    result.whole = obj.value("whole").toBool();
    if (!result.whole)
    {
        result.early = qBound(0, obj.value("early").toInt(), limit);
        result.late = qBound(0, obj.value("late").toInt(), limit);
    }
    return result;
}

QJsonObject TimeWindow::json() const
{
    QJsonObject obj;
    if (whole)
    {
        obj.insert("whole", true);
    }
    else if (early || late)
    {
        obj.insert("early", early);
        obj.insert("late", late);
    }
    return obj;
}

qint64 TimeWindow::pick(qint64 nominal, qint64 first, qint64 last) const
{
    if (!whole)
    {
        first = qMax(first, nominal - early);
        last = qMin(last, nominal + late);
    }
    if (first >= last)
    {
        return first;
    }
    return first + QRandomGenerator::global()->bounded(last - first + 1);
}

Appointment TimeWindow::interval(qint64 after, qint64 seconds, qint64 previous) const
{
    // 提前执行也要跨过本次基准。休眠错过多轮时直接定位到当前周期。
    auto start = previous ? previous + qMax<qint64>(0, after - previous) / seconds * seconds : after;
    if (whole && after + 1 >= start + seconds)
    {
        start += seconds;
    }
    Appointment result;
    result.nominal = start + seconds;
    // 整段随机采用左闭右开区间，边界那一秒只属于下一轮。
    result.due = whole ? pick(result.nominal, qMax(after + 1, start), result.nominal - 1)
        : pick(result.nominal, qMax(after, start) + 1, result.nominal + seconds - 1);
    return result;
}

Schedule Schedule::read(const QJsonObject &obj)
{
    Schedule result;
    result.trigger = obj.value("trigger").toString("手动");
    result.expression = obj.value("expression").toString();
    result.zone = obj.value("zone").toString(QString::fromUtf8(result.zone)).toUtf8();
    result.window = TimeWindow::read(obj.value("timeWindow"));
    return result;
}

QJsonObject Schedule::json() const
{
    QJsonObject result;
    result.insert("trigger", trigger);
    result.insert("expression", expression);
    result.insert("zone", QString::fromUtf8(zone));
    result.insert("timeWindow", window.json());
    return result;
}

qint64 Schedule::next(qint64 after, qint64 anchor) const
{
    const QTimeZone timeZone(zone);
    if (!timeZone.isValid())
    {
        throw std::invalid_argument("计划时区无效。");
    }
    if (trigger == "手动" || trigger == "启动")
    {
        return 0;
    }
    if (trigger == "间隔")
    {
        return TimeWindow().interval(after, intervalSeconds(expression), anchor).nominal;
    }

    const auto parts = expression.simplified().split(' ');
    if (parts.size() != 5)
    {
        throw std::invalid_argument("Cron 需要五个字段，依次为分、时、日、月、星期。");
    }
    const auto minutes = values(parts[0], 0, 59);
    const auto hours = values(parts[1], 0, 23);
    const auto days = values(parts[2], 1, 31);
    const auto months = values(parts[3], 1, 12);
    const auto weekdays = values(parts[4], 0, 7);
    const bool either = !parts[2].startsWith('*') && !parts[4].startsWith('*');
    const auto start = QDateTime::fromSecsSinceEpoch(after, timeZone);
    // 跨越世纪非闰年也能找到下一次 2 月 29 日。不补造不存在的本地时刻。
    const auto end = start.date().addYears(9);
    for (auto date = start.date(); date < end; date = date.addDays(1))
    {
        const bool day = days.contains(date.day());
        const bool week = weekdays.contains(date.dayOfWeek()) || (date.dayOfWeek() == 7 && weekdays.contains(0));
        if (!months.contains(date.month()) || !(either ? day || week : day && week))
        {
            continue;
        }
        for (int hour : hours)
        {
            for (int minute : minutes)
            {
                const QTime time(hour, minute);
                if (date == start.date() && time <= start.time())
                {
                    continue;
                }
                const QDateTime next(date, time, timeZone, QDateTime::TransitionResolution::PreferBefore);
                if (next.isValid() && next.date() == date && next.time() == time && next.toSecsSinceEpoch() > after)
                {
                    return next.toSecsSinceEpoch();
                }
            }
        }
    }
    throw std::invalid_argument("该计划没有可执行的日期。");
}

namespace
{
Appointment onDate(const TimeWindow &window, const QDateTime &date, qint64 after)
{
    // 自然日可能只有 23 小时或长达 25 小时，以当地日期的实际边界抽取。
    Appointment result;
    result.nominal = date.toSecsSinceEpoch();
    result.due = window.pick(result.nominal, qMax(after + 1, date.date().startOfDay(date.timeZone()).toSecsSinceEpoch()),
        date.date().endOfDay(date.timeZone()).toSecsSinceEpoch());
    return result;
}
}

Appointment Schedule::reserve(qint64 after, qint64 previous) const
{
    const QTimeZone tz(zone);
    if (window.whole && trigger.startsWith("每"))
    {
        // 全天随机忽略钟点，用正午查找计划日期，避免夏令时跳过原定钟点。
        Schedule calendar = *this;
        calendar.expression = "0 12 " + expression.simplified().section(' ', 2);
        if (!tz.isValid())
        {
            throw std::invalid_argument("计划时区无效。");
        }
        const auto today = QDateTime::fromSecsSinceEpoch(after, tz).date();
        const auto end = today.endOfDay(tz).toSecsSinceEpoch();
        // 首次设置可用当天剩余时间。跨日补跑已经占用今天，不再安排第二次。
        const auto from = !previous && after < end ? today.startOfDay(tz).toSecsSinceEpoch() - 1 : end;
        return onDate(window, QDateTime::fromSecsSinceEpoch(calendar.next(qMax(from, previous)), tz), after);
    }
    if (trigger == "间隔" && tz.isValid())
    {
        return window.interval(after, intervalSeconds(expression), previous);
    }
    Appointment result;
    result.nominal = next(qMax(after, previous));
    result.due = result.nominal;
    if (result.nominal && (window.whole || window.early || window.late))
    {
        const auto first = window.whole ? result.nominal : qMax(after, previous) + 1;
        result.due = window.pick(result.nominal, first, next(result.nominal) - 1);
    }
    return result;
}

Appointment Schedule::monthly(qint64 after, qint64 previous) const
{
    const bool anchored = previous && window != TimeWindow();
    auto date = QDateTime::fromSecsSinceEpoch(anchored ? previous : after, QTimeZone(zone)).addMonths(1);
    while (date.isValid() && date.toSecsSinceEpoch() <= after)
    {
        date = date.addMonths(1);
    }
    if (window.whole)
    {
        return onDate(window, date, after);
    }
    Appointment result;
    result.nominal = date.toSecsSinceEpoch();
    result.due = window.pick(result.nominal, qMax(after, previous) + 1, date.addMonths(1).toSecsSinceEpoch() - 1);
    return result;
}
