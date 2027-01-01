#include "components/Layouts.h"
#include "MainWindow.h"
#include "ArchiveDialog.h"
#include "DownloadForms.h"
#include "GalleryView.h"
#include "PixivClient.h"
#include "core/Commands.h"
#include "Review.h"
#include "Style.h"
#include "providers/Pixiv.h"

#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QScrollBar>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace
{
QString status(const QString &state)
{
    static const auto labels = []()
    {
        QMap<QString, QString> result;
        result.insert("discover", "发现中");
        result.insert("queue", "下载队列");
        result.insert("preview", "待确认");
        result.insert("done", "已结束");
        result.insert("cancelled", "已取消");
        result.insert("failed", "失败");
        result.insert("repair", "档案待修复");
        result.insert("skipped", "已排除");
        result.insert("stored", "已归档");
        result.insert("archived", "仅建档");
        result.insert("queued", "排队");
        result.insert("reused", "已复用");
        result.insert("pending", "待发现");
        result.insert("excluded", "范围外");
        result.insert("ready", "已核对");
        result.insert("started", "已开始下载");
        result.insert("known", "已记录");
        return result;
    }();
    return labels.value(state, state);
}

class Manager final : public QDialog
{
public:
    Manager(QWidget *parent, Library &library, Engine &engine)
        : QDialog(parent), library_(library), engine_(engine), tasks_(engine.tasks)
    {
        using DownloadForms::action;
        setWindowTitle("下载管理");
        setObjectName("downloads");
        resize(980, 640);
        auto *column = new QVBoxLayout(this);
        column->setContentsMargins(18, 18, 18, 18);
        auto *bar = new Style::ToolRow;
        auto *top = bar->trailing;
        bar->leading->addWidget(Style::label("下载管理", Style::Text::Heading));
        bar->leading->addStretch();
        auto *activity = Style::label("", Style::Text::Note);
        bar->leading->addWidget(activity);
        connect(&engine_, &Engine::activity, activity, &QLabel::setText);
        action(top, "网络与并发", [this]()
        {
            DownloadForms::network(this, engine_, selected());
            reload();
        });
        action(top, "新建任务", [this]()
        {
            add();
        }, Style::Button::Primary);
        column->addWidget(bar);
        list_.setObjectName("taskRuns");
        list_.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        column->addWidget(&list_);
        info_.setTextFormat(Qt::PlainText);
        info_.setWordWrap(true);
        info_.setTextInteractionFlags(Qt::TextSelectableByMouse);
        column->addWidget(&info_);
        tree_.setObjectName("taskPages");
        tree_.setHeaderLabels(QStringList() << "作品与页" << "状态" << "原图大小" << "目标路径" << "筛选与诊断");
        tree_.setUniformRowHeights(true);
        tree_.setColumnWidth(0, 225);
        tree_.setColumnWidth(1, 100);
        tree_.setColumnWidth(2, 110);
        tree_.setColumnWidth(3, 220);
        tree_.setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        tree_.header()->setMinimumSectionSize(80);
        tree_.header()->setSectionResizeMode(QHeaderView::Interactive);
        column->addWidget(&tree_, 1);
        auto *detail = new QHBoxLayout;
        thumb_.setFixedSize(96, 80);
        thumb_.setAlignment(Qt::AlignCenter);
        detail->addWidget(&thumb_);
        note_.setTextFormat(Qt::PlainText);
        note_.setWordWrap(true);
        note_.setTextInteractionFlags(Qt::TextSelectableByMouse);
        note_.setMaximumHeight(90);
        detail->addWidget(&note_, 1);
        column->addLayout(detail);
        auto *footer = new Style::ToolRow;
        auto *buttons = footer->leading;
        column->addWidget(footer);
        const QStringList actions =
        {
            "确认", "暂停", "继续", "取消", "重试失败"
        };
        for (const auto &name : actions)
        {
            auto *button = action(buttons, name == "确认" ? "下载勾选页" : name, [this, name]()
            {
                const auto run = selected();
                if (name == "确认" && !DownloadForms::confirmNaming(this, library_, tasks_, run.root, run.options))
                {
                    return;
                }
                tasks_.control(run.id, name);
                engine_.schedule();
                reload();
            });
            controls_.insert(name, button);
            if (name == "确认")
            {
                Style::setRole(*button, Style::Button::Primary);
            }
        }
        rerun_ = action(footer->trailing, "重新执行", [this]()
        {
            const auto run = selected();
            if (run.plan)
            {
                // 普通新建表单没有订阅的首次范围。按原计划执行，避免“仅未来”变成补全部历史。
                tasks_.manage(run.plan, "立即执行");
                engine_.schedule();
                reload();
            }
            else
            {
                add(run);
            }
        });
        schedule_ = action(top, "设为计划", [this]()
        {
            Plan plan;
            plan.source = selected();
            plan.schedule.trigger = "每日";
            DownloadForms::schedule(this, library_, tasks_, plan);
            reload();
        });
        const auto artistSelection = [this]()
        {
            QStringList ids;
            for (int i = 0; i < tree_.topLevelItemCount(); ++i)
            {
                auto *item = tree_.topLevelItem(i);
                if (item->checkState(0) == Qt::Checked)
                {
                    ids << item->data(0, Qt::UserRole + 1).toString();
                }
            }
            if (ids.isEmpty())
            {
                throw std::invalid_argument("请先勾选画师。");
            }
            return ids;
        };
        subscribe_ = action(top, "订阅勾选画师", [this, artistSelection]()
        {
            DownloadForms::subscribe(this, library_, tasks_, selected().uid, artistSelection());
            reload();
        });
        artists_ = action(footer->trailing, "为勾选画师建任务", [this, artistSelection]()
        {
            Run artists;
            artists.entry = "画师";
            artists.uid = selected().uid;
            artists.options.insert("query", artistSelection().join('\n'));
            add(artists);
        });
        buttons->addStretch();
        action(footer->trailing, "关闭", [this]()
        {
            accept();
        });
        connect(&list_, &QComboBox::currentIndexChanged, this, [this]()
        {
            showRun();
        });
        connect(&tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item)
        {
            preview(item);
        });
        connect(&tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item)
        {
            const auto id = item->data(0, Qt::UserRole).toLongLong();
            if (id && selected().phase == "preview")
            {
                try
                {
                    const bool checked = item->checkState(0) == Qt::Checked;
                    tasks_.choose(selected().id, id, checked);
                    const QSignalBlocker block(&tree_);
                    item->setText(4, checked ? "手动选中" : "手动排除");
                    item->setToolTip(4, item->text(4));
                }
                catch (const std::exception &e)
                {
                    note_.setText(QString::fromUtf8(e.what()));
                }
            }
        });
        auto *refresh = new QTimer(this);
        refresh->setSingleShot(true);
        connect(refresh, &QTimer::timeout, this, [this]()
        {
            reload();
        });
        connect(&engine_, &Engine::changed, this, [refresh]()
        {
            if (!refresh->isActive())
            {
                refresh->start(300);
            }
        });
        connect(&engine_, &Engine::problem, &note_, &QLabel::setText);
        reload();
    }

    void add(const Run &previous = Run())
    {
        const auto created = DownloadForms::create(this, library_, tasks_, previous);
        if (created)
        {
            reload(created);
        }
    }

private:
    Run selected() const
    {
        return runs_.value(list_.currentIndex());
    }

    void reload(qint64 select = 0)
    {
        try
        {
            const auto old = selected();
            const auto id = select ? select : old.id;
            const QSignalBlocker block(&list_);
            runs_ = tasks_.list();
            list_.clear();
            for (const auto &run : std::as_const(runs_))
            {
                const bool live = library_.accounts().active(library_.accounts().session(run.uid));
                const bool active = run.phase == "discover" || run.phase == "queue";
                const auto state = run.paused || (run.held && active) ? "已暂停" : !live && active
                    ? "等待账号" : status(run.phase);
                list_.addItem(QString("#%1  ·  %2 %3  ·  UID %4  ·  %5  ·  %6")
                    .arg(run.id).arg(run.entry, run.options.value("owner").toString(run.options.value("query").toString()), run.uid, state, run.stats), run.id);
            }
            list_.setCurrentIndex(qMax(0, list_.findData(id)));
            if (select || old.id != selected().id || old.phase != selected().phase || old.paused != selected().paused
                || old.phase == "queue" || old.phase == "discover" || !old.id)
            {
                showRun();
            }
        }
        catch (const std::exception &e)
        {
            note_.setText(QString::fromUtf8(e.what()));
        }
    }

    void showRun()
    {
        const auto run = selected();
        const bool active = run.phase == "discover" || run.phase == "queue";
        controls_["确认"]->setEnabled(run.phase == "preview");
        controls_["暂停"]->setEnabled(active && !run.paused);
        controls_["继续"]->setEnabled(active && run.paused);
        controls_["取消"]->setEnabled(active || run.phase == "preview");
        controls_["重试失败"]->setEnabled(run.phase == "done");
        rerun_->setText(run.plan ? "执行原计划" : "重新执行");
        rerun_->setEnabled(run.id && !run.options.contains("reviewOrigin")
            && (!run.plan || (!active && run.phase != "preview" && !run.held)));
        artists_->setVisible(run.entry == "关注" && run.phase == "done");
        subscribe_->setVisible(run.entry == "关注" && run.phase == "done");
        schedule_->setEnabled(run.id && !run.plan && !run.options.contains("reviewOrigin"));
        const QSignalBlocker block(&tree_);
        const auto scroll = tree_.verticalScrollBar()->value();
        tree_.clear();
        preview(nullptr);
        if (!run.id)
        {
            info_.setText("暂无任务。添加账号后，可从作品编号、链接或清单开始。");
            return;
        }
        try
        {
            auto &db = library_.database();
            Query location(db, "SELECT path FROM library_root WHERE id=?", run.root);
            const auto base = location.next() ? location.text() : QString();
            const auto &options = run.options;
            QStringList summary;
            if (run.plan)
            {
                summary << QString("计划 #%1 · %2").arg(run.plan).arg(run.kind);
                if (options.contains("owner"))
                {
                    summary << "公开收藏 UID " + options.value("owner").toString()
                            << (options.value("baseline").toBool() ? "首次登记，不下载历史" : "仅下载新增收藏");
                }
            }
            if (options.contains("workers"))
            {
                QStringList participants;
                for (const auto &worker : options.value("workers").toArray())
                {
                    const auto uid = worker.toString();
                    const bool live = library_.accounts().active(library_.accounts().session(uid));
                    participants << uid + (live ? "" : "（等待登录）");
                }
                summary << "分工账号 " + participants.join("、");
            }
            if (options.contains("reviewOrigin"))
            {
                summary << QString("重评原任务 #%1").arg(options.value("reviewOrigin").toInteger());
            }
            if (run.held && active)
            {
                summary << "请在托盘或自动任务中恢复";
            }
            summary << options.value("mode").toString() << options.value("type").toString()
                    << options.value("date").toString() << options.value("begin").toString()
                    << options.value("end").toString() << base;
            if (run.entry == "排行")
            {
                summary << QString("名次 %1 至 %2").arg(options.value("first").toInt(1))
                    .arg(options.value("limit").toInt() ? QString::number(options.value("limit").toInt()) : "末尾");
            }
            else if (options.value("limit").toInt())
            {
                summary << QString("前 %1 件").arg(options.value("limit").toInt());
            }
            if (options.contains("visibility"))
            {
                summary << (options.value("visibility") == "hide" ? "非公开" : "公开");
            }
            if (run.entry == "搜索")
            {
                summary << options.value("sort").toString();
            }
            if (run.complete <= 0)
            {
                summary << "未核对完 · 位置 " + QString::number(run.cursor);
            }
            if (tasks_.limited() && active)
            {
                summary << "来源限流 · 等待至 " + QDateTime::fromSecsSinceEpoch(tasks_.setting("pixiv.wait").toLongLong()).toString("HH:mm:ss");
            }
            if (run.wake > QDateTime::currentSecsSinceEpoch())
            {
                summary << "等待至 " + QDateTime::fromSecsSinceEpoch(run.wake).toString("HH:mm:ss");
            }
            summary << run.message;
            summary.removeAll(QString());
            info_.setText(summary.join("  ·  "));
            if (run.entry == "关注")
            {
                Query artists(db, "SELECT uid,name FROM task_artist WHERE run=? ORDER BY name", run.id);
                while (artists.next())
                {
                    auto *item = new QTreeWidgetItem(&tree_);
                    item->setText(0, artists.text(1) + " · " + artists.text());
                    item->setData(0, Qt::UserRole + 1, artists.text());
                    item->setCheckState(0, Qt::Unchecked);
                }
                return;
            }
            Query rows(db, R"(
                SELECT d.pid,d.detail,d.position,d.state,d.message,p.id,p.page,p.data,p.target,p.state,
                       p.reason,p.message,p.selected,p.wake,p.attempts,p.received
                FROM discovery d LEFT JOIN task_page p ON p.run=d.run AND p.pid=d.pid
                WHERE d.run=? ORDER BY d.position,d.pid,p.page)", run.id);
            QTreeWidgetItem *group = nullptr;
            QString pid;
            while (rows.next())
            {
                if (pid != rows.text())
                {
                    pid = rows.text();
                    const auto work = decode(rows.text(1));
                    group = new QTreeWidgetItem(&tree_);
                    group->setText(0, (run.entry == "排行" ? "#" + rows.text(2) + "  " : "")
                        + pid + "  " + work.value("title").toString());
                    group->setText(1, status(rows.text(3)));
                    const auto pages = work.value("pageCount").toInt();
                    group->setText(2, pages ? QString("%1 页").arg(pages) : "未知");
                    group->setText(3, work.value("artistName").toString());
                    group->setText(4, rows.text(4));
                    group->setExpanded(true);
                    if (run.phase == "preview" && rows.text(9) == "preview")
                    {
                        group->setFlags(group->flags() | Qt::ItemIsAutoTristate | Qt::ItemIsUserCheckable);
                        group->setCheckState(0, Qt::Unchecked);
                    }
                }
                if (!rows.number(5))
                {
                    continue;
                }
                auto *item = new QTreeWidgetItem(group);
                const auto pageData = decode(rows.text(7));
                const auto state = rows.text(9);
                const auto bytes = pageData.value("bytes").toInteger(-1);
                item->setText(0, "p" + rows.text(6) + "  " + pageData.value("local").toString());
                item->setText(1, status(state));
                item->setText(2, bytes < 0 ? "未知" : QLocale().formattedDataSize(bytes));
                item->setText(3, rows.text(8));
                auto reason = rows.text(10);
                if (!rows.text(11).isEmpty())
                {
                    reason.prepend(rows.text(11) + " · ");
                }
                if (rows.number(15))
                {
                    reason += " · 已接收 " + QLocale().formattedDataSize(rows.number(15));
                }
                if (rows.number(14))
                {
                    reason += QString(" · 已重试 %1 次").arg(rows.number(14));
                }
                if (rows.number(13) > QDateTime::currentSecsSinceEpoch())
                {
                    reason += " · 等待至 " + QDateTime::fromSecsSinceEpoch(rows.number(13)).toString("HH:mm:ss");
                }
                if (state == "preview" && QFileInfo::exists(QDir(base).filePath(rows.text(8))))
                {
                    reason.prepend("目标存在，核验后复用或报告冲突 · ");
                }
                item->setText(4, reason);
                item->setToolTip(4, reason);
                item->setToolTip(3, rows.text(8));
                item->setData(0, Qt::UserRole + 1, pageData.value("thumb").toString());
                if (run.phase == "preview" && state == "preview")
                {
                    item->setData(0, Qt::UserRole, rows.number(5));
                    item->setCheckState(0, rows.number(12) ? Qt::Checked : Qt::Unchecked);
                }
            }
            tree_.verticalScrollBar()->setValue(scroll);
        }
        catch (const std::exception &e)
        {
            note_.setText(QString::fromUtf8(e.what()));
        }
    }

    void preview(QTreeWidgetItem *item)
    {
        ++generation_;
        if (reply_ && reply_->isRunning())
        {
            reply_->abort();
        }
        thumb_.setText("暂无预览");
        note_.setText(item ? item->text(0) + "  " + item->text(3) + "\n" + item->text(4)
                           : "选择页面查看目标与判断依据。关闭窗口后任务继续。");
        if (!item || !item->parent() || selected().phase != "preview" || tasks_.limited())
        {
            return;
        }
        const auto uid = selected().uid;
        if (!library_.accounts().active(library_.accounts().session(uid)))
        {
            return;
        }
        const auto url = QUrl(item->data(0, Qt::UserRole + 1).toString(), QUrl::StrictMode);
        if (!Pixiv::image(url) || !url.path().startsWith("/c/"))
        {
            return;
        }
        manager_.setProxy(Network::proxyFor(url, engine_.globalProxy, engine_.pixivProxy));
        QNetworkRequest request(url);
        request.setRawHeader("Referer", "https://www.pixiv.net/");
        request.setTransferTimeout(12000);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        auto *reply = manager_.get(request);
        reply_ = reply;
        connect(reply, &QNetworkReply::readyRead, reply, [reply]()
        {
            if (reply->bytesAvailable() > 2 * 1024 * 1024)
            {
                reply->abort();
            }
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, generation = generation_]()
        {
            reply->deleteLater();
            if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 429)
            {
                const int delay = reply->rawHeader("Retry-After").toInt();
                try
                {
                    tasks_.throttle(delay > 0 ? delay : 60);
                }
                catch (const std::exception &e)
                {
                    note_.setText(QString::fromUtf8(e.what()));
                }
            }
            if (generation == generation_ && reply->error() == QNetworkReply::NoError)
            {
                const auto image = QImage::fromData(reply->readAll());
                if (!image.isNull())
                {
                    thumb_.setPixmap(QPixmap::fromImage(image.scaled(thumb_.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
                }
            }
        });
    }

    Library &library_;
    Engine &engine_;
    Tasks &tasks_;
    QList<Run> runs_;
    QComboBox list_;
    QTreeWidget tree_;
    QLabel info_, note_, thumb_;
    QMap<QString, QPushButton *> controls_;
    QPushButton *rerun_;
    QPushButton *artists_;
    QPushButton *subscribe_;
    QPushButton *schedule_;
    QNetworkAccessManager manager_;
    QPointer<QNetworkReply> reply_;
    quint64 generation_ = 0;
};
}

void MainWindow::setupDownloads()
{
    auto *engine = new Engine(library_, this);
    auto *commands = new Commands(library_, *engine, this);
    connect(commands, &Commands::maintenanceChanged, archive_, &ArchiveDialog::externalJob);
    connect(commands, &Commands::updated, engine, &Engine::changed);
    connect(commands, &Commands::progress, progress_, &QLabel::setText);
    if (!commands->listening())
    {
        progress_->setText("本机命令管道不可用，其他进程不能写入此图库。");
    }
    auto *client = new PixivClient(*engine, library_.accounts(), this);
    connect(findChild<QPushButton *>("alert"), &QPushButton::clicked, this, [this, client]()
    {
        Review::availability(this, library_, *client, gallery_->selected());
        refreshGallery(gallery_->selected());
    });
    const QStringList plans =
    {
        "follow", "auto"
    };
    for (const auto &name : plans)
    {
        connect(findChild<QPushButton *>(name), &QPushButton::clicked, this, [this, name, engine]()
        {
            DownloadForms::automation(this, library_, *engine, name == "follow");
        });
    }
    auto *refresh = new QTimer(this);
    refresh->setSingleShot(true);
    connect(engine, &Engine::changed, this, [refresh]()
    {
        if (!refresh->isActive())
        {
            refresh->start(1200);
        }
    });
    connect(refresh, &QTimer::timeout, this, [this]()
    {
        refreshGallery(gallery_->selected());
    });
    connect(engine, &Engine::problem, progress_, &QLabel::setText);
    connect(engine, &Engine::activity, this, [this](const QString &message)
    {
        if (!findChild<QPushButton *>("scanPause")->isVisible())
        {
            progress_->setText(message);
            progress_->setToolTip(message);
        }
    });
    const auto open = [this, engine](bool create)
    {
        Manager dialog(this, library_, *engine);
        if (create)
        {
            dialog.add();
        }
        dialog.exec();
    };
    const QStringList buttons =
    {
        "add", "newDownload", "download"
    };
    for (const auto &name : buttons)
    {
        connect(findChild<QPushButton *>(name), &QPushButton::clicked, this, [open, name]()
        {
            open(name != "download");
        });
    }
}
