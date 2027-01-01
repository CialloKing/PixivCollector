#pragma once

#include "library/Animation.h"

namespace Ugoira
{
QStringList formats();
QStringList targets(const Media &asset, const QString &directory, const QString &format);
void convert(Database &db, const Media &asset, const QString &directory, const QString &format,
    const std::atomic_bool &stop, const QString &scratch = QString());
}
