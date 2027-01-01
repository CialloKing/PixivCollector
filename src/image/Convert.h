#pragma once

#include "library/Animation.h"

namespace Ugoira
{
QStringList formats();
QStringList conversionFormats();
QStringList selectedFormats(const QJsonValue &value);
QStringList targets(const Media &asset, const QString &directory, const QString &format);
void convert(Database &db, const Media &asset, const QString &directory, const QString &format,
    const std::atomic_bool &stop, const QString &scratch = QString());
void convertDownload(Database &db, const Package &package, const Root &root, const QString &relative,
    const QJsonValue &formats, const std::atomic_bool &stop, const QString &scratch);
}
