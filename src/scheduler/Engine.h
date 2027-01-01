#pragma once

#include "download/Archive.h"
#include <QDeadlineTimer>
#include <QThreadPool>
#include <QElapsedTimer>
#include <QTimer>

class Engine final : public QObject
{
    Q_OBJECT

public:
    explicit Engine(Library &library, QObject *parent = nullptr, bool standalone = false);
    void selectRun(qint64 id);
    bool standalone() const
    {
        return standalone_;
    }
    ~Engine() override;
    void receive(const Request &request, const QJsonObject &data, int status, int delay);
    void updateNetwork(const QNetworkProxy &global, const QNetworkProxy &source);
    void schedule();
    void stop();
    void pauseAll(bool paused);
    Tasks tasks;
    QNetworkProxy globalProxy;
    QNetworkProxy pixivProxy;
    Transfer transfer = Network::fetch;

signals:
    void restoreAccount(const QString &uid);
    void requestReady(const Request &request);
    void changed();
    void activity(const QString &message);
    void problem(const QString &message);
    void notification(const QString &message, bool warning);

private:
    void dispatch();
    bool start(const Run &run, bool preferLocal = false);
    void finish(const Job &job, const Network::Result &result);
    void balance();
    void report(const Run &run);

    Library &library_;
    QTimer timer_;
    QTimer refillTimer_;
    QThreadPool pool_;
    QHash<qint64, Request> requests_;
    QHash<qint64, Job> jobs_;
    QHash<qint64, qint64> downloadDue_;
    QHash<qint64, Session> sessions_;
    qint64 last_ = 0;
    qint64 tick_ = 0;
    QElapsedTimer sample_;
    qint64 finishedBytes_ = 0;
    qint64 sampledBytes_ = 0;
    bool refreshLast_ = false;
    int backgroundNext_ = 1;
    QDeadlineTimer bookmarksStart_ = QDeadlineTimer(30000);
    bool working_ = false;
    bool stopped_ = false;
    bool standalone_ = false;
    qint64 selected_ = 0;
};
