#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>

namespace Rules
{
struct Decision
{
    int match = -1;
    QString reason;
    bool mayPass = false;
    bool mayFail = false;
};

const QMap<QString, QString> &fields();
const QStringList &operators();
const QStringList &modes();
void validate(const QJsonObject &preset);
QList<Decision> evaluate(const QJsonObject &preset, const QJsonObject &work, const QJsonArray &pages);
}
