#pragma once

#include <QHash>
#include <QUuid>
#include <memory>
#include <optional>

class Database;
class OAuth;

struct Account
{
    QString uid;
    QString name;
    QString profile;
    qint64 verifiedAt = 0;
    bool selected = false;

    QString label() const;
};

struct Verification
{
    QString expectedUid;
    QString profile;
    QUuid attempt;
};

struct Session
{
    QString uid;
    QUuid generation;
};

struct Observation
{
    QString entry;
    QString artist;
    std::optional<bool> bookmarked;
    std::optional<bool> following;
};

class Accounts
{
public:
    explicit Accounts(Database &db) : db_(db)
    {
    }

    QList<Account> list() const;
    void select(const QString &uid);
    Verification begin(const QString &uid = QString());
    void cancel(const Verification &login);
    Account verify(const Verification &login, const QString &uid, const QString &name,
        std::shared_ptr<OAuth> oauth = nullptr);
    OAuth *oauth(const Session &session) const;
    void signOut(const QString &uid);
    void expire(const Session &session);

    // 调度方始终传入原任务的账号和暂停状态。当前选中项只用于创建任务。
    Session session(const QString &uid, bool paused = false) const;
    bool active(const Session &session) const;
    void observe(const Session &session, qint64 work, const Observation &source);

private:
    Database &db_;
    QHash<QString, QUuid> pending_;
    QHash<QString, QUuid> live_;
    QHash<QString, std::shared_ptr<OAuth>> authorizations_;
};
