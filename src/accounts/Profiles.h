#pragma once

#include <QString>

struct Account;

class Profiles
{
public:
    Profiles();
    explicit Profiles(const QString &directory);

    QString folder(const QString &profile) const;
    bool remembered(const Account &account) const;
    bool remember(const Account &account) const;
    bool forget(const QString &profile) const;

private:
    QString root_;
};
