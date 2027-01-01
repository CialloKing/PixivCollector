#pragma once

#include "library/Library.h"
#include <QUrl>

struct Run
{
    qint64 id = 0;
    QString uid;
    QString entry;
    qint64 root = 0;
    QJsonObject options;
    QString phase;
    bool paused = false;
    int priority = 0;
    int rate = 0;
    int cursor = 0;
    int complete = 0;
    QString message;
    int attempts = 0;
    qint64 wake = 0;
    QString stats;
};

struct Request
{
    Run run;
    Session session;
    QString pid;
    QJsonObject work;
    QUrl url;
};

class Tasks
{
public:
    explicit Tasks(Library &library);
    QList<Run> list(bool activeOnly = false);
    qint64 create(const QString &entry, const QString &uid, qint64 root, QJsonObject options);
    Request next(const Run &run);
    void receive(const Request &request, const QJsonObject &data, int status = 200, int delay = 0);
    void choose(qint64 run, qint64 page, bool selected);
    void control(qint64 run, const QString &action);
    void tune(qint64 run, int priority, int rate);
    QString setting(const QString &key);
    void save(const QString &key, const QString &value);
    void throttle(int seconds);
    bool limited();
    bool current(const Session &session, qint64 run, const QString &phase);

private:
    void expand(const Request &request, const QJsonObject &data);
    void plan(const Request &request, const QJsonArray &pages);
    Library &library_;
    Database &db_;
};

QString encode(const QJsonObject &obj);
QJsonObject decode(const QString &text);
