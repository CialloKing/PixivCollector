#pragma once

#include "core/Settings.h"

int serveMcp(QStringList args, QString config);
QJsonObject queryLibrary(const QString &path, const QString &tool, const QJsonObject &args);
QJsonObject runCommand(QJsonObject request, const Settings &settings);
