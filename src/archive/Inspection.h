#pragma once

#include "library/Scan.h"
#include "database/Database.h"
#include <QJsonArray>

struct Inspection
{
    bool deep = false;
    bool manual = true;
    int rate = 0;
    qint64 resume = 0;
    qint64 retry = 0;
};

qint64 inspectLibrary(const QString &path, const Inspection &options, ScanControl &control);
QJsonArray findings(Database &db, qint64 run);
void repairManifest(Database &db, qint64 work);
