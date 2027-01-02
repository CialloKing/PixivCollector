#include "MainWindow.h"
#include "AccountDialog.h"
#include "GalleryView.h"
#include "Style.h"
#include "Timing.h"
#include "components/Layouts.h"
#include "components/Views.h"
#include "scheduler/Engine.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QMessageBox>
#include <QTableWidget>

namespace
{
QString bookmarkProgress(Tasks &tasks, const QJsonObject &state, bool active)
{
    if (state.value("paused").toBool() || tasks.setting("pauseAll") == "1")
    {
        return "已暂停";
    }
    if (!active)
    {
        return "离线 · 等待登录";
    }
    if (tasks.limited())
    {
        return "站点限流 · 等待恢复";
    }
    auto text = state.value("message").toString("等待首次同步");
    const auto pass = state.value("pass").toObject();
    if (!pass.isEmpty())
    {
        const auto scope = pass.value("visibility").toString();
        text += scope == "hide" ? " · 非公开" : " · 公开";
        if (pass.contains(scope))
        {
            const auto total = pass.value(scope).toObject().value("total").toInt(-1);
            text += QString(" %1").arg(pass.value("cursor").toInt());
            if (total >= 0)
            {
                text += "/" + QString::number(total);
            }
        }
    }
    return text;
}

QString timeText(qint64 time)
{
    return time ? QDateTime::fromMSecsSinceEpoch(time).toString("MM-dd HH:mm:ss") : QString("—");
}

void syncTiming(QWidget *parent, Tasks &tasks, const QString &uid)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("收藏同步时间 · " + uid);
    dialog.setMinimumWidth(540);
    auto *form = new QFormLayout(&dialog);
    const auto state = tasks.bookmarkStatus(uid);
    WindowField check(TimeWindow::read(state.value("checkWindow")));
    WindowField audit(TimeWindow::read(state.value("auditWindow")));
    form->addRow("每 30 分钟检查", &check);
    form->addRow("每 7 天完整核对", &audit);
    form->addRow(Style::label("仅调整本账号的定时同步。首次同步、分页和异常复核沿用原有规则。", Style::Text::Note));
    auto *buttons = new QHBoxLayout;
    form->addRow(buttons);
    buttons->addStretch();
    Style::action(buttons, "取消", [&]()
    {
        dialog.reject();
    });
    Style::action(buttons, "保存时间", [&]()
    {
        tasks.setBookmarkWindows(uid, check.value(), audit.value());
        dialog.accept();
    }, Style::Button::Primary);
    dialog.exec();
}
}

QWidget *MainWindow::makeBookmarkBar()
{
    auto *bar = new QWidget;
    auto *layout = new QVBoxLayout(bar);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *row = new Style::ToolRow;
    layout->addWidget(row);
    bookmarkChoice_ = settings_.window().value("bookmarkChoice").toString();
    bookmarkGroup_ = settings_.window().value("bookmarkGroup").toVariant().toStringList();
    bookmarkAccounts_ = new QComboBox;
    bookmarkAccounts_->setObjectName("bookmarkAccounts");
    bookmarkAccounts_->setAccessibleName("按收藏账号筛选");
    bookmarkAccounts_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    bookmarkAccounts_->setMinimumContentsLength(8);
    row->leading->addWidget(bookmarkAccounts_, 1);
    bookmarkMode_ = new Style::Segments(QStringList() << "或 · 任一" << "且 · 全部");
    bookmarkMode_->setObjectName("bookmarkMode");
    bookmarkMode_->setCurrentIndex(settings_.window().value("bookmarkAll").toBool() ? 1 : 0);
    bookmarkMode_->setToolTip("或显示任一所选账号收藏的作品，且只显示所选账号都收藏的作品。");
    row->trailing->addWidget(bookmarkMode_);
    bookmarkManage_ = Style::button("多选与同步");
    bookmarkManage_->setObjectName("bookmarkManage");
    row->trailing->addWidget(bookmarkManage_);
    bookmarkNote_ = Style::label("", Style::Text::Note);
    bookmarkNote_->setWordWrap(true);
    bookmarkNote_->setTextFormat(Qt::PlainText);
    layout->addWidget(bookmarkNote_);
    connect(bookmarkAccounts_, &QComboBox::currentIndexChanged, this, [this]()
    {
        bookmarkChoice_ = bookmarkAccounts_->currentData().toString();
        refreshGallery();
    });
    connect(bookmarkMode_, &Style::Segments::currentIndexChanged, this, [this]()
    {
        refreshGallery();
    });
    connect(bookmarkManage_, &QPushButton::clicked, this, &MainWindow::manageBookmarks);
    connect(accounts_, &AccountDialog::currentChanged, this, [this]()
    {
        if (scope_ == "heart")
        {
            refreshGallery(gallery_->selected());
        }
    });
    return bar;
}

QString MainWindow::bookmarkFilter()
{
    const auto accounts = library_.accounts().list();
    const QSignalBlocker block(bookmarkAccounts_);
    bookmarkAccounts_->clear();
    bookmarkAccounts_->addItem("全部账号", QString());
    QStringList available;
    for (const auto &account : accounts)
    {
        bookmarkAccounts_->addItem(account.label(), account.uid);
        available << account.uid;
    }
    bookmarkGroup_.removeIf([&](const QString &uid)
    {
        return !available.contains(uid);
    });
    if (bookmarkGroup_.size() > 1)
    {
        bookmarkAccounts_->addItem(QString("已选 %1 个账号").arg(bookmarkGroup_.size()), "group");
    }
    bookmarkAccounts_->setCurrentIndex(qMax(0, bookmarkAccounts_->findData(bookmarkChoice_)));
    bookmarkChoice_ = bookmarkAccounts_->currentData().toString();
    bookmarkManage_->setText(accounts.isEmpty() ? "添加账号" : "多选与同步");
    bookmarkAccounts_->setEnabled(!accounts.isEmpty());

    auto &tasks = findChild<Engine *>()->tasks;
    QStringList filters, labels;
    int verified = 0;
    QString status;
    for (const auto &account : accounts)
    {
        if (bookmarkChoice_ == "group" ? !bookmarkGroup_.contains(account.uid)
            : !bookmarkChoice_.isEmpty() && bookmarkChoice_ != account.uid)
        {
            continue;
        }
        filters << "bookmark:" + account.uid;
        labels << account.label();
        const bool live = library_.accounts().active(library_.accounts().session(account.uid));
        const auto state = tasks.bookmarkStatus(account.uid);
        verified += int(state.contains("verified"));
        status = bookmarkProgress(tasks, state, live) + " · 上次检查 " + timeText(state.value("checked").toInteger());
    }
    bookmarkMode_->setEnabled(filters.size() > 1);
    bookmarkAccounts_->setToolTip(labels.join("\n").toHtmlEscaped());
    if (filters.isEmpty())
    {
        bookmarkNote_->setText("添加账号后，后台会分批同步公开和非公开收藏。原有本地星标可在「整理」中查看。");
        return QString();
    }
    if (filters.size() > 1)
    {
        status = QString("已完整核对 %1/%2 个账号 · ").arg(verified).arg(filters.size())
            + (bookmarkMode_->currentIndex() ? "只显示共同收藏" : "合并收藏，同一作品只显示一次");
    }
    bookmarkNote_->setText(status + " · 筛选仅读取本地记录");
    // 复用图库的条件解析和缓存，切换账号不改变登录身份，也不创建网络任务。
    return bookmarkMode_->currentIndex() ? filters.join(" AND ") : filters.join(" OR ");
}

void MainWindow::manageBookmarks()
{
    const auto accounts = library_.accounts().list();
    if (accounts.isEmpty())
    {
        accounts_->manage();
        refreshGallery();
        return;
    }
    auto *engine = findChild<Engine *>();
    auto &tasks = engine->tasks;
    QDialog dialog(this);
    dialog.setWindowTitle("作品收藏 · 账号与同步");
    dialog.resize(940, 430);
    auto *column = new QVBoxLayout(&dialog);
    auto *help = Style::label("勾选要一起显示的账号。选中一行可暂停、恢复或核对该账号。同步仅读取收藏清单，不上传本地星标或下载原图。", Style::Text::Muted);
    help->setWordWrap(true);
    column->addWidget(help);
    QTableWidget table(int(accounts.size()), 6);
    table.setObjectName("bookmarkList");
    Style::setupPreview(table, QAbstractItemView::SingleSelection);
    table.setHorizontalHeaderLabels(QStringList() << "显示账号" << "已缓存" << "同步状态" << "上次检查"
        << "下次检查" << "定期完整核对");
    table.horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table.horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table.verticalHeader()->hide();
    column->addWidget(&table, 1);
    int selected = 0;
    for (int i = 0; i < accounts.size(); ++i)
    {
        const auto &account = accounts.at(i);
        auto *item = new QTableWidgetItem(account.label());
        const bool checked = bookmarkChoice_.isEmpty() || bookmarkChoice_ == account.uid
            || (bookmarkChoice_ == "group" && bookmarkGroup_.contains(account.uid));
        item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
        table.setItem(i, 0, item);
        for (int cell = 1; cell < table.columnCount(); ++cell)
        {
            table.setItem(i, cell, new QTableWidgetItem);
        }
        if (bookmarkChoice_ == account.uid)
        {
            selected = i;
        }
    }
    table.setCurrentCell(selected, 0);
    auto *note = Style::label("所有账号合计每 30 秒最多读取 1 页，每页最多 48 件。默认每 30 分钟检查新增，每 7 天完整核对。完整核对也会排队，取消收藏不会删除本地文件。", Style::Text::Note);
    note->setWordWrap(true);
    column->addWidget(note);
    auto *row = new QHBoxLayout;
    column->addLayout(row);
    auto *pause = Style::button("暂停同步");
    auto *audit = Style::button("完整核对");
    auto *timing = Style::button("同步时间");
    auto *apply = Style::button("显示勾选账号", "", Style::Button::Primary);
    apply->setObjectName("applyBookmarkAccounts");
    row->addWidget(pause);
    row->addWidget(audit);
    row->addWidget(timing);
    row->addStretch();
    row->addWidget(apply);
    const auto actions = [&]()
    {
        const int i = table.currentRow();
        timing->setEnabled(i >= 0);
        if (i < 0)
        {
            pause->setEnabled(false);
            audit->setEnabled(false);
            return;
        }
        const auto state = tasks.bookmarkStatus(accounts.at(i).uid);
        const bool paused = state.value("paused").toBool();
        pause->setEnabled(true);
        pause->setText(paused ? "恢复同步" : "暂停同步");
        audit->setEnabled(!paused && !state.value("pass").toObject().value("full").toBool());
    };
    const auto reload = [&]()
    {
        const QSignalBlocker block(&table);
        for (int i = 0; i < accounts.size(); ++i)
        {
            const auto &uid = accounts.at(i).uid;
            const auto state = tasks.bookmarkStatus(uid);
            const bool active = library_.accounts().active(library_.accounts().session(uid));
            Query count(library_.database(), "SELECT count(*) FROM account_work WHERE uid=? AND bookmarked=1", uid);
            count.next();
            table.item(i, 1)->setText(QString::number(count.number()));
            table.item(i, 2)->setText(bookmarkProgress(tasks, state, active));
            table.item(i, 3)->setText(timeText(state.value("checked").toInteger()));
            table.item(i, 3)->setToolTip("上次完整核对 " + timeText(state.value("verified").toInteger()));
            table.item(i, 4)->setText(state.contains("pass") ? "本轮进行中" : timeText(state.value("next").toInteger()));
            table.item(i, 5)->setText(timeText(state.value("auditDue").toInteger()));
        }
        actions();
    };
    const auto change = [&](bool full)
    {
        const auto uid = accounts.at(table.currentRow()).uid;
        try
        {
            tasks.setBookmarkSync(uid, full || tasks.bookmarkStatus(uid).value("paused").toBool(), full);
            reload();
            refreshGallery(gallery_->selected());
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(&dialog, "未能修改同步", QString::fromUtf8(e.what()));
        }
    };
    connect(pause, &QPushButton::clicked, &dialog, [&]()
    {
        change(false);
    });
    connect(audit, &QPushButton::clicked, &dialog, [&]()
    {
        change(true);
    });
    connect(timing, &QPushButton::clicked, &dialog, [&]()
    {
        syncTiming(&dialog, tasks, accounts.at(table.currentRow()).uid);
        reload();
    });
    connect(engine, &Engine::changed, &dialog, reload);
    connect(&table, &QTableWidget::currentCellChanged, &dialog, actions);
    connect(apply, &QPushButton::clicked, &dialog, [&]()
    {
        QStringList ids;
        for (int i = 0; i < accounts.size(); ++i)
        {
            if (table.item(i, 0)->checkState() == Qt::Checked)
            {
                ids << accounts.at(i).uid;
            }
        }
        if (ids.isEmpty())
        {
            QMessageBox::information(&dialog, "显示账号", "请至少勾选一个账号。");
            return;
        }
        if (ids.size() > 1 && ids.size() < accounts.size())
        {
            bookmarkGroup_ = ids;
            bookmarkChoice_ = "group";
        }
        else
        {
            bookmarkChoice_ = ids.size() == 1 ? ids.first() : QString();
        }
        dialog.accept();
    });
    reload();
    if (dialog.exec() == QDialog::Accepted)
    {
        refreshGallery();
    }
}
