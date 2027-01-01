#pragma once

#include <QString>
#include <atomic>

struct ScanControl
{
    std::atomic_bool pause = false;
    std::atomic_int processed = 0;
    std::atomic_int skipped = 0;
};

struct ScanResult
{
    QString state;
    QString message;
    int failures = 0;
    int hits = 0;
    int conflicts = 0;
};

ScanResult previewPattern(const QString &path, const QString &pattern, ScanControl &control);
ScanResult scanRoot(const QString &database, qint64 id, bool full, ScanControl &control);
class Database;
QString findOrphans(Database &db, qint64 root, const QString &path, qint64 run, ScanControl &control);
