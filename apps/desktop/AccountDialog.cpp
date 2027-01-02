#include "components/Feedback.h"
#include "components/Views.h"
#include "AccountDialog.h"
#include "LoginView.h"
#include "OAuthDialog.h"
#include "Style.h"

#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace
{
const QString remote = "未撤销 Pixiv 远端会话。";

// 返回、Esc 和关闭按钮走同一条取消路径。清理完成前保留浏览器控件。
class LoginDialog final : public QDialog
{
public:
    LoginDialog(QWidget *parent, Accounts &accounts, const Verification &login, const Profiles &profiles)
        : QDialog(parent), accounts_(accounts), login_(login), profiles_(profiles)
    {
        setWindowTitle("登录 Pixiv");
        resize(760, 720);
        auto *column = new QVBoxLayout(this);
        status_ = Style::label("accounts.pixiv.net · 正在准备独立的浏览器配置…", Style::Text::Muted);
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        column->addWidget(status_);
        view_ = new LoginView(this);
        column->addWidget(view_, 1);
        auto *actions = new QHBoxLayout;
        if (!login.expectedUid.isEmpty())
        {
            auto *expected = Style::label("请登录 UID " + login.expectedUid, Style::Text::Note);
            expected->setTextFormat(Qt::PlainText);
            actions->addWidget(expected);
        }
        actions->addStretch();
        auto *cancel = new QPushButton("取消");
        auto *check = Style::button("核对身份", "", Style::Button::Primary);
        actions->addWidget(cancel);
        actions->addWidget(check);
        column->addLayout(actions);
        connect(cancel, &QPushButton::clicked, this, &LoginDialog::reject);
        connect(check, &QPushButton::clicked, view_, &LoginView::checkIdentity);
        connect(view_, &LoginView::status, status_, &QLabel::setText);
        // 必须先离开 WebView2 的 COM 回调，再结束模态事件循环并销毁窗口。
        connect(view_, &LoginView::identity, this, [this](const QString &uid, const QString &name)
        {
            if (closing_)
            {
                return;
            }
            try
            {
                const auto item = accounts_.verify(login_, uid, name);
                verified = uid;
                message = profiles_.remember(item) ? "已验证 " + item.label() + "。"
                    : "已登录，但未能保存本机恢复绑定，下次启动需重新登录。";
                accept();
            }
            catch (const std::exception &e)
            {
                message = QString::fromUtf8(e.what());
                reject();
            }
        }, Qt::QueuedConnection);
        connect(view_, &LoginView::failed, this, [this](const QString &reason)
        {
            if (!closing_)
            {
                message = reason;
                reject();
            }
        }, Qt::QueuedConnection);
        connect(view_, &LoginView::cleared, this, &LoginDialog::finishCancel, Qt::QueuedConnection);
        QTimer::singleShot(0, this, [this]()
        {
            if (!closing_)
            {
                view_->start(profiles_.folder(login_.profile), LoginView::Login);
            }
        });
    }

    QString message = "已取消登录。";
    QString verified;

private:
    void reject() override
    {
        if (closing_)
        {
            return;
        }
        closing_ = true;
        accounts_.cancel(login_);
        status_->setText("正在清理本次登录的浏览数据…");
        view_->discard();
        QTimer::singleShot(20000, this, [this]()
        {
            finishCancel(false);
        });
    }

    void finishCancel(bool ok)
    {
        if (!ok)
        {
            message += " 未能确认本机清理结果。";
        }
        QDialog::reject();
    }

    Accounts &accounts_;
    Verification login_;
    Profiles profiles_;
    LoginView *view_;
    QLabel *status_;
    bool closing_ = false;
};
}

AccountDialog::AccountDialog(Accounts &accounts, QWidget *parent) : QDialog(parent), accounts_(accounts)
{
    setObjectName("accounts");
    setWindowTitle("Pixiv 账号");
    resize(740, 450);
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(20, 18, 20, 18);
    column->setSpacing(12);
    auto *header = new QHBoxLayout;
    header->addWidget(Style::label("Pixiv 账号", Style::Text::Heading));
    header->addStretch();
    header->addWidget(new QLabel("登录方式"));
    method_ = new QComboBox;
    method_->setObjectName("loginMethod");
    method_->addItems(QStringList() << "OAuth 登录" << "网页登录");
    header->addWidget(method_);
    add_ = Style::button("添加账号", "add", Style::Button::Primary);
    add_->setObjectName("addAccount");
    header->addWidget(add_);
    column->addLayout(header);
    auto *help = Style::label("登录使用系统网络。切换账号仅影响后续新建的任务，图库和本地整理始终共享。", Style::Text::Note);
    help->setWordWrap(true);
    column->addWidget(help);
    runtime_ = Style::label("", Style::Text::Note);
    runtime_->setWordWrap(true);
    runtime_->setText("网页登录无法使用 WebView2。请检查程序旁的 WebView2Loader.dll 并"
        "<a href='https://developer.microsoft.com/microsoft-edge/webview2/'>安装微软 Evergreen 运行时</a>。离线图库仍可用。");
    runtime_->setTextFormat(Qt::RichText);
    runtime_->setOpenExternalLinks(true);
    runtime_->hide();
    column->addWidget(runtime_);
    table_ = new QTableWidget(0, 4);
    table_->setObjectName("accountList");
    table_->setHorizontalHeaderLabels(QStringList() << "默认" << "账号" << "本机状态" << "上次验证");
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table_->verticalHeader()->hide();
    Style::setupPreview(*table_);
    column->addWidget(table_, 1);
    notice_ = Style::label("", Style::Text::Muted);
    notice_->setWordWrap(true);
    notice_->setTextFormat(Qt::PlainText);
    column->addWidget(notice_);
    auto *actions = new QHBoxLayout;
    switch_ = new QPushButton("设为当前");
    switch_->setObjectName("switchAccount");
    filter_ = new QPushButton("查看来源作品");
    filter_->setObjectName("filterAccount");
    login_ = new QPushButton("重新登录");
    logout_ = new QPushButton("退出账号");
    auto *done = new QPushButton("完成");
    actions->addWidget(switch_);
    actions->addWidget(filter_);
    actions->addStretch();
    actions->addWidget(login_);
    actions->addWidget(logout_);
    actions->addWidget(done);
    column->addLayout(actions);

    connect(table_, &QTableWidget::itemSelectionChanged, this, &AccountDialog::updateActions);
    connect(method_, &QComboBox::currentIndexChanged, this, &AccountDialog::updateActions);
    connect(done, &QPushButton::clicked, this, &QDialog::accept);
    connect(add_, &QPushButton::clicked, this, [this]()
    {
        run([this]()
        {
            login(QString());
        });
    });
    connect(filter_, &QPushButton::clicked, this, [this]()
    {
        emit filter(selected().uid);
        accept();
    });
    connect(switch_, &QPushButton::clicked, this, [this]()
    {
        run([this]()
        {
            accounts_.select(selected().uid);
            reload();
        });
    });
    connect(login_, &QPushButton::clicked, this, [this]()
    {
        run([this]()
        {
            const auto item = selected();
            if (accounts_.active(accounts_.session(item.uid)))
            {
                background(item, false);
            }
            else
            {
                login(item.uid);
            }
        });
    });
    connect(logout_, &QPushButton::clicked, this, [this]()
    {
        run([this]()
        {
            const auto item = selected();
            if (Style::confirm(this, "退出本机账号",
                    "将清理此账号的本机授权和内置浏览数据，保留图库与作品来源。" + remote, QMessageBox::No, Style::Button::Danger))
            {
                background(item, true);
            }
        });
    });
    // 未使用过登录的图库无需启动 WebView2，换机后仅显示离线的账号和历史来源。
    QTimer::singleShot(0, this, [this]()
    {
        run([this]()
        {
            reload();
            const auto items = rows_;
            for (const auto &account : items)
            {
                if (profiles_.grant(account).valid() || (profiles_.remembered(account) && LoginView::available()))
                {
                    background(account, false);
                }
            }
        });
    });
}

void AccountDialog::run(const std::function<void()> &operation)
{
    try
    {
        operation();
    }
    catch (const std::exception &e)
    {
        notice_->setText(QString::fromUtf8(e.what()));
    }
}

void AccountDialog::done(int result)
{
    // 关闭主窗口会销毁浏览器，必须先等退出操作返回明确的清理结果。
    if (clearing_)
    {
        notice_->setText("正在清理本机浏览数据，请稍候。");
        return;
    }
    QDialog::done(result);
}

void AccountDialog::manage()
{
    available_ = LoginView::available();
    runtime_->setVisible(!available_);
    method_->setCurrentIndex(0);
    run([this]()
    {
        reload();
    });
    exec();
}

Account AccountDialog::selected() const
{
    return rows_.value(table_->currentRow());
}

void AccountDialog::updateActions()
{
    const auto item = selected();
    const bool exists = !item.uid.isEmpty();
    const bool live = accounts_.active(accounts_.session(item.uid));
    const bool idle = exists && !pending_.contains(item.uid);
    switch_->setEnabled(exists && !item.selected);
    filter_->setEnabled(exists && !clearing_);
    login_->setText(live ? "核对会话" : "重新登录");
    const bool canLogin = method_->currentIndex() == 0 || available_;
    add_->setEnabled(canLogin);
    login_->setEnabled(idle && (live ? (accounts_.oauth(accounts_.session(item.uid)) != nullptr || available_) : canLogin));
    const auto folder = profiles_.folder(item.profile);
    logout_->setEnabled(idle && (live || (!folder.isEmpty() && (QDir(folder).exists() || QFileInfo::exists(folder + ".binding")))));
    notice_->setText(exists ? messages_.value(item.uid, "验证账号身份后才能联网。")
                            : "还没有账号。可直接使用本地图库，或添加账号登录 Pixiv。");
}

void AccountDialog::reload(const QString &select)
{
    const auto uid = select.isEmpty() ? selected().uid : select;
    rows_ = accounts_.list();
    const QSignalBlocker block(table_);
    table_->setRowCount(int(rows_.size()));
    int selection = 0;
    for (int i = 0; i < rows_.size(); ++i)
    {
        const auto &item = rows_.at(i);
        const bool live = accounts_.active(accounts_.session(item.uid));
        const auto state = pending_.contains(item.uid) ? "处理中" : !live ? "需登录"
            : accounts_.oauth(accounts_.session(item.uid)) ? "已登录 · OAuth" : "已登录 · 网页";
        const auto date = QDateTime::fromMSecsSinceEpoch(item.verifiedAt).toString("yyyy-MM-dd HH:mm");
        table_->setItem(i, 0, new QTableWidgetItem(item.selected ? "当前" : ""));
        table_->setItem(i, 1, new QTableWidgetItem(item.label()));
        table_->setItem(i, 2, new QTableWidgetItem(state));
        table_->setItem(i, 3, new QTableWidgetItem(date));
        if (item.selected)
        {
            emit currentChanged(live ? (item.name.isEmpty() ? item.uid : item.name) : QString(state),
                item.label() + " · " + state);
        }
        if (item.uid == uid || (uid.isEmpty() && item.selected))
        {
            selection = i;
        }
    }
    if (!rows_.isEmpty())
    {
        table_->selectRow(selection);
    }
    updateActions();
}

void AccountDialog::login(const QString &uid)
{
    auto request = accounts_.begin(uid);
    const auto showResult = [&](const QString &verified, const QString &message)
    {
        const auto focus = verified.isEmpty() ? uid : verified;
        messages_[focus] = message;
        reload(focus);
        notice_->setText(message);
    };
    if (method_->currentIndex() == 0)
    {
        OAuthDialog dialog(this, accounts_, request, profiles_);
        dialog.exec();
        accounts_.cancel(request);
        if (!dialog.webRequested)
        {
            showResult(dialog.verified, dialog.message);
            return;
        }
        method_->setCurrentIndex(1);
        request = accounts_.begin(uid);
    }
    if (!profiles_.forget(request.profile))
    {
        accounts_.cancel(request);
        notice_->setText("无法重置本机恢复绑定，请检查账号目录权限。");
        return;
    }
    LoginDialog dialog(this, accounts_, request, profiles_);
    dialog.exec();
    showResult(dialog.verified, dialog.message);
}

void AccountDialog::background(const Account &account, bool logout)
{
    const auto uid = account.uid;
    if (pending_.contains(uid))
    {
        return;
    }
    const auto folder = profiles_.folder(account.profile);
    if (logout && !folder.isEmpty() && !QDir(folder).exists())
    {
        accounts_.signOut(uid);
        messages_[uid] = (profiles_.forget(account.profile) ? QString("已清理本机授权。") : QString("本机授权清理失败。")) + remote;
        reload(uid);
        return;
    }
    const auto grant = profiles_.grant(account);
    if (!logout && grant.valid())
    {
        const auto check = accounts_.begin(uid);
        pending_.insert(uid);
        messages_[uid] = "正在核对 OAuth 授权…";
        auto *auth = OAuth::create(accounts_, check, profiles_, this);
        connect(auth, &OAuth::finished, this, [this, auth, uid](const QString &actual, const QString &reason)
        {
            if (actual.isEmpty() && auth->parent())
            {
                auth->deleteLater();
            }
            pending_.remove(uid);
            messages_[uid] = reason;
            run([this]()
            {
                reload();
            });
        }, Qt::SingleShotConnection);
        auth->login(grant);
        reload();
        return;
    }
    if (!logout && accounts_.oauth(accounts_.session(uid)))
    {
        messages_[uid] = "本机未保存刷新授权，退出后可重新登录。";
        reload(uid);
        return;
    }
    Verification request;
    bool forgotten = false;
    if (logout)
    {
        accounts_.signOut(uid);
        forgotten = profiles_.forget(account.profile);
        ++clearing_;
    }
    else
    {
        request = accounts_.begin(uid);
    }
    pending_.insert(uid);
    messages_[uid] = logout ? "正在清理本机登录数据…" : "正在核对网页身份…";
    run([this]()
    {
        reload();
    });
    auto *view = new LoginView(this);
    view->hide();
    auto *timer = new QTimer(view);
    const auto finish = [this, view, timer, uid, request, logout, forgotten](
        QString reason, const QString &actual = QString(), const QString &name = QString())
    {
        if (!timer->isActive())
        {
            return;
        }
        timer->stop();
        view->deleteLater();
        pending_.remove(uid);
        if (logout)
        {
            --clearing_;
            if (!forgotten)
            {
                reason += " 恢复绑定清理失败。";
            }
            reason += " " + remote;
        }
        else if (actual.isEmpty())
        {
            accounts_.cancel(request);
        }
        else
        {
            try
            {
                accounts_.verify(request, actual, name);
                reason = "已确认此账号的网页身份。";
            }
            catch (const std::exception &e)
            {
                reason = QString::fromUtf8(e.what());
            }
        }
        messages_[uid] = reason;
        run([this]()
        {
            reload();
        });
    };
    connect(view, &LoginView::identity, view, [finish](const QString &actual, const QString &name)
    {
        finish(QString(), actual, name);
    }, Qt::QueuedConnection);
    connect(view, &LoginView::failed, view, [finish](const QString &reason)
    {
        finish(reason);
    }, Qt::QueuedConnection);
    connect(view, &LoginView::cleared, view, [finish](bool ok)
    {
        finish(ok ? "已清理本机浏览数据。" : "本机浏览数据未清理，请检查运行时后重试退出。");
    }, Qt::QueuedConnection);
    connect(timer, &QTimer::timeout, this, [finish, logout]()
    {
        finish(logout ? "清理超时，本机结果未确认。" : "验证超时，请检查系统网络后重试。");
    });
    timer->start(30000);
    view->start(folder, logout ? LoginView::Logout : LoginView::Restore);
}
