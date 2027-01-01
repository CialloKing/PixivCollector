#pragma once

#include "Library.h"

struct Statistics
{
    using Counts = QMap<QString, qint64>;
    struct Issue
    {
        QString kind;
        QString subject;
        QString detail;
    };

    qint64 works = 0;
    qint64 pages = 0;
    qint64 files = 0;
    qint64 bytes = 0;
    qint64 redundant = 0;
    qint64 received = 0;
    qint64 successful = 0;
    qint64 failed = 0;
    Counts days, months, years, artists, tags, formats, sizes, ratios, volumes, health;
    QList<Issue> issues;
    QList<QPair<qint64, QString>> recent, viewed, readable;
};

Statistics statistics(Library &library);
Statistics statistics(Library &library, const Gallery &gallery);
void recordVisit(Database &db, qint64 work);
