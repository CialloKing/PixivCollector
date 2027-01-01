#pragma once

#include "database/Database.h"
#include "accounts/Accounts.h"
#include "core/Settings.h"

#include <QFuture>
#include <QLockFile>
#include <QJsonObject>
#include <QMap>
#include <QList>
#include <QSize>

struct Root
{
    qint64 id = 0;
    QString path;
    QString identity;
    QString pattern;
    QString state;
    QString message;
    bool writable = false;
    bool online = false;
    qint64 freeBytes = -1;
};

struct Location
{
    qint64 id = 0;
    QString root;
    QString identity;
    QString relative;
    QString stamp;
    QString status;
    QString hash;
    QSize size;
    qint64 bytes = 0;
    int page = -1;
    QString evidence;
    QString metadata;

    QString path() const;
    bool available() const;
    bool operator==(const Location &) const = default;
};

struct Marks
{
    bool favorite = false;
    bool hidden = false;
    int rating = 0;
    QString color;
    QString note;
    QStringList tags;
    QStringList categories;
    qint64 revision = 0;

    QString encode() const;
    static Marks decode(const QString &data, qint64 revision);
};

struct TagEntry
{
    QString translation;
    QStringList aliases;
};

struct Origin
{
    QString uid;
    QString name;
    QString entry;
    qint64 lastSeen = 0;
    std::optional<bool> bookmarked;
    QString visibility;
    std::optional<bool> following;
};

struct Card
{
    qint64 id = 0;
    QString pid;
    QString title;
    QString artist;
    int pages = 0;
    int files = 0;
    bool pending = false;
    Location cover;
    qint64 added = 0;
    qint64 bytes = 0;
    int highest = -1;
    int present = 0;
    Marks marks;
    QJsonObject source;
    QStringList tags;
    QStringList translations;
    QStringList aliases;
    QStringList pastTags;
    QList<Origin> origins;
    QStringList versions;
    bool animated = false;

    int total() const;
    bool incomplete() const;
    bool bookmarked(const QString &uid = QString()) const;
    QString link() const;
    QString name() const;
};

struct Gallery
{
    QList<Card> cards;
    qint64 files = 0;
    qint64 bytes = 0;
    QMultiHash<qint64, QPair<QString, qint64>> shared;

    void recount();
};

enum class Operation
{
    Mark, Rename, Move, Copy, Export
};

struct Change
{
    Operation operation = Operation::Mark;
    qint64 work = 0;
    Marks original;
    Marks updated;
    QString label;
    Location source;
    Location target;
    QString issue;
    int references = 0;
    QByteArray manifest;

    bool undoable() const;
};

QString fileStamp(const QString &path);
Location readLocation(const Query &row);
QString directoryIdentity(const QString &path);
qint64 assignWork(Database &db, const QString &pid, int page, qint64 localId = 0);
void saveSource(Database &db, qint64 work, const QString &pid, const QJsonObject &source);
void carryLocalMarks(Database &db, qint64 file, qint64 work);

struct ScanControl;

class Library
{
public:
    class LockError : public std::runtime_error
    {
    public:
        using std::runtime_error::runtime_error;
    };

    enum class Backup
    {
        Wait, Background
    };
    explicit Library(const QString &path, const Settings *settings = nullptr, Backup mode = Backup::Wait);
    QFuture<QString> daily;
    ~Library();

    QString databasePath() const;
    Database &database()
    {
        return *db_;
    }
    Accounts &accounts()
    {
        return *accounts_;
    }
    QString thumbnailPath() const;
    QString backupWarning;
    // 仅由持锁实例的事件线程登记，桌面与命令行共用一个可暂停的维护任务。
    ScanControl *maintenance = nullptr;
    const Settings *settings() const
    {
        return settings_;
    }
    QList<Root> roots();
    qint64 addRoot(const QString &path, const QString &pattern = QString());
    void relocate(qint64 root, const QString &path);
    QString validateRoot(const QString &path, qint64 except = 0);
    void setDefault(qint64 root);
    Gallery gallery(bool pendingOnly = false);
    QList<Location> locations(qint64 work);
    qint64 confirm(qint64 file, const QString &pid, int page);
    void setMarks(qint64 work, const Marks &value);
    QMap<QString, TagEntry> dictionary();
    void defineTag(const QString &tag, const TagEntry &entry);
    QMap<QString, QString> collections();
    void saveCollection(const QString &name, const QString &expression);
    void removeCollection(const QString &name);
    QList<Change> plan(const QList<Card> &cards, Operation operation, const QString &argument);
    Change apply(const Change &change);

private:
    QString path_;
    const Settings *settings_;
    QLockFile lock_;
    std::unique_ptr<Database> db_;
    std::unique_ptr<Accounts> accounts_;
};
