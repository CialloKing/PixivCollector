#pragma once

#include "accounts/OAuth.h"
#include <QDialog>

class OAuthDialog final : public QDialog
{
public:
    OAuthDialog(QWidget *parent, Accounts &accounts, const Verification &request, const Profiles &profiles);

    QString message = "已取消登录。";
    QString verified;
    bool webRequested = false;
};
