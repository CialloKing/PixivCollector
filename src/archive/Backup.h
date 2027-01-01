#pragma once

#include "library/Library.h"
#include <QDate>

QString backupFolder(const Library &library);
QString dailyBackup(Library &library, QDate date);
QString dailyBackup(Database &db, const QString &folder, bool create, QDate date);
QString saveSnapshot(Database &db, const QString &target);
QString restoreSnapshot(const QString &snapshot, const QString &target);
QString validateLibrary(Database &db);
void exportPersonal(Library &library, const QString &target);
QString importPersonal(Library &library, const QString &source);
struct ScanControl;
QString rebuildLibrary(const QString &target, const QStringList &roots, ScanControl &control);
