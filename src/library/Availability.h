#pragma once

#include "database/Database.h"
#include <QJsonObject>

struct Check
{
    qint64 work = 0;
    QString pid;
    QString state;
    QString evidence;
    qint64 checked = 0;
    qint64 lastGood = 0;
};

QList<Check> latestChecks(Database &db, const QString &uid);
void recordCheck(Database &db, const QString &uid, const QString &pid, int status, const QJsonObject &data);
