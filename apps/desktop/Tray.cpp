#include "MainWindow.h"
#include "scheduler/Engine.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QMenu>
#include <QMessageBox>
#include <QSettings>
#include <QSystemTrayIcon>
#include <QTimeEdit>

namespace
{
constexpr auto startupKey = R"(HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run)";
constexpr auto appName = "PixivCollector";

bool quiet(Tasks &tasks)
{
    if (tasks.setting("quiet") == "1")
    {
        return true;
    }
    const auto window = tasks.setting("quietHours").split('-');
    const auto now = QTime::currentTime().toString("HH:mm");
    if (window.size() != 2)
    {
        return false;
    }
    return window[0] < window[1] ? now >= window[0] && now < window[1] : now >= window[0] || now < window[1];
}

void hours(QWidget *parent, Tasks &tasks)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("免打扰时段 · 本机时间");
    auto *form = new QFormLayout(&dialog);
    QCheckBox enable("每日启用");
    const auto value = tasks.setting("quietHours").split('-');
    enable.setChecked(value.size() == 2);
    QTimeEdit begin(QTime::fromString(value.size() == 2 ? value[0] : "22:00", "HH:mm"));
    QTimeEdit end(QTime::fromString(value.size() == 2 ? value[1] : "08:00", "HH:mm"));
    begin.setDisplayFormat("HH:mm");
    end.setDisplayFormat("HH:mm");
    form->addRow(&enable);
    form->addRow("从", &begin);
    form->addRow("至", &end);
    QDialogButtonBox buttons;
    buttons.addButton("保存", QDialogButtonBox::AcceptRole);
    buttons.addButton("取消", QDialogButtonBox::RejectRole);
    form->addRow(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec())
    {
        tasks.save("quietHours", enable.isChecked() ? begin.text() + "-" + end.text() : QString(""));
    }
}
}

bool MainWindow::hideToTray()
{
    if (!trayClose_ || !tray_ || !tray_->isVisible() || !QSystemTrayIcon::isSystemTrayAvailable())
    {
        return false;
    }
    auto &tasks = findChild<Engine *>()->tasks;
    try
    {
        if (tasks.setting("trayHint").isEmpty() && !quiet(tasks))
        {
            tray_->showMessage(appName, "任务仍在后台运行。单击托盘图标返回，右键选择「退出」停止后台运行。");
            tasks.save("trayHint", "1");
        }
    }
    catch (const std::exception &e)
    {
        QMessageBox::warning(this, "未保存托盘设置", QString::fromUtf8(e.what()));
    }
    hide();
    return true;
}

void MainWindow::setupTray()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable())
    {
        return;
    }
    auto *engine = findChild<Engine *>();
    trayClose_ = settings_.window().value("trayClose").toBool(true);
    tray_ = new QSystemTrayIcon(windowIcon(), this);
    auto *menu = new QMenu(this);
    tray_->setContextMenu(menu);
    auto *state = menu->addAction("队列空闲");
    auto *counts = menu->addAction("队列 0 页 · 异常 0");
    state->setEnabled(false);
    counts->setEnabled(false);
    menu->addSeparator();
    const auto restore = [this]()
    {
        if (isMinimized())
        {
            showNormal();
        }
        else
        {
            show();
        }
        raise();
        activateWindow();
    };
    menu->addAction("显示主窗口", this, restore);
    connect(tray_, &QSystemTrayIcon::activated, this, [restore](QSystemTrayIcon::ActivationReason reason)
    {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
        {
            restore();
        }
    });
    connect(tray_, &QSystemTrayIcon::messageClicked, this, restore);
    const auto refresh = [this, state, counts]()
    {
        try
        {
            Query row(library_.database(), R"(
                SELECT (SELECT count(*) FROM task_page p JOIN task_run t ON p.run=t.id
                        WHERE p.state='queued' AND t.phase IN ('discover','queue','preview')),
                    (SELECT count(*) FROM task_page WHERE state IN ('repair','failed')) +
                    (SELECT count(*) FROM discovery WHERE state='failed') +
                    (SELECT count(*) FROM task_run WHERE complete<0 AND phase!='cancelled'))");
            row.next();
            counts->setText(QString("队列 %1 页 · 异常 %2").arg(row.number()).arg(row.number(1)));
            tray_->setToolTip(QString(appName) + "\n" + state->text() + "\n" + counts->text());
        }
        catch (const std::exception &e)
        {
            counts->setText(QString::fromUtf8(e.what()));
        }
    };
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, refresh);
    connect(engine, &Engine::changed, timer, [timer]()
    {
        if (!timer->isActive())
        {
            timer->start(800);
        }
    });
    connect(engine, &Engine::activity, this, [this, state, counts](const QString &message)
    {
        state->setText(message);
        tray_->setToolTip(QString(appName) + "\n" + message + "\n" + counts->text());
    });
    connect(engine, &Engine::notification, this, [this, engine](const QString &message, bool warning)
    {
        if (!quiet(engine->tasks))
        {
            tray_->showMessage(appName, message, warning ? QSystemTrayIcon::Warning : QSystemTrayIcon::Information);
        }
    });
    const auto toggle = [this, menu, engine](const QString &title, const QString &key)
    {
        auto *item = menu->addAction(title);
        item->setCheckable(true);
        item->setChecked(engine->tasks.setting(key) == "1");
        connect(item, &QAction::triggered, this, [this, item, key, engine](bool checked)
        {
            try
            {
                if (key == "pauseAll")
                {
                    engine->pauseAll(checked);
                }
                else
                {
                    engine->tasks.save(key, checked ? "1" : "0");
                }
            }
            catch (const std::exception &e)
            {
                item->setChecked(!checked);
                QMessageBox::warning(this, "未保存设置", QString::fromUtf8(e.what()));
            }
        });
        return item;
    };
    auto *pause = toggle("全部暂停", "pauseAll");
    const auto updatePause = [pause]()
    {
        pause->setText(pause->isChecked() ? "全部恢复" : "全部暂停");
    };
    connect(pause, &QAction::toggled, this, updatePause);
    updatePause();
    toggle("免打扰", "quiet");
    menu->addAction("免打扰时段…", this, [this, engine]()
    {
        try
        {
            hours(this, engine->tasks);
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(this, "未保存设置", QString::fromUtf8(e.what()));
        }
    });
    auto *background = menu->addAction("关闭主窗口时驻留托盘");
    background->setCheckable(true);
    background->setChecked(trayClose_);
    connect(background, &QAction::triggered, this, [this](bool checked)
    {
        trayClose_ = checked;
    });
    auto *startup = menu->addAction("开机自启");
    startup->setCheckable(true);
    const auto command = "\"" + QDir::toNativeSeparators(QApplication::applicationFilePath()) + "\"";
    startup->setChecked(QSettings(startupKey, QSettings::NativeFormat).value(appName).toString() == command);
    connect(startup, &QAction::triggered, this, [this, startup, command](bool checked)
    {
        // 自启属于本机用户。移动便携目录或载入其他图库时不能悄悄注册。
        QSettings settings(startupKey, QSettings::NativeFormat);
        if (checked)
        {
            settings.setValue(appName, command);
        }
        else if (settings.value(appName).toString() == command)
        {
            settings.remove(appName);
        }
        settings.sync();
        const bool saved = settings.value(appName).toString() == command;
        startup->setChecked(saved);
        if (settings.status() != QSettings::NoError || saved != checked)
        {
            QMessageBox::warning(this, "开机自启", "无法保存当前 Windows 用户的自启设置。");
        }
    });
    menu->addSeparator();
    menu->addAction("退出", this, [this, engine]()
    {
        quitting_ = true;
        engine->stop();
        tray_->hide();
        close();
        QCoreApplication::exit(0);
    });
    refresh();
    tray_->show();
}
