#include "OAuthDialog.h"
#include "OAuthBrowser.h"
#include "Style.h"

#include <QComboBox>
#include <QDesktopServices>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

OAuthDialog::OAuthDialog(QWidget *parent, Accounts &accounts, const Verification &request, const Profiles &profiles)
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
    auto *client = new QLineEdit(qEnvironmentVariable("PIXIVCOLLECTOR_OAUTH_CLIENT_ID"));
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
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    column->addWidget(status);
    auto *actions = new QHBoxLayout;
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
        form->setRowVisible(refresh, !browser);
        help->setText(browser ? "需要 Pixiv 为此客户端启用本机回调。请在系统浏览器中确认账号和授权。没有客户端配置时，可在账号窗口选择「网页登录」。"
            : "应用将向 Pixiv 核对身份。刷新授权由当前 Windows 用户加密保存。请勿填写密码或其他应用的密钥。");
        start->setText(browser ? "打开浏览器授权" : "验证并登录");
        status->setText(request.expectedUid.isEmpty() ? QString() : "请登录 UID " + request.expectedUid);
    };
    connect(method, &QComboBox::currentIndexChanged, this, update);
    update();
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(start, &QPushButton::clicked, this, [=, this, &accounts]()
    {
        OAuthGrant grant;
        grant.clientId = client->text().trimmed();
        grant.clientSecret = secret->text().trimmed();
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
        method->setEnabled(false);
        client->setEnabled(false);
        start->setEnabled(false);
        secret->clear();
        secret->setEnabled(false);
        refresh->clear();
        refresh->setEnabled(false);
        auto *auth = new OAuth(accounts, request, profiles, this);
        connect(auth, &OAuth::finished, this, [this](const QString &uid, const QString &text)
        {
            message = text;
            verified = uid;
            done(uid.isEmpty() ? Rejected : Accepted);
        });
        if (!browser)
        {
            status->setText("正在核对 Pixiv 授权…");
            auth->login(grant);
            return;
        }
        auto *callback = new OAuthBrowser(this);
        auto *timeout = new QTimer(callback);
        timeout->setSingleShot(true);
        connect(timeout, &QTimer::timeout, this, [this]()
        {
            message = "浏览器授权超时，请重新登录。";
            reject();
        });
        connect(callback, &OAuthBrowser::completed, this, [this, auth, grant, status, timeout](const OAuthCode &code)
        {
            timeout->stop();
            if (code.code.isEmpty())
            {
                message = "未获得 Pixiv 授权。";
                reject();
                return;
            }
            status->setText("已收到授权，正在核对身份…");
            auth->login(grant, code);
        });
        const auto port = qEnvironmentVariable("PIXIVCOLLECTOR_OAUTH_PORT").toUShort();
        const auto url = callback->start(grant.clientId, port);
        if (url.isEmpty() || !QDesktopServices::openUrl(url))
        {
            message = "无法启动本机回调或系统浏览器，请检查端口和浏览器设置。";
            reject();
            return;
        }
        timeout->start(300000);
        status->setText("请在浏览器中完成授权。五分钟内未收到回调会自动取消。");
    });
}
