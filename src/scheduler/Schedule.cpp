#include "Schedule.h"

#include <QDateTime>
#include <QRegularExpression>
#include <stdexcept>

namespace
{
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
        const auto minutes = expression.toInt();
        if (minutes < 1 || minutes > 525600)
        {
            throw std::invalid_argument("间隔应为 1 至 525600 分钟。");
        }
        const qint64 step = minutes * 60;
        // 补跑保持原来的节奏，避免休眠时间累积成漂移。
        return after + step - (anchor && anchor <= after ? (after - anchor) % step : 0);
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
