#include "components/Feedback.h"
#include "components/Views.h"
#include "DownloadForms.h"
#include "Timing.h"
#include "Style.h"

#include <QDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QSystemTrayIcon>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace
{
QString date(qint64 at, const QTimeZone &zone = QTimeZone::systemTimeZone())
{
    return at ? QDateTime::fromSecsSinceEpoch(at, zone).toString("yyyy-MM-dd HH:mm:ss") : "—";
}

QString period(const Schedule &schedule)
{
    const auto &mode = schedule.trigger;
    if (mode == "间隔")
    {
        return "每 " + schedule.expression + " 分钟";
    }
    if (mode == "Cron")
    {
        return "Cron " + schedule.expression;
    }
    const auto fields = schedule.expression.split(' ');
    if (fields.size() != 5)
    {
        return mode;
    }
    const auto time = schedule.window.whole ? QString("当天随机")
        : QTime(fields[1].toInt(), fields[0].toInt()).toString("HH:mm");
    if (mode == "每周")
    {
        return "每" + QLocale(QLocale::Chinese).dayName(fields[4].toInt(), QLocale::ShortFormat) + " " + time;
    }
    return mode + (mode == "每月" ? " " + fields[2] + " 日 " : " ") + time;
}

QString duration(qint64 milliseconds)
{
    const auto seconds = (milliseconds + 999) / 1000;
    QStringList parts;
    if (seconds >= 86400)
    {
        parts << QString("%1 天").arg(seconds / 86400);
    }
    if (seconds / 3600 % 24)
    {
        parts << QString("%1 小时").arg(seconds / 3600 % 24);
    }
    if (seconds / 60 % 60)
    {
        parts << QString("%1 分钟").arg(seconds / 60 % 60);
    }
    if (seconds % 60 || parts.isEmpty())
    {
        parts << QString("%1 秒").arg(seconds % 60);
    }
    return parts.join(" ");
}

void refreshLibrary(QWidget *parent, Library &library, Engine &engine)
{
    QDialog dialog(parent);
    dialog.setObjectName("libraryRefresh");
    dialog.setWindowTitle("全库资料更新");
    dialog.setMinimumWidth(530);
    auto &tasks = engine.tasks;
    const auto config = decode(tasks.setting("refresh.config"));
    auto *form = new QFormLayout(&dialog);
    QCheckBox enabled("启用全库资料更新");
    enabled.setChecked(config.value("enabled").toBool());
    form->addRow(&enabled);
    QComboBox account;
    for (const auto &item : library.accounts().list())
    {
        account.addItem(item.label(), item.uid);
        if (config.contains("uid") ? config.value("uid") == item.uid : item.selected)
        {
            account.setCurrentIndex(account.count() - 1);
        }
    }
    account.setPlaceholderText("请先添加账号");
    DownloadForms::WorkerField workers(library, account, config);
    auto *accounts = new QHBoxLayout;
    accounts->addWidget(&account, 1);
    accounts->addWidget(&workers);
    form->addRow("执行账号", accounts);
    const auto schedule = Schedule::read(config.value("schedule").toObject());
    DownloadForms::Timing timing(form, schedule, false, true);
    QDoubleSpinBox speed;
    speed.setObjectName("refreshSpeed");
    DownloadForms::configureWorkSpeed(speed, config.value("speed").toDouble(2));
    form->addRow("合计速度", &speed);
    auto *estimate = Style::label("", Style::Text::Heading);
    estimate->setObjectName("refreshEstimate");
    estimate->setWordWrap(true);
    form->addRow(estimate);
    const auto total = [&]()
    {
        Query count(library.database(), "SELECT count(*) FROM refresh_work");
        count.next();
        return count.number();
    }();
    const auto recalculate = [&]()
    {
        const auto interval = tasks.refreshInterval(speed.value());
        estimate->setText(QString("%1 件作品 · 每 %2 秒一件 · 一轮约 %3").arg(total)
            .arg(interval / 1000.0, 0, 'f', 1).arg(duration(total * interval)));
    };
    QObject::connect(&speed, &QDoubleSpinBox::valueChanged, &dialog, recalculate);
    recalculate();
    auto *status = Style::label("", Style::Text::Body);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    form->addRow("当前进度", status);
    const auto update = [&]()
    {
        const auto state = decode(tasks.setting("refresh.progress"));
        QStringList notes;
        if (!config.value("enabled").toBool() || tasks.setting("pauseAll") == "1")
        {
            notes << "已暂停";
        }
        else if (tasks.limited())
        {
            notes << "站点限流，等待至 " + QDateTime::fromSecsSinceEpoch(tasks.setting("pixiv.wait").toLongLong())
                .toString("MM-dd HH:mm:ss");
        }
        else if (state.isEmpty())
        {
            notes << "等待作品或账号验证";
        }
        if (state.contains("roundDue"))
        {
            notes << "下轮预约 " + date(state.value("roundDue").toInteger(), QTimeZone(schedule.zone))
                + " · " + QString::fromUtf8(schedule.zone);
        }
        if (state.contains("round"))
        {
            notes << QString("第 %1 轮 · 已处理 %2 / %3 件 · 异常 %4 件")
                .arg(state.value("round").toInteger()).arg(state.value("processed").toInteger())
                .arg(state.value("total").toInteger()).arg(state.value("failed").toInteger());
            notes << QString("PID %1 · 账号 %2 · %3").arg(state.value("pid").toString(),
                state.value("uid").toString(), state.value("message").toString());
        }
        status->setText(notes.join("\n"));
    };
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &dialog, update);
    timer.start(2000);
    update();
    auto *hint = Style::label("定时只控制每轮启动，上一轮未完成时先续跑。多页只计一件，新作品下轮加入。\n只更新数据库。估算计入全局请求间隔，登录、限流和休眠会延长耗时。", Style::Text::Note);
    hint->setWordWrap(true);
    form->addRow(hint);
    auto *buttons = new QHBoxLayout;
    form->addRow(buttons);
    buttons->addStretch();
    DownloadForms::action(buttons, "取消", [&]()
    {
        dialog.reject();
    });
    DownloadForms::action(buttons, "应用", [&]()
    {
        QJsonObject next;
        next.insert("enabled", enabled.isChecked());
        next.insert("speed", speed.value());
        next.insert("uid", account.currentData().toString());
        const auto plan = timing.value();
        if (plan.trigger != "持续")
        {
            next.insert("schedule", plan.json());
        }
        workers.apply(next);
        tasks.configureRefresh(next);
        engine.schedule();
        dialog.accept();
    }, Style::Button::Primary);
    dialog.exec();
}

void reviews(QWidget *parent, Database &db, Tasks &tasks)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("热度重评");
    dialog.resize(880, 440);
    auto *column = new QVBoxLayout(&dialog);
    column->addWidget(Style::label("按投稿时间计算，本机时间显示。达标后自动下载，过期时点合并一次。", Style::Text::Note));
    auto *timing = new QHBoxLayout;
    column->addLayout(timing);
    timing->addWidget(Style::label("全库重评时间", Style::Text::Body));
    WindowField window(TimeWindow::read(decode(tasks.setting("review.window"))));
    window.mode.setItemText(2, "重评日起 24 小时内随机");
    window.mode.setToolTip("自定义范围限制在重评时间前后各 24 小时以内。应用后调整未到期的重评。");
    timing->addWidget(&window, 1);
    QTreeWidget list;
    list.setObjectName("reviews");
    Style::setupRows(list, QStringList() << "任务 / 账号" << "作品" << "下次重评" << "最近判断");
    list.setColumnWidth(0, 160);
    list.setColumnWidth(1, 110);
    list.setColumnWidth(2, 190);
    column->addWidget(&list);
    const auto reload = [&]()
    {
        list.clear();
        Query rows(db, R"(
            SELECT r.origin,t.uid,r.pid,r.due,r.reason,a.phase,t.phase,p.paused
            FROM reevaluation r JOIN task_run t ON t.id=r.origin LEFT JOIN task_run a ON a.id=r.active
            LEFT JOIN plan_run h ON h.run=t.id LEFT JOIN task_plan p ON p.id=h.plan
            WHERE r.state='waiting' ORDER BY r.due)");
        while (rows.next())
        {
            const auto state = rows.number(7) ? "计划已暂停" : rows.text(6) != "done" ? "等待原任务结束"
                : !rows.text(5).isEmpty() && rows.text(5) != "done" ? "重评中" : date(rows.number(3));
            auto *item = new QTreeWidgetItem(&list, QStringList() << "#" + rows.text() + " / " + rows.text(1)
                << rows.text(2) << state << rows.text(4));
            item->setData(0, Qt::UserRole, rows.number());
            item->setToolTip(3, rows.text(4));
        }
    };
    auto *buttons = new QHBoxLayout;
    column->addLayout(buttons);
    DownloadForms::action(timing, "应用时间", [&]()
    {
        tasks.setReviewWindow(window.value());
        reload();
    });
    DownloadForms::action(buttons, "刷新", reload);
    DownloadForms::action(buttons, "永久排除所选作品", [&]()
    {
        auto *item = list.currentItem();
        if (item && Style::confirm(&dialog, "停止重评",
            "从本任务及其关联计划排除此作品？其他任务和已有文件不受影响。"))
        {
            tasks.exclude(item->data(0, Qt::UserRole).toLongLong(), item->text(1));
            reload();
        }
    });
    buttons->addStretch();
    DownloadForms::action(buttons, "关闭", [&]()
    {
        dialog.accept();
    });
    reload();
    dialog.exec();
}

QString outcome(const Query &row, bool live)
{
    const auto phase = row.text(12);
    if (phase.isEmpty())
    {
        return "尚未运行";
    }
    const auto label = phase == "done" ? (row.number(15) ? "有异常" : "完成")
        : phase == "cancelled" ? "已取消" : row.number(13) ? "运行已暂停"
        : phase == "preview" ? "待确认" : !live ? "等待账号" : phase == "discover" ? "发现中" : "下载中";
    return QString("#%1 %2").arg(row.number(11)).arg(label);
}
}

void DownloadForms::automation(QWidget *parent, Library &library, Engine &engine, bool artists)
{
    QDialog dialog(parent);
    dialog.setObjectName("automation");
    dialog.setWindowTitle(artists ? "画师订阅" : "自动任务");
    dialog.resize(990, 520);
    auto *column = new QVBoxLayout(&dialog);
    auto *top = new QHBoxLayout;
    column->addLayout(top);
    top->addWidget(Style::label(artists ? "画师订阅" : "自动任务", Style::Text::Heading));
    top->addStretch();
    auto &tasks = engine.tasks;
    auto &db = library.database();
    auto *status = Style::label("", Style::Text::Note);
    top->addWidget(status);
    QTreeWidget tree;
    tree.setObjectName("plans");
    tree.setUniformRowHeights(true);
    Style::setupRows(tree, QStringList() << "计划 / 范围" << "账号" << "触发" << "时区" << "下次执行" << "最近运行");
    tree.setColumnWidth(0, 215);
    tree.setColumnWidth(1, 106);
    tree.setColumnWidth(2, 110);
    tree.setColumnWidth(3, 150);
    tree.setColumnWidth(4, 185);
    column->addWidget(&tree, 1);
    auto *detail = Style::label("", Style::Text::Note);
    detail->setTextFormat(Qt::PlainText);
    detail->setWordWrap(true);
    detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    detail->setMinimumHeight(65);
    column->addWidget(detail);
    auto *actions = new QHBoxLayout;
    column->addLayout(actions);
    QMap<qint64, Plan> plans;
    QPushButton *retryBookmark = nullptr;
    const auto selected = [&]()
    {
        return tree.currentItem() ? tree.currentItem()->data(0, Qt::UserRole).toLongLong() : qint64(0);
    };
    const auto show = [&]()
    {
        if (retryBookmark)
        {
            retryBookmark->setVisible(tree.currentItem() && tree.currentItem()->data(0, Qt::UserRole + 1).toBool());
        }
        detail->setText(tree.currentItem() ? tree.currentItem()->toolTip(0)
            : artists ? "可直接填写画师 UID。导入关注列表请在下载管理中创建关注任务，再勾选画师。"
                      : "在下载管理中选择已有运行，点「设为计划」。这里也会列出画师订阅。");
    };
    QObject::connect(&tree, &QTreeWidget::currentItemChanged, &dialog, show);
    const auto reload = [&]()
    {
        const auto old = selected();
        plans.clear();
        tree.clear();
        try
        {
            status->setText(tasks.setting("pauseAll") == "1" ? "全部暂停 · 从托盘恢复" : "");
            Query rows(db, R"(
                SELECT p.id,p.uid,p.entry,p.snapshot,p.trigger,p.expression,p.zone,p.next_due,p.full_due,p.paused,
                    p.artist,t.id,t.phase,t.paused,t.message,
                    (t.complete<0 OR EXISTS(SELECT 1 FROM discovery WHERE run=t.id AND state='failed')
                     OR EXISTS(SELECT 1 FROM task_page WHERE run=t.id AND state IN ('failed','repair'))),
                    p.folder,p.note,(SELECT count(*) FROM plan_item WHERE plan=p.id AND missing=1)
                FROM task_plan p LEFT JOIN task_run t ON t.id=(SELECT max(run) FROM plan_run WHERE plan=p.id)
                WHERE p.cancelled=0 AND (?=0 OR p.artist<>'') ORDER BY p.folder,p.id DESC)", artists);
            while (rows.next())
            {
                auto &plan = plans[rows.number()];
                plan.source.uid = rows.text(1);
                plan.source.entry = rows.text(2);
                plan.source.options = decode(rows.text(3));
                plan.schedule.trigger = rows.text(4);
                plan.schedule.expression = rows.text(5);
                plan.schedule.zone = rows.text(6).toUtf8();
                plan.schedule.window = TimeWindow::read(plan.source.options.value("timeWindow"));
                plan.monthly = rows.number(8) != 0;
                plan.artist = rows.text(10);
                plan.folder = rows.text(16);
                plan.note = rows.text(17);
                const auto &options = plan.source.options;
                const QTimeZone zone(plan.schedule.zone);
                const auto due = rows.number(7), full = rows.number(8);
                const auto next = due && full ? qMin(due, full) : qMax(due, full);
                const auto title = (plan.folder.isEmpty() ? "" : plan.folder + " / ")
                    + (options.contains("owner") ? "公开收藏 · " + options.value("owner").toString()
                        : plan.artist.isEmpty() ? plan.source.entry + " " + options.value("query").toString()
                        : "画师 " + plan.artist);
                const auto live = library.accounts().active(library.accounts().session(plan.source.uid));
                auto *item = new QTreeWidgetItem(&tree, QStringList() << title << plan.source.uid
                    << (rows.number(9) ? "已暂停" : plan.schedule.trigger
                        + (plan.schedule.window == TimeWindow() ? "" : " · 随机")) << rows.text(6)
                    << (rows.number(9) ? "—" : date(next, zone)) << outcome(rows, live));
                item->setData(0, Qt::UserRole, rows.number());
                auto history = options.value("history").toString();
                history.replace("N", QString::number(options.value("latest").toInt()));
                const auto preset = options.value("filter").toObject();
                QStringList notes;
                notes << QString("计划 #%1").arg(rows.number()) << options.value("mode").toString() << history
                    << options.value("begin").toString() << options.value("end").toString()
                    << (preset.isEmpty() ? "无筛选" : "规则 v1 · " + preset.value("mode").toString())
                    << period(plan.schedule)
                    << "下次触发 " + date(due, zone) << "完整核对 " + date(full, zone) << plan.note << rows.text(14);
                const auto &window = plan.schedule.window;
                if (window.early || window.late)
                {
                    notes << QString("最多提前 %1、延后 %2").arg(duration(window.early * 1000LL), duration(window.late * 1000LL));
                }
                else if (window.whole && !plan.schedule.trigger.startsWith("每"))
                {
                    notes << (plan.schedule.trigger == "手动" ? "核对当天随机" : "周期内随机");
                }
                if (rows.number(18))
                {
                    notes << QString("清单未见 %1 项，待核查").arg(rows.number(18));
                }
                const auto bookmark = options.value("autoBookmark").toObject();
                if (!bookmark.isEmpty())
                {
                    const auto uid = bookmark.value("uid").toString();
                    const auto visibility = bookmark.value("private").toBool(true) ? "非公开" : "公开";
                    notes << QString("新作收藏并下载 · 收藏账号 %1（%2）").arg(uid, visibility);
                    Query progress(db, R"(
                        SELECT sum(state='done'),sum(state='waiting'),sum(state='failed'),
                            (SELECT 'PID '||pid||' '||message FROM artist_bookmark
                             WHERE plan=? AND uid=? AND state='failed' ORDER BY run DESC LIMIT 1)
                        FROM artist_bookmark WHERE plan=? AND uid=?)", rows.number(), uid, rows.number(), uid);
                    progress.next();
                    notes << QString("收藏已确认 %1 · 待处理 %2 · 失败 %3")
                        .arg(progress.number()).arg(progress.number(1)).arg(progress.number(2));
                    if (!library.accounts().active(library.accounts().session(uid)))
                    {
                        notes << "收藏账号等待登录";
                        item->setText(5, item->text(5) + " · 收藏待登录");
                    }
                    const auto wait = tasks.setting("artistBookmark.wait/" + uid).toLongLong();
                    if (wait > QDateTime::currentMSecsSinceEpoch())
                    {
                        notes << "站点拒绝访问，该账号自动收藏暂停至 " + date(wait / 1000);
                    }
                    if (progress.number(2))
                    {
                        notes << progress.text(3);
                        item->setText(5, item->text(5) + " · 收藏失败");
                        item->setData(0, Qt::UserRole + 1, true);
                    }
                }
                notes.removeAll(QString());
                item->setToolTip(0, notes.join("  ·  "));
                if (old == rows.number())
                {
                    tree.setCurrentItem(item);
                }
            }
            if (!selected())
            {
                tree.setCurrentItem(tree.topLevelItem(0));
            }
            show();
        }
        catch (const std::exception &e)
        {
            detail->setText(QString::fromUtf8(e.what()));
        }
    };
    if (!QSystemTrayIcon::isSystemTrayAvailable() && tasks.setting("pauseAll") == "1")
    {
        auto *resume = new QPushButton("全部恢复");
        top->addWidget(resume);
        QObject::connect(resume, &QPushButton::clicked, &dialog, [&, resume]()
        {
            try
            {
                engine.pauseAll(false);
                resume->hide();
                reload();
            }
            catch (const std::exception &e)
            {
                detail->setText(QString::fromUtf8(e.what()));
            }
        });
    }
    if (!artists)
    {
        action(top, "全库资料更新", [&]()
        {
            refreshLibrary(&dialog, library, engine);
            reload();
        });
        action(top, "监控公开收藏", [&]()
        {
            monitor(&dialog, library, tasks);
            engine.schedule();
            reload();
        });
    }
    action(top, "热度重评", [&]()
    {
        reviews(&dialog, db, tasks);
    });
    action(top, "订阅画师", [&]()
    {
        subscribe(&dialog, library, tasks);
        reload();
    }, Style::Button::Primary);
    action(actions, "编辑计划", [&]()
    {
        if (selected())
        {
            schedule(&dialog, library, tasks, plans.value(selected()), selected());
            reload();
        }
    });
    const QStringList commands =
    {
        "立即执行", "完整核对", "暂停", "继续", "取消计划"
    };
    for (const auto &name : commands)
    {
        action(actions, name, [&, name]()
        {
            const auto id = selected();
            if (!id)
            {
                return;
            }
            const bool cancel = name == "取消计划";
            if (cancel && !Style::confirm(&dialog, name,
                "取消此计划及其未完成的运行和重评？历史记录与文件将保留。", QMessageBox::No, Style::Button::Danger))
            {
                return;
            }
            tasks.manage(id, cancel ? "取消" : name);
            engine.schedule();
            reload();
        });
    }
    retryBookmark = action(actions, "重试收藏", [&]()
    {
        if (selected())
        {
            tasks.manage(selected(), "重试收藏");
            engine.schedule();
            reload();
        }
    });
    actions->addStretch();
    action(actions, "关闭", [&]()
    {
        dialog.accept();
    });
    QTimer refresh;
    refresh.setSingleShot(true);
    QObject::connect(&engine, &Engine::changed, &refresh, [&]()
    {
        if (!refresh.isActive())
        {
            refresh.start(800);
        }
    });
    QObject::connect(&refresh, &QTimer::timeout, &dialog, reload);
    reload();
    dialog.exec();
}
