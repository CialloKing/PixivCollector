#pragma once

#include <QJsonObject>
#include <QStringList>

struct Input
{
    QJsonObject pages;
    QStringList messages;
};

Input parseInput(const QString &text, bool artists = false);
QString targetName(const QString &pattern, const QJsonObject &work, const QJsonObject &page,
                   const QString &today);
inline constexpr auto defaultPattern = "{artist_name} (UID{artist_id})/{pid}_p{page}.{ext}";
