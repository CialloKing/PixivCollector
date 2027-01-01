#include "Timing.h"

#include <QFormLayout>

WindowField::WindowField(const TimeWindow &window)
{
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    mode.setObjectName("randomMode");
    mode.addItems(QStringList() << "固定时间" << "自定义范围" << "周期内随机");
    mode.setCurrentIndex(window.whole ? 2 : window.early || window.late ? 1 : 0);
    mode.setToolTip("每个周期只抽取一次。自定义范围以原定时间为准，超出相邻周期的部分自动截短。");
    early.setObjectName("randomEarly");
    early.setPrefix("提前 ");
    late.setObjectName("randomLate");
    late.setPrefix("延后 ");
    // 长达一年的秒数会撑宽整个表单。常用值直接显示，特别长的数字在输入框内滚动。
    const auto width = qMax(120, early.fontMetrics().horizontalAdvance("提前 0000") + 50);
    early.setFixedWidth(width);
    late.setFixedWidth(width);
    unit.setObjectName("randomUnit");
    unit.addItem("秒", 1);
    unit.addItem("分钟", 60);
    unit.addItem("小时", 3600);
    unit.addItem("天", 86400);
    row->addWidget(&mode);
    row->addWidget(&early);
    row->addWidget(&late);
    row->addWidget(&unit);
    row->addStretch();
    if (window.early || window.late)
    {
        // 只有两端都能整除时才换单位，避免编辑备注时丢失秒数。
        for (int i = unit.count() - 1; i >= 0; --i)
        {
            const auto scale = unit.itemData(i).toInt();
            if (window.early % scale == 0 && window.late % scale == 0)
            {
                unit.setCurrentIndex(i);
                break;
            }
        }
    }
    const auto limits = [this]()
    {
        early.setMaximum(TimeWindow::limit / unit.currentData().toInt());
        late.setMaximum(early.maximum());
    };
    connect(&unit, &QComboBox::currentIndexChanged, this, limits);
    limits();
    early.setValue(window.early / unit.currentData().toInt());
    late.setValue(window.late / unit.currentData().toInt());
    const auto update = [this]()
    {
        const bool custom = mode.currentIndex() == 1;
        early.setVisible(custom && !startup);
        late.setVisible(custom);
        unit.setVisible(custom);
    };
    connect(&mode, &QComboBox::currentIndexChanged, this, update);
    update();
}

void WindowField::scope(const QString &trigger)
{
    startup = trigger == "启动";
    if (startup && mode.count() > 2)
    {
        if (whole())
        {
            const QSignalBlocker block(&mode);
            mode.setCurrentIndex(0);
        }
        mode.removeItem(2);
    }
    else if (!startup)
    {
        if (mode.count() < 3)
        {
            mode.addItem("周期内随机");
        }
        mode.setItemText(2, trigger.startsWith("每") || trigger == "手动" ? "当天随机" : "周期内随机");
    }
    early.setVisible(mode.currentIndex() == 1 && !startup);
}

bool WindowField::whole() const
{
    return mode.currentIndex() == 2;
}

TimeWindow WindowField::value() const
{
    TimeWindow result;
    result.whole = whole();
    if (mode.currentIndex() == 1)
    {
        result.early = startup ? 0 : early.value() * unit.currentData().toInt();
        result.late = late.value() * unit.currentData().toInt();
        if (!result.early && !result.late)
        {
            throw std::invalid_argument("请设置非零的随机范围，或选择固定时间。");
        }
    }
    return result;
}

namespace DownloadForms
{
Timing::Timing(QFormLayout *form, const Schedule &schedule, bool monthly, bool rounds)
    : window(schedule.window)
{
    trigger.setObjectName("trigger");
    if (rounds)
    {
        trigger.addItem("持续");
    }
    else
    {
        trigger.addItems(QStringList() << "手动" << "启动");
    }
    trigger.addItems(QStringList() << "间隔" << "每日" << "每周" << "每月" << "Cron");
    trigger.setCurrentText(rounds && schedule.trigger == "手动" ? "持续" : schedule.trigger);
    zone.setEditable(true);
    zone.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    for (const auto &name : QTimeZone::availableTimeZoneIds())
    {
        zone.addItem(QString::fromUtf8(name));
    }
    zone.setCurrentText(QString::fromUtf8(schedule.zone));
    auto *row = new QHBoxLayout;
    row->addWidget(&trigger);
    row->addWidget(&interval);
    row->addWidget(&weekday);
    row->addWidget(&day);
    row->addWidget(&time);
    row->addWidget(&cron, 1);
    row->addStretch();
    form->addRow(rounds ? "每轮启动" : "触发", row);
    interval.setRange(1, 525600);
    interval.setSuffix(" 分钟");
    interval.setValue(schedule.trigger == "间隔" ? schedule.expression.toInt() : 60);
    weekday.addItems(QStringList() << "周一" << "周二" << "周三" << "周四" << "周五" << "周六" << "周日");
    day.setRange(1, 31);
    day.setSuffix(" 日");
    day.setToolTip("本月没有该日期时跳过");
    time.setDisplayFormat("HH:mm");
    time.setTime(QTime(9, 0));
    cron.setPlaceholderText("分 时 日 月 星期");
    cron.setMinimumWidth(180);
    cron.setText(schedule.trigger == "Cron" ? schedule.expression : "0 9 * * 1-5");
    const auto fields = schedule.expression.split(' ');
    if (fields.size() == 5 && schedule.trigger != "Cron")
    {
        time.setTime(QTime(fields[1].toInt(), fields[0].toInt()));
        day.setValue(fields[2].toInt());
        weekday.setCurrentIndex(qMax(0, fields[4].toInt() - 1));
    }
    form->addRow("计划时区", &zone);
    form->addRow("执行时间", &window);
    full.setText("每月额外完整核对一次");
    full.setChecked(monthly);
    if (!rounds)
    {
        form->addRow(&full);
    }
    const auto update = [this, form]()
    {
        const auto mode = trigger.currentText();
        window.scope(mode);
        form->setRowVisible(&window, mode != "持续" && (mode != "手动" || full.isChecked()));
        form->setRowVisible(&zone, mode != "持续");
        interval.setVisible(mode == "间隔");
        weekday.setVisible(mode == "每周");
        day.setVisible(mode == "每月");
        time.setVisible(mode.startsWith("每") && !window.whole());
        cron.setVisible(mode == "Cron");
    };
    QObject::connect(&trigger, &QComboBox::currentIndexChanged, &trigger, update);
    QObject::connect(&full, &QCheckBox::toggled, &trigger, update);
    QObject::connect(&window.mode, &QComboBox::currentIndexChanged, &trigger, update);
    update();
}

Schedule Timing::value() const
{
    Schedule s;
    s.trigger = trigger.currentText();
    s.zone = zone.currentText().trimmed().toUtf8();
    if (s.trigger != "持续" && (s.trigger != "手动" || full.isChecked()))
    {
        s.window = window.value();
    }
    if (s.trigger.startsWith("每"))
    {
        s.expression = QString("%1 %2 %3 * %4").arg(time.time().minute()).arg(time.time().hour())
            .arg(s.trigger == "每月" ? QString::number(day.value()) : "*",
                s.trigger == "每周" ? QString::number(weekday.currentIndex() + 1) : "*");
    }
    else if (s.trigger == "间隔")
    {
        s.expression = QString::number(interval.value());
    }
    else if (s.trigger == "Cron")
    {
        s.expression = cron.text().simplified();
    }
    return s;
}

void Timing::apply(Plan &plan) const
{
    plan.schedule = value();
    plan.monthly = full.isChecked();
}
}
