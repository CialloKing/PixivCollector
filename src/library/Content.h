#pragma once

#include "Library.h"

struct Reference
{
    qint64 work = 0;
    int page = -1;
    QString pid;
    QString artistId;
    QString source;
    QString versions;
    bool active = true;

    bool operator==(const Reference &) const = default;
};

struct Copy
{
    Location file;
    qint64 content = 0;
    QString format;
    QList<Reference> refs;

    int activeCount() const;
    bool operator==(const Copy &) const = default;
};

QString fileDigest(const QString &path);
bool verified(const Location &file);
void pinLocation(Database &db, qint64 file);
QList<Copy> copies(Database &db, qint64 content);
QList<qint64> duplicateContents(Database &db);
QString exclusionReason(Database &db, const QString &pid, const QString &artist, int page);
