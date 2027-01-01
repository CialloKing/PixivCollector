#pragma once

#include "scheduler/Engine.h"
#include "library/Scan.h"
#include <QLocalServer>

class Commands final : public QObject
{
    Q_OBJECT
public:
    Commands(Library &library, Engine &engine, QObject *parent = nullptr);
    static QString endpoint(const QString &database);
    static QJsonObject reply(int code, const QString &message = QString());
    QJsonObject submit(const QJsonObject &request);
    void interrupt();
    bool listening() const;

signals:
    void maintenanceChanged(bool running);
    void updated();
    void progress(const QString &text);

private:
    QJsonObject execute(const QJsonObject &request);
    QJsonObject tasks(const QJsonObject &request);
    Library &library_;
    Engine &engine_;
    QLocalServer server_;
    bool interrupted_ = false;
};
