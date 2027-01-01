#pragma once

#include "Library.h"

struct Media
{
    qint64 id = 0;
    qint64 work = 0;
    qint64 parent = 0;
    QString pid;
    QString kind;
    Location file;
    QJsonObject details;
    bool preferred = false;

    QString label() const;
};

QString checkedPath(const Root &root, const QString &relative);
Root writableRoot(Library &library);
void storeBytes(const QString &dest, const QByteArray &bytes);
qint64 recordMedia(Database &db, const Media &media, qint64 root);
void preferMedia(Database &db, const Media &media);
QList<Media> versions(Database &db, qint64 work = 0);
QList<Location> readingFiles(Library &library, qint64 work);
