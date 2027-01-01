#pragma once

#include "scheduler/Engine.h"
#include "Style.h"
#include <QCheckBox>
#include <QLineEdit>
#include <QToolButton>

class QPushButton;
class QLayout;
class QFormLayout;
class QComboBox;
class QDoubleSpinBox;
class QVBoxLayout;

namespace DownloadForms
{
using Style::action;
bool confirmNaming(QWidget *parent, Library &library, Tasks &tasks, qint64 root, const QJsonObject &options);
QFormLayout *scrollForm(QDialog &dialog, QVBoxLayout *column, const QSize &size);

class WorkerField : public QToolButton
{
public:
    WorkerField(Library &library, QComboBox &primary, const QJsonObject &last);
    void apply(QJsonObject &options) const;

private:
    QComboBox &primary_;
};

class AnimationFields final : public QWidget
{
public:
    explicit AnimationFields(const QJsonObject &options);
    void apply(QJsonObject &options) const;

private:
    QCheckBox embed;
    QList<QCheckBox *> formats;
};

class OutputFields
{
public:
    OutputFields(QFormLayout *form, QComboBox &root, Tasks &tasks, const QJsonObject &last = QJsonObject());
    void enable(bool enabled);
    void apply(QJsonObject &options) const;

private:
    QLineEdit pattern;
    QCheckBox json, txt;
    AnimationFields animation;
};
QJsonObject filters(QWidget *parent, Tasks &tasks, const QJsonObject &initial);
void configureWorkSpeed(QDoubleSpinBox &field, double value);
void network(QWidget *parent, Engine &engine, const Run &run);
QLineEdit *reviewField(QFormLayout *form, const QJsonObject &options);
void schedule(QWidget *parent, Library &library, Tasks &tasks, Plan plan, qint64 id = 0);
void automation(QWidget *parent, Library &library, Engine &engine, bool artists);
void monitor(QWidget *parent, Library &library, Tasks &tasks);
void subscribe(QWidget *parent, Library &library, Tasks &tasks, const QString &uid = QString(),
    const QStringList &artists = QStringList());
qint64 create(QWidget *parent, Library &library, Tasks &tasks, Run previous = Run());
}
