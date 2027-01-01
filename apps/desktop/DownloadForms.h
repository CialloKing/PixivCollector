#pragma once

#include "scheduler/Engine.h"

class QPushButton;
class QLayout;

namespace DownloadForms
{
QPushButton *action(QLayout *row, const QString &name, const std::function<void()> &callback);
QJsonObject filters(QWidget *parent, Tasks &tasks, const QJsonObject &initial);
void network(QWidget *parent, Engine &engine, const Run &run);
qint64 create(QWidget *parent, Library &library, Tasks &tasks, Run previous = Run());
}
