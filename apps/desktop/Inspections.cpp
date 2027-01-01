#include "components/Views.h"
#include "ArchiveDialog.h"
#include "Timing.h"
#include "Style.h"
#include "archive/Inspection.h"
#include "scheduler/Tasks.h"

#include <QCheckBox>
#include <QComboBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

QWidget *ArchiveDialog::inspectionPage()
{
    auto *page = new QWidget;
    auto *column = new QVBoxLayout(page);
    inspectionActions_ = new QWidget;
    auto *actions = new QHBoxLayout(inspectionActions_);
    actions->setContentsMargins(0, 0, 0, 0);
    column->addWidget(inspectionActions_);
    Style::action(actions, "增量巡检", [this]()
    {
        inspect(Inspection());
    })->setObjectName("verify");
    Style::action(actions, "完整巡检", [this]()
    {
        Inspection options;
        options.deep = true;
        inspect(options);
    });
    Style::action(actions, "继续所选", [this]()
    {
        Inspection options;
        options.resume = runs_->currentData().toLongLong();
        if (!options.resume)
        {
            throw std::invalid_argument("请选择已暂停的巡检。");
        }
        inspect(options);
    });
    actions->addStretch();
    auto *weekly = new QCheckBox("每周完整巡检");
    weekly->setObjectName("weeklyInspection");
    weekly->setChecked(Tasks(library_).setting("inspect.weekly") == "1");
    actions->addWidget(weekly);
    rate_ = new QSpinBox;
    rate_->setRange(0, 1024 * 1024);
    rate_->setSuffix(" KiB/s");
    rate_->setSpecialValueText("不限速");
    rate_->setValue(Tasks(library_).setting("inspect.rate").toInt());
    actions->addWidget(rate_);
    const auto save = [this, weekly]()
    {
        try
        {
            Tasks tasks(library_);
            tasks.save("inspect.weekly", weekly->isChecked() ? "1" : "0");
            tasks.save("inspect.rate", QString::number(rate_->value()));
        }
        catch (const std::exception &e)
        {
            report(QString::fromUtf8(e.what()));
        }
    };
    connect(weekly, &QCheckBox::toggled, this, [this, save](bool enabled)
    {
        save();
        inspectionDue_->clear();
        if (enabled)
        {
            inspectionClock_.start(60000);
        }
        else
        {
            inspectionClock_.stop();
        }
    });
    connect(rate_, &QSpinBox::editingFinished, this, save);
    auto *timing = new QHBoxLayout;
    column->addLayout(timing);
    timing->addWidget(Style::label("每周巡检时间", Style::Text::Body));
    const auto plan = decode(Tasks(library_).setting("inspect.plan"));
    auto *window = new WindowField(TimeWindow::read(plan.value("window")));
    timing->addWidget(window, 1);
    Style::action(timing, "应用时间", [this, window]()
    {
        Tasks tasks(library_);
        auto state = decode(tasks.setting("inspect.plan"));
        const auto choice = window->value();
        if (TimeWindow::read(state.value("window")) != choice)
        {
            state = QJsonObject();
            state.insert("window", choice.json());
            tasks.save("inspect.plan", encode(state));
        }
        scheduledCheck();
    })->setObjectName("applyInspectionTime");
    inspectionDue_ = Style::label("", Style::Text::Note);
    column->addWidget(inspectionDue_);
    column->addWidget(Style::label("逐盘检查全部归档目录。完整巡检复算 SHA-256，手动巡检另查孤立文件。继续时沿用原限速。", Style::Text::Note));
    runs_ = new QComboBox;
    column->addWidget(runs_);
    issues_ = new QTreeWidget;
    Style::setupRows(*issues_, QStringList() << "核查结果" << "作品" << "页" << "路径或说明");
    issues_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    column->addWidget(issues_, 1);
    connect(runs_, &QComboBox::currentIndexChanged, this, &ArchiveDialog::showFindings);
    auto *detail = new QHBoxLayout;
    column->addLayout(detail);
    Style::action(detail, "重试所选", [this]()
    {
        if (busy() || !issues_->currentItem())
        {
            return;
        }
        Inspection options;
        options.deep = true;
        options.retry = issues_->currentItem()->data(0, Qt::UserRole).toLongLong();
        inspect(options);
    });
    Style::action(detail, "补写作品 JSON", [this]()
    {
        auto *item = issues_->currentItem();
        if (busy() || !item || item->data(2, Qt::UserRole) != "json")
        {
            throw std::invalid_argument("请先选择需要补写的档案。");
        }
        repairManifest(library_.database(), item->data(1, Qt::UserRole).toLongLong());
        report("已补写作品档案，可重试该项核实结果。");
        emit indexChanged();
    });
    detail->addWidget(Style::label("历史结果保留。要关联孤立文件，请到图库目录执行增量扫描。", Style::Text::Note));
    return page;
}

void ArchiveDialog::showInspections()
{
    tabs_->setCurrentIndex(1);
    manage();
}

void ArchiveDialog::inspect(Inspection options)
{
    options.rate = rate_->value();
    start(0, "巡检", [path = library_.databasePath(), options](ScanControl &control)
    {
        const auto id = inspectLibrary(path, options, control);
        return QString("巡检 #%1 %2 · 本次检查 %3 项").arg(id)
            .arg(control.pause ? "已暂停" : "已结束").arg(control.processed.load());
    });
}

void ArchiveDialog::scheduledCheck()
{
    // 日常每分钟复查一次，临近预约时精确唤醒，避免秒级窗口被整分钟轮询抹平。
    inspectionClock_.start(60000);
    if (busy())
    {
        return;
    }
    try
    {
        Tasks tasks(library_);
        if (tasks.setting("inspect.weekly") != "1")
        {
            inspectionClock_.stop();
            inspectionDue_->clear();
            return;
        }
        if (Query(library_.database(), "SELECT 1 FROM inspection WHERE manual=0 AND state='paused'").next())
        {
            inspectionDue_->setText("上次定期巡检已暂停，请先继续该次巡检。");
            return;
        }
        Query last(library_.database(), "SELECT id,started FROM inspection WHERE manual=0 ORDER BY id DESC LIMIT 1");
        const bool started = last.next();
        const auto run = started ? last.number() : 0;
        const auto now = QDateTime::currentSecsSinceEpoch();
        auto state = decode(tasks.setting("inspect.plan"));
        // 只在巡检记录实际落盘后推进预约。启动失败、关机或切换页面不重新抽取。
        if (!state.contains("due") || state.value("run").toInteger() != run)
        {
            const auto window = TimeWindow::read(state.value("window"));
            constexpr int week = 7 * 86400;
            Appointment slot;
            if (started || window.whole)
            {
                const auto previous = window == TimeWindow() ? 0 : state.value("nominal").toInteger();
                slot = window.interval(started ? last.number(1) : now, week, previous);
            }
            else
            {
                slot.nominal = now;
                slot.due = window.pick(now, now, now + week - 1);
            }
            state.insert("run", run);
            state.insert("nominal", slot.nominal);
            state.insert("due", slot.due);
            tasks.save("inspect.plan", encode(state));
        }
        const auto due = state.value("due").toInteger();
        if (due > now)
        {
            inspectionDue_->setText("下次巡检 " + QDateTime::fromSecsSinceEpoch(due).toString("yyyy-MM-dd HH:mm:ss"));
            inspectionClock_.start(int(qBound(1LL, due * 1000 - QDateTime::currentMSecsSinceEpoch(), 60000LL)));
        }
        else
        {
            inspectionDue_->setText("定期巡检进行中");
            Inspection options;
            options.deep = true;
            options.manual = false;
            inspect(options);
        }
    }
    catch (const std::exception &e)
    {
        report(QString::fromUtf8(e.what()));
    }
}

void ArchiveDialog::history()
{
    const QSignalBlocker blocker(runs_);
    runs_->clear();
    Query rows(library_.database(), R"(
        SELECT id,started,deep,manual,state,(SELECT count(*) FROM inspection_item
            WHERE run=inspection.id AND status NOT IN ('','ok'))
        FROM inspection ORDER BY id DESC)");
    while (rows.next())
    {
        runs_->addItem(QString("#%1    %2    %3%4    %5    待核实 %6 项").arg(rows.number())
            .arg(QDateTime::fromSecsSinceEpoch(rows.number(1)).toString("yyyy-MM-dd HH:mm:ss"),
                rows.number(3) ? "手动" : "定期", rows.number(2) ? "完整" : "增量",
                rows.text(4) == "paused" ? "已暂停" : rows.text(4) == "running" ? "执行中" : "已完成")
            .arg(rows.number(5)), rows.number());
    }
    showFindings();
}

void ArchiveDialog::showFindings()
{
    issues_->clear();
    try
    {
        const auto items = findings(library_.database(), runs_->currentData().toLongLong());
        for (const auto &value : items)
        {
            const auto row = value.toObject();
            auto *item = new QTreeWidgetItem(issues_);
            item->setText(0, row["status"].toString());
            item->setText(1, row["pid"].toString());
            item->setText(2, row["page"].toInt() < 0 ? QString() : QString::number(row["page"].toInt()));
            item->setText(3, row["detail"].toString());
            item->setToolTip(3, item->text(3));
            item->setData(0, Qt::UserRole, row["id"].toInteger());
            item->setData(1, Qt::UserRole, row["work"].toInteger());
            item->setData(2, Qt::UserRole, row["kind"].toString());
        }
    }
    catch (const std::exception &e)
    {
        report(QString::fromUtf8(e.what()));
    }
}
