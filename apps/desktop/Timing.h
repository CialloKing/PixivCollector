#pragma once

#include "scheduler/Tasks.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QSpinBox>
#include <QTimeEdit>

class QFormLayout;

class WindowField final : public QWidget
{
public:
    explicit WindowField(const TimeWindow &window);
    void scope(const QString &trigger);
    TimeWindow value() const;
    bool whole() const;
    QComboBox mode;

private:
    QSpinBox early, late;
    QComboBox unit;
    bool startup = false;
};

namespace DownloadForms
{
class Timing
{
public:
    Timing(QFormLayout *form, const Schedule &schedule, bool monthly, bool rounds = false);
    Schedule value() const;
    void apply(Plan &plan) const;

private:
    QComboBox trigger, zone, weekday;
    QTimeEdit time;
    QSpinBox interval, day;
    QLineEdit cron;
    QCheckBox full;
    WindowField window;
};
}
