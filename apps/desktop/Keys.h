#pragma once

#include <QJsonObject>
#include <functional>

class QWidget;

namespace Keys
{
void install(QWidget *owner, const QJsonObject &bindings, bool reading, std::function<void(QString)> invoke);
void edit(QWidget *parent, QJsonObject &bindings);
QString conflict(const QJsonObject &bindings);
}
