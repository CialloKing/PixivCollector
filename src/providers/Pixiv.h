#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QUrl>

namespace Pixiv
{
struct Batch
{
    QStringList ids;
    QMap<QString, int> ranks;
    QMap<QString, QString> artists;
    int next = 0;
    bool complete = false;
    QString warning;
    QString nextBookmark;
};

QString id(const QJsonValue &v);
QUrl request(const QString &entry, const QString &uid, const QJsonObject &options, int cursor);
Batch list(const QString &entry, const QJsonObject &options, const QJsonObject &reply, int cursor);
QJsonObject bookmarkSummary(const QJsonObject &item);
QJsonObject detail(const QString &pid, const QJsonObject &reply);
QJsonArray pages(const QJsonObject &work, const QJsonObject &reply);
bool image(const QUrl &url);
}
