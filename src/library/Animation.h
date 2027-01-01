#pragma once

#include "Media.h"
#include "image/Ugoira.h"

namespace Ugoira
{
struct Package
{
    Media media;
    Animation animation;
};

QString hash(const QByteArray &data);
Location table(const Media &media);
Location cover(const Media &media);
Animation load(const Media &media, const std::atomic_bool *stop = nullptr);
Package save(Database &db, const Root &root, const QString &pid, const QString &relative,
    const QByteArray &zip, const QByteArray &timeline, const QString &source, const std::atomic_bool *stop = nullptr,
    QJsonObject embedded = QJsonObject());
}
