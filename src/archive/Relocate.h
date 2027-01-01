#pragma once

#include "library/Scan.h"
#include "library/Library.h"

enum class RootAction
{
    Backup, Move, Remap
};

QString transferRoot(const QString &database, const Root &source, const Root &target,
    RootAction action, ScanControl &control, qint64 capacity = -1);
