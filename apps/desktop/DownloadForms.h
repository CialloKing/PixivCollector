#pragma once

#include "scheduler/Engine.h"

class QPushButton;
class QLayout;
class QFormLayout;
class QLineEdit;

namespace DownloadForms
{
QPushButton *action(QLayout *row, const QString &name, const std::function<void()> &callback);
QJsonObject filters(QWidget *parent, Tasks &tasks, const QJsonObject &initial);
void network(QWidget *parent, Engine &engine, const Run &run);
QLineEdit *reviewField(QFormLayout *form, const QJsonObject &options);
void schedule(QWidget *parent, Tasks &tasks, Plan plan, qint64 id = 0);
void automation(QWidget *parent, Library &library, Engine &engine, bool artists);
void subscribe(QWidget *parent, Library &library, Tasks &tasks, const QString &uid = QString(),
    const QStringList &artists = QStringList());
qint64 create(QWidget *parent, Library &library, Tasks &tasks, Run previous = Run());
}
