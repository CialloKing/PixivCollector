#pragma once

#include "library/Library.h"
#include "Schedule.h"
#include <QDateTime>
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
    qint64 plan = 0;
    QString kind;
    bool held = false;
};

struct Plan
{
    Run source;
    Schedule schedule;
    QString artist;
    QString folder;
    QString note;
    bool monthly = true;
};

struct Request
{
    Run run;
    Session session;
    QString pid;
    QJsonObject work;
    QUrl url;
    bool addBookmark = false;
    qint64 sent = 0;
};

class Tasks
{
public:
    explicit Tasks(Library &library);
    QList<Run> list(bool activeOnly = false);
    qint64 create(const QString &entry, const QString &uid, qint64 root, QJsonObject options,
        const QJsonObject &once = QJsonObject());
    Request next(const Run &run);
    void receive(const Request &request, const QJsonObject &data, int status = 200, int delay = 0);
    void choose(qint64 run, qint64 page, bool selected);
    void control(qint64 run, const QString &action);
    void tune(qint64 run, int priority, int rate);
    QString setting(const QString &key);
    void save(const QString &key, const QString &value);
    QString namingKey(qint64 root, const QString &pattern);
    bool needsConfirmation(const Run &run);
    int networkValue(const QString &key, int fallback);
    bool reserveRequest(const QString &detailPid = QString(), qint64 *workDue = nullptr);
    double downloadSpeed();
    int parallelFiles();
    static qint64 reserveDownload(Database &db, qint64 run, const QString &pid);
    void throttle(int seconds);
    bool limited();
    bool current(const Session &session, qint64 run, const QString &phase, const QString &pid = QString());
    qint64 automate(Plan plan, qint64 now = QDateTime::currentSecsSinceEpoch());
    int subscribe(Plan plan, const QStringList &artists);
    bool restoreSubscription(Plan plan);
    void revise(qint64 plan, const Schedule &schedule, bool monthly, const QString &folder, const QString &note,
        const QJsonObject &bookmark, const QJsonObject &output = QJsonObject());
    void manage(qint64 plan, const QString &action);
    void configureRefresh(QJsonObject config);
    qint64 refreshInterval(double speed);
    Request nextRefresh();
    QJsonObject bookmarkStatus(const QString &uid);
    void setBookmarkSync(const QString &uid, bool enabled, bool full = false);
    void setBookmarkWindows(const QString &uid, const TimeWindow &check, const TimeWindow &audit);
    Request nextBookmarks();
    Request nextArtistBookmark();
    bool canBookmark(const Request &request);
    void startup();
    bool tick(qint64 now = QDateTime::currentSecsSinceEpoch());
    void setReviewWindow(const TimeWindow &window);
    void exclude(qint64 origin, const QString &pid);

private:
    void receiveRefresh(const Request &request, const QJsonObject &data, int status);
    void receiveBookmarks(const Request &request, const QJsonObject &data, int status);
    void receiveArtistBookmark(const Request &request, const QJsonObject &data, int status);
    void bookmarkPage(const Request &request, const QJsonObject &data, QJsonObject &state);
    bool reviewDue(qint64 now);
    void recordReview(const Request &request, const QDateTime &published, const QString &reason, bool passed);
    qint64 addPlan(Plan plan, qint64 now, bool restoring = false);
    void queueArtistBookmarks(qint64 run);
    void reconcile(const Run &run);
    bool outsideHistory(const Request &request, const QDateTime &published);
    qint64 insert(const QString &entry, const QString &uid, qint64 root, QJsonObject options);
    void launch(qint64 plan, qint64 now, bool full);
    void expand(const Request &request, const QJsonObject &data);
    void recordDetail(const Request &request, qint64 id, QJsonObject &work);
    void plan(const Request &request, const QJsonArray &pages);
    Library &library_;
    Database &db_;
    Request checkedBookmark_;
};

QString workerFor(const QString &uid, const QJsonObject &options, const QString &pid);
qint64 workInterval(double speed);
QString encode(const QJsonObject &obj);
QJsonObject decode(const QString &text);
inline constexpr auto defaultReview = "1,3,7,30";
QList<int> reviewDays(const QString &text);
