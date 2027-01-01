#pragma once

#include <QJsonObject>

struct Card;

namespace BatchDownloader
{
// Result 的 id 指向文件，idNum 才是整件作品的 PID。
QString pid(const QJsonObject &result, int &page);
QJsonObject source(const QJsonObject &result);
QJsonObject result(const QJsonObject &work, int page = 0);
QJsonObject animationInfo(const QJsonObject &work);
QString descriptionText(QString html);
QString exportResults(const QList<Card> &cards, const QString &target);
}
