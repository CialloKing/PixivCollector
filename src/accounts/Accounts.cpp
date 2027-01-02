#include "Accounts.h"
#include "database/Database.h"
#include "library/Recognition.h"

#include <QDateTime>

QString Account::label() const
{
    return name.isEmpty() ? "UID " + uid : name + " · " + uid;
}

QList<Account> Accounts::list() const
{
    Query row(db_, "SELECT uid,name,profile,verified_at,selected FROM account ORDER BY rowid");
    QList<Account> result;
    while (row.next())
    {
        Account item;
        item.uid = row.text();
        item.name = row.text(1);
        item.profile = row.text(2);
        item.verifiedAt = row.number(3);
        item.selected = row.number(4);
        result << item;
    }
    return result;
}

void Accounts::select(const QString &uid)
{
    Transaction tx(db_);
    db_.script("UPDATE account SET selected=0 WHERE selected=1");
    Query(db_, "UPDATE account SET selected=1 WHERE uid=?", uid).next();
    if (!sqlite3_changes(db_.handle()))
    {
        throw std::invalid_argument("找不到该账号。");
    }
    tx.commit();
}

Verification Accounts::begin(const QString &uid)
{
    Verification login;
    login.attempt = QUuid::createUuid();
    if (uid.isEmpty())
    {
        login.profile = QUuid::createUuid().toString(QUuid::Id128);
    }
    else
    {
        Query row(db_, "SELECT profile FROM account WHERE uid=?", uid);
        if (!row.next())
        {
            throw std::invalid_argument("找不到该账号。");
        }
        login.expectedUid = uid;
        login.profile = row.text();
        live_.remove(uid);
        authorizations_.remove(uid);
    }
    pending_.insert(login.profile, login.attempt);
    return login;
}

void Accounts::cancel(const Verification &login)
{
    if (pending_.value(login.profile) == login.attempt)
    {
        pending_.remove(login.profile);
    }
}

Account Accounts::verify(const Verification &login, const QString &uid, const QString &name, std::shared_ptr<OAuth> oauth)
{
    if (login.attempt.isNull() || pending_.value(login.profile) != login.attempt)
    {
        throw std::runtime_error("本次验证已取消或失效。");
    }
    cancel(login);
    if (!validPid(uid) || (!login.expectedUid.isEmpty() && uid != login.expectedUid))
    {
        throw std::runtime_error("登录身份不符，请使用原账号重新登录。");
    }
    Transaction tx(db_);
    Query old(db_, "SELECT profile,name FROM account WHERE uid=?", uid);
    const bool exists = old.next();
    if (exists && old.text() != login.profile)
    {
        throw std::runtime_error("此账号已添加，请在列表中选择该账号重新验证。");
    }
    Account item;
    item.uid = uid;
    item.name = name.simplified().left(80);
    // 复查时可能只拿到 UID。仅在原账号和浏览器配置都吻合时沿用已知昵称。
    if (exists && item.name.isEmpty())
    {
        item.name = old.text(1);
    }
    item.profile = login.profile;
    item.verifiedAt = QDateTime::currentMSecsSinceEpoch();
    Query(db_, R"(
        INSERT INTO account(uid,name,profile,verified_at,selected)
        VALUES(?,?,?,?,NOT EXISTS(SELECT 1 FROM account WHERE selected=1))
        ON CONFLICT(uid) DO UPDATE SET name=excluded.name,verified_at=excluded.verified_at)",
        uid, item.name, item.profile, item.verifiedAt).next();
    item.selected = Query(db_, "SELECT 1 FROM account WHERE uid=? AND selected=1", uid).next();
    tx.commit();
    live_.insert(uid, login.attempt);
    if (oauth)
    {
        authorizations_.insert(uid, std::move(oauth));
    }
    return item;
}

OAuth *Accounts::oauth(const Session &session) const
{
    return active(session) ? authorizations_.value(session.uid).get() : nullptr;
}

void Accounts::signOut(const QString &uid)
{
    live_.remove(uid);
    authorizations_.remove(uid);
    Query row(db_, "SELECT profile FROM account WHERE uid=?", uid);
    if (row.next())
    {
        pending_.remove(row.text());
    }
}

Session Accounts::session(const QString &uid, bool paused) const
{
    Session result;
    result.uid = uid;
    if (!paused)
    {
        result.generation = live_.value(uid);
    }
    return result;
}

bool Accounts::active(const Session &session) const
{
    return !session.generation.isNull() && session.generation == live_.value(session.uid);
}

void Accounts::expire(const Session &session)
{
    // 旧请求的认证错误不能再让刚刚验证过的新会话掉线。
    if (active(session))
    {
        live_.remove(session.uid);
        authorizations_.remove(session.uid);
    }
}

void Accounts::observe(const Session &session, qint64 work, const Observation &source)
{
    if (!active(session))
    {
        throw std::runtime_error("该账号需要重新登录或请求已过期。");
    }
    // 来源只记录入口种类，避免将带临时授权参数的地址写进便携库。
    static const QStringList entries =
    {
        "作品", "画师", "搜索", "排行", "收藏", "关注", "关注新作", "订阅", "清单", "公开收藏监控", "全库更新", "收藏同步", "自动收藏"
    };
    if (!entries.contains(source.entry) || ((!source.artist.isEmpty() || source.following) && !validPid(source.artist)))
    {
        throw std::invalid_argument("来源或画师 ID 无效。");
    }
    // 发现作品时，来源、元数据与进度由外层事务一起提交。
    std::optional<Transaction> tx;
    if (sqlite3_get_autocommit(db_.handle()))
    {
        tx.emplace(db_);
    }
    Query row(db_, "SELECT artist_id FROM work WHERE id=? AND site='pixiv'", work);
    if (!row.next() || (!row.text().isEmpty() && !source.artist.isEmpty() && row.text() != source.artist))
    {
        throw std::invalid_argument("来源与作品不符。");
    }
    if (!source.artist.isEmpty() && row.text().isEmpty())
    {
        Query(db_, "UPDATE work SET artist_id=? WHERE id=?", source.artist, work).next();
    }
    const auto &uid = session.uid;
    Query(db_, R"(
        INSERT INTO account_work VALUES(?,?,nullif(?,-1))
        ON CONFLICT(uid,work_id) DO UPDATE SET bookmarked=coalesce(excluded.bookmarked,bookmarked))",
        uid, work, source.bookmarked ? int(*source.bookmarked) : -1).next();
    if (source.bookmarked == false)
    {
        Query(db_, "DELETE FROM bookmark_item WHERE uid=? AND work_id=?", uid, work).next();
    }
    if (source.following)
    {
        Query(db_, R"(
            INSERT INTO account_artist VALUES(?,?,?)
            ON CONFLICT(uid,artist) DO UPDATE SET following=excluded.following)",
            uid, source.artist, *source.following).next();
    }
    const auto now = QDateTime::currentMSecsSinceEpoch();
    Query(db_, R"(
        INSERT INTO work_origin VALUES(?,?,?,?,?)
        ON CONFLICT(uid,work_id,kind) DO UPDATE SET last_seen=excluded.last_seen)",
        uid, work, source.entry, now, now).next();
    if (tx)
    {
        tx->commit();
    }
}
