#pragma once

#include "accounts/Accounts.h"
#include "accounts/Profiles.h"

#include <QDialog>
#include <QSet>
#include <functional>

class QLabel;
class QComboBox;
class QPushButton;
class QTableWidget;

class AccountDialog final : public QDialog
{
    Q_OBJECT

public:
    AccountDialog(Accounts &accounts, QWidget *parent);
    void manage();

signals:
    void filter(const QString &uid);
    void currentChanged(const QString &name, const QString &description);

private:
    void done(int result) override;
    void reload(const QString &select = QString());
    void updateActions();
    void login(const QString &uid);
    void background(const Account &account, bool logout);
    void run(const std::function<void()> &operation);
    Account selected() const;

    Accounts &accounts_;
    Profiles profiles_;
    QList<Account> rows_;
    QHash<QString, QString> messages_;
    QSet<QString> pending_;
    int clearing_ = 0;
    QTableWidget *table_;
    QLabel *notice_;
    QLabel *runtime_;
    QComboBox *method_;
    QPushButton *add_;
    QPushButton *login_;
    QPushButton *logout_;
    QPushButton *switch_;
    QPushButton *filter_;
    bool available_ = false;
};
