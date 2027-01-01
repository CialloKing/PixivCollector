#pragma once

#include "database/Database.h"

#include <QLockFile>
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
};

struct Gallery
{
    QList<Card> cards;
    qint64 files = 0;
    qint64 bytes = 0;
};

QString fileStamp(const QString &path);
QString directoryIdentity(const QString &path);
qint64 assignWork(Database &db, const QString &pid, int page, qint64 localId = 0);

class Library
{
public:
    explicit Library(const QString &path);
    ~Library();

    QString databasePath() const;
    QString thumbnailPath() const;
    QList<Root> roots();
    qint64 addRoot(const QString &path, const QString &pattern = QString());
    void relocate(qint64 root, const QString &path);
    void setDefault(qint64 root);
    Gallery gallery(bool pendingOnly = false);
    QList<Location> locations(qint64 work);
    qint64 confirm(qint64 file, const QString &pid, int page);

private:
    QString validateRoot(const QString &path, qint64 except = 0);
    QString path_;
    QLockFile lock_;
    std::unique_ptr<Database> db_;
};
