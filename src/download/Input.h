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
inline constexpr auto defaultPattern = "pixiv/{user}-{user_id}/{user}_pid{id_num}_{title}p{p_num}";
inline constexpr auto legacyPattern = "{artist_name} (UID{artist_id})/{pid}_p{page}.{ext}";
