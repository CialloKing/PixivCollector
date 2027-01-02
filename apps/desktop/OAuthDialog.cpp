#include "OAuthDialog.h"
#include "OAuthBrowser.h"
#include "LoginView.h"
#include "Style.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

OAuthDialog::OAuthDialog(QWidget *parent, Accounts &accounts, const QString &uid, const Profiles &profiles)
    : QDialog(parent)
{
    setWindowTitle("登录 Pixiv · OAuth 2.0");
    setMinimumWidth(490);
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(22, 20, 22, 20);
    column->setSpacing(14);
    auto *form = new QFormLayout;
    auto *method = new QComboBox;
    method->addItems(QStringList() << "系统浏览器授权（PKCE）" << "使用已有的刷新令牌");
    form->addRow("授权方式", method);
    auto *preset = new QComboBox;
    preset->setObjectName("oauthPreset");
    preset->addItems(QStringList() << "Pixiv Android（公开参数）" << "自定义客户端");
    form->addRow("客户端", preset);
    auto *client = new QLineEdit(qEnvironmentVariable("PIXIVCOLLECTOR_OAUTH_CLIENT_ID"));
    if (!client->text().isEmpty() && client->text() != OAuthGrant::androidId)
    {
        preset->setCurrentIndex(1);
    }
    client->setObjectName("oauthClientId");
    client->setPlaceholderText("获准访问 Pixiv App API 的客户端 ID");
    client->setMaxLength(256);
    form->addRow("Client ID", client);
    const auto field = [form](const QString &label, const QString &hint)
    {
        auto *input = new QLineEdit;
        input->setPlaceholderText(hint);
        input->setEchoMode(QLineEdit::Password);
        input->setMaxLength(4096);
        form->addRow(label, input);
        return input;
    };
    auto *secret = field("Client Secret", "仅在自己的客户端要求时填写");
    auto *refresh = field("Refresh Token", "仅使用本人为该客户端授权的刷新令牌");
    column->addLayout(form);
    auto *help = Style::label("", Style::Text::Note);
    help->setWordWrap(true);
    column->addWidget(help);
    auto *status = Style::label("", Style::Text::Muted);
    status->setObjectName("oauthStatus");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    column->addWidget(status);
    auto *actions = new QHBoxLayout;
    auto *web = new QPushButton("改用网页登录");
    web->setObjectName("oauthUseWeb");
    web->setEnabled(LoginView::available());
    web->setAutoDefault(false);
    actions->addWidget(web);
    auto *cancel = new QPushButton("取消");
    auto *start = Style::button("", "", Style::Button::Primary);
    start->setObjectName("oauthStart");
    start->setDefault(true);
    actions->addStretch();
    actions->addWidget(cancel);
    actions->addWidget(start);
    column->addLayout(actions);
    const auto update = [=]()
    {
        const bool browser = method->currentIndex() == 0;
        const bool custom = preset->currentIndex() == 1;
        form->setRowVisible(client, custom);
        form->setRowVisible(secret, custom);
        form->setRowVisible(refresh, !browser);
        help->setText(!browser ? "刷新授权由当前 Windows 用户加密保存。请勿填写密码或其他应用的密钥。"
            : custom ? "请使用已获准的客户端，确认登记的本机回调地址和端口与此电脑的设置一致。"
            : "此预设只使用公开参数。Pixiv 可能不支持返回本机。若浏览器提示打开其他应用或没有返回，可立即改用网页登录。");
        start->setText(browser ? "打开浏览器授权" : "验证并登录");
        status->setText(uid.isEmpty() ? QString() : "请登录 UID " + uid);
    };
    connect(method, &QComboBox::currentIndexChanged, this, update);
    connect(preset, &QComboBox::currentIndexChanged, this, update);
    update();
    connect(web, &QPushButton::clicked, this, [this]()
    {
        webRequested = true;
        reject();
    });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    const auto busy = [=](bool active)
    {
        method->setDisabled(active);
        preset->setDisabled(active);
        client->setDisabled(active);
        start->setDisabled(active);
        secret->setDisabled(active);
        refresh->setDisabled(active);
    };
    const auto failed = [=](const QString &reason)
    {
        busy(false);
        status->setText(reason);
    };
    const auto exchange = [=, this, &accounts](const OAuthGrant &grant, const OAuthCode &code)
    {
        // 只有拿到本次授权才开始核验。每次重试都要新建验证，避免沿用上次已取消的代次。
        Verification request;
        try
        {
            request = accounts.begin(uid);
        }
        catch (const std::exception &e)
        {
            failed(QString::fromUtf8(e.what()));
            return;
        }
        auto *auth = OAuth::create(accounts, request, profiles, this);
        connect(this, &QDialog::finished, auth, [&accounts, request]()
        {
            accounts.cancel(request);
        });
        connect(auth, &OAuth::finished, this, [this, auth, failed](const QString &actual, const QString &text)
        {
            if (actual.isEmpty())
            {
                auth->deleteLater();
                failed(text);
                return;
            }
            message = text;
            verified = actual;
            accept();
        });
        status->setText("正在核对 Pixiv 授权…");
        auth->login(grant, code);
    };
    connect(start, &QPushButton::clicked, this, [=, this]()
    {
        OAuthGrant grant;
        grant.clientId = OAuthGrant::androidId;
        if (preset->currentIndex() == 1)
        {
            grant.clientId = client->text().trimmed();
            grant.clientSecret = secret->text().trimmed();
        }
        const bool browser = method->currentIndex() == 0;
        if (!browser)
        {
            grant.refreshToken = refresh->text().trimmed();
        }
        if (!grant.valid(!browser))
        {
            status->setText("请核对客户端 ID 和授权信息。没有自己的客户端配置时，请选择网页登录。");
            return;
        }
        busy(true);
        secret->clear();
        refresh->clear();
        if (!browser)
        {
            exchange(grant, OAuthCode());
            return;
        }
        auto *callback = new OAuthBrowser(this);
        connect(callback, &OAuthBrowser::completed, this, [=](const OAuthCode &code)
        {
            callback->deleteLater();
            if (code.code.isEmpty())
            {
                failed("未获得 Pixiv 授权。请重试或改用网页登录。");
                return;
            }
            exchange(grant, code);
        });
        const auto port = qEnvironmentVariable("PIXIVCOLLECTOR_OAUTH_PORT").toUShort();
        const auto url = callback->start(grant.clientId, port);
        if (url.isEmpty() || !QDesktopServices::openUrl(url))
        {
            callback->close();
            callback->deleteLater();
            failed(url.isEmpty() ? "无法监听本机回调端口，请检查端口设置或改用网页登录。"
                                 : "无法打开系统浏览器，请检查默认浏览器或改用网页登录。");
            return;
        }
        QTimer::singleShot(300000, callback, [callback, failed]()
        {
            callback->close();
            callback->deleteLater();
            failed("五分钟内未收到回调。请重试或改用网页登录。");
        });
        status->setText("请在浏览器中完成授权。若无法返回，可直接改用网页登录，无需等待五分钟超时。");
    });
}
