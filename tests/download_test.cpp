#include "archive/Backup.h"
#include "accounts/OAuth.h"
#include "archive/Inspection.h"
#include "library/Statistics.h"
#include "library/Scan.h"
#include "library/Search.h"
#include "download/Input.h"
#include "library/Copies.h"
#include "library/Availability.h"
#include "filter/Rules.h"
#include "providers/Pixiv.h"
#include "providers/PixivApp.h"
#include "providers/Booru.h"
#include "scheduler/Tasks.h"
#include "scheduler/Schedule.h"

#include <QJsonArray>
#include <QCryptographicHash>
#include <QtTest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QNetworkReply>
#include "network/Transfer.h"
#include "scheduler/Engine.h"

// 只在测试替换传输，生产代码没有可将凭据改发到其他站点的配置。
class LocalOAuth final : public QNetworkAccessManager
{
public:
    QTcpServer server;
    QList<QNetworkRequest> requests;
    QByteArray json;
    QByteArray form;
    QByteArray status = "200 OK";

    LocalOAuth()
    {
        connect(&server, &QTcpServer::newConnection, this, [this]()
        {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket]()
            {
                if (socket->peek(8192).contains("\r\n\r\n"))
                {
                    socket->readAll();
                    socket->write("HTTP/1.1 " + status + "\r\nConnection: close\r\nContent-Length: "
                        + QByteArray::number(json.size()) + "\r\n\r\n" + json);
                    socket->disconnectFromHost();
                }
            });
        });
    }

    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *data) override
    {
        requests.append(request);
        form = data ? data->peek(8192) : QByteArray();
        auto local = request;
        local.setUrl(QUrl(QString("http://127.0.0.1:%1/").arg(server.serverPort())));
        return QNetworkAccessManager::createRequest(op, local, data);
    }
};

class DownloadTest : public QObject
{
    Q_OBJECT

private slots:
    void oauth()
    {
        QTemporaryDir dir;
        LocalOAuth network;
        QVERIFY(network.server.listen(QHostAddress::LocalHost));
        Library library(dir.filePath("oauth.db"));
        Profiles profiles(dir.path());
        auto &accounts = library.accounts();
        auto *auth = OAuth::create(accounts, accounts.begin(), profiles, &network, &network);
        QSignalSpy login(auth, &OAuth::finished);
        network.json = R"({"access_token":"test","refresh_token":"one","token_type":"bearer","expires_in":3600,"user":{"id":42}})";
        OAuthGrant grant;
        grant.clientId = OAuthGrant::androidId;
        OAuthCode code;
        code.code = "example+code";
        code.verifier = QString(43, 'v');
        code.redirect = "http://127.0.0.1:9001/oauth/callback";
        auth->login(grant, code);
        QVERIFY(login.wait());
        QVERIFY(network.form.contains("grant_type=authorization_code") && network.form.contains("code=example%2Bcode"));
        QVERIFY(network.form.contains("code_verifier=") && !network.form.contains("client_secret"));
        QVERIFY(network.form.contains("include_policy=true"));
        const auto session = accounts.session("42");
        QCOMPARE(accounts.oauth(session), auth);
        QCOMPARE(network.requests.first().url().host(), "oauth.secure.pixiv.net");
        QVERIFY(!auth->request(QUrl("https://i.pximg.net/"), QByteArray()));
        network.json.replace("one", "two");
        network.json.replace("test", "renewed");
        network.json = "{\"response\":" + network.json + "}";
        QNetworkRequest stale;
        stale.setRawHeader("Authorization", "Bearer test");
        QVERIFY(PixivApp::accessRejected(decode(R"({"error":{"message":"OAuth process failed. Check your Access Token."}})")));
        QVERIFY(!PixivApp::accessRejected(decode(R"({"error":{"message":"invalid_request"}})")));
        QVERIFY(auth->invalidate(stale));
        int ready = 0;
        const auto check = [&](int status, int)
        {
            QCOMPARE(status, 200);
            ++ready;
        };
        auth->ensureAccess(this, check);
        auth->ensureAccess(this, check);
        QTRY_COMPARE(ready, 2);
        QCOMPARE(network.requests.size(), 2);
        QVERIFY(network.form.contains("refresh_token=one") && !network.form.contains("code_verifier"));
        QVERIFY(network.form.contains("include_policy=true"));
        QVERIFY(!auth->invalidate(stale));
        QVERIFY(auth->hasAccess());
        const auto account = accounts.list().first();
        QCOMPARE(profiles.grant(account).refreshToken, "two");

        Tasks tasks(library);
        QDir(dir.path()).mkdir("images");
        tasks.create("作品", "42", library.addRoot(dir.filePath("images")), decode(R"({"mode":"预览","input":{"11":[],"13":[]}})"));
        const auto request = tasks.next(tasks.list().first());
        const auto call = PixivApp::call(request);
        QCOMPARE(call.url.path(), "/v1/illust/detail");
        auto *reply = auth->request(call.url, call.post);
        QVERIFY(reply && network.requests.last().rawHeader("Authorization") == "Bearer renewed");
        reply->abort();
        const auto detail = decode(R"({"illust":{"id":11,"user":{"id":8,"name":"甲"},"caption":"简介",
            "page_count":2,"type":"illust","title":"海","total_bookmarks":20,"meta_pages":[
            {"image_urls":{"original":"https:\/\/i.pximg.net/img-original/11_p0.png"}},
            {"image_urls":{"original":"https:\/\/i.pximg.net/img-original/11_p1.jpg"}}]}})");
        tasks.receive(request, PixivApp::response(request, detail));
        Query pages(library.database(), "SELECT count(*) FROM task_page WHERE pid='11' AND state='preview'");
        QVERIFY(pages.next() && pages.number() == 2);
        const auto unavailable = tasks.next(tasks.list().first());
        tasks.receive(unavailable, PixivApp::response(unavailable,
            decode(R"({"illust":{"id":13,"user":{"id":8},"caption":"仍可见","page_count":1,"type":"illust"}})")));
        QVERIFY(Query(library.database(), "SELECT 1 FROM source_info WHERE data LIKE '%仍可见%'").next());
        const auto next = [&]()
        {
            tasks.save("bookmarks.last", "0");
            tasks.save("pixiv.lastRequest", "0");
            return tasks.nextBookmarks();
        };
        const auto start = next();
        auto page = decode(R"({"illusts":[{"id":11}],"next_url":"https:\/\/app-api.pixiv.net/v1/user/bookmarks/illust?max_bookmark_id=9000000000"})");
        tasks.receive(start, page);
        const auto resume = next();
        QVERIFY(PixivApp::call(resume).url.query().contains("max_bookmark_id=9000000000"));
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, PixivApp::list(resume, page));
        page.insert("next_url", "https://example.org/v1/user/bookmarks/illust?max_bookmark_id=123");
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, PixivApp::list(resume, page));
        tasks.receive(resume, decode(R"({"illusts":[{"id":12}],"next_url":null})"));
        const auto hidden = next();
        QVERIFY(PixivApp::call(hidden).url.query().contains("restrict=private"));
        tasks.receive(hidden, decode(R"({"illusts":[],"next_url":null})"));
        QCOMPARE(GalleryIndex(library).select("heart", "bookmark:42", 0).cards.size(), 2);
        accounts.signOut("42");
        QVERIFY(!accounts.oauth(session));
        auto *other = OAuth::create(accounts, accounts.begin("42"), profiles, &network, &network);
        QSignalSpy rejected(other, &OAuth::finished);
        network.json.replace("42", "99");
        other->login(profiles.grant(account));
        QVERIFY(rejected.wait());
        QVERIFY(rejected.first().first().toString().isEmpty());
        QVERIFY(!accounts.active(accounts.session("42")) && accounts.list().size() == 1);
        network.json.replace("\"id\":99", "\"id\":42,\"require_policy_agreement\":true");
        auto *pending = OAuth::create(accounts, accounts.begin("42"), profiles, &network, &network);
        QSignalSpy agreement(pending, &OAuth::finished);
        pending->login(profiles.grant(account));
        QVERIFY(agreement.wait());
        QVERIFY(agreement.first().last().toString().contains("条款") && !accounts.active(accounts.session("42")));
        network.status = "400 Bad Request";
        network.json = R"({"error":"invalid_client","error_description":"private-diagnostic"})";
        auto *denied = OAuth::create(accounts, accounts.begin(), profiles, &network, &network);
        QSignalSpy refusal(denied, &OAuth::finished);
        denied->login(grant, code);
        QVERIFY(refusal.wait());
        const auto reason = refusal.first().last().toString();
        QVERIFY(reason.contains("未接受此客户端") && !reason.contains("private-diagnostic"));
    }

    void backupEvidence()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("backup.db"));
        QDir(dir.path()).mkdir("images");
        library.setDefault(library.addRoot(dir.filePath("images")));
        const auto work = assignWork(library.database(), "11", 0);
        saveSource(library.database(), work, "11", decode(R"({"id":"11","pageCount":3})"));
        const auto dan = Booru::parse("Danbooru", "11", 200, "[{\"id\":5,\"pixiv_id\":11,"
            "\"file_url\":\"https://cdn.donmai.us/abc.png\",\"source\":\"https://www.pixiv.net/artworks/11\"}]");
        QCOMPARE(dan.items.size(), 1);
        QCOMPARE(dan.items.first().page, -1);
        const auto gel = Booru::parse("Gelbooru", "11", 200, "{\"post\":[{\"id\":6,\"pid\":42,"
            "\"source\":\"https://i.pximg.net/img-original/11_p2.png?secret=1\",\"file_url\":\"https://img1.gelbooru.com/a.png\"}]}");
        QCOMPARE(gel.items.size(), 1);
        QCOMPARE(gel.items.first().page, 2);
        QVERIFY(!gel.items.first().source.contains("secret"));
        QVERIFY(versions(library.database()).isEmpty());
        QBuffer bytes;
        bytes.open(QIODevice::WriteOnly);
        QImage image(8, 6, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(&bytes, "PNG"));
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, Booru::accept(library, dan.items.first(), -1, true, bytes.data()));
        Booru::accept(library, dan.items.first(), 2, false, bytes.data());
        Booru::accept(library, gel.items.first(), 2, true, bytes.data());
        QCOMPARE(versions(library.database()).size(), 2);
        QCOMPARE(library.gallery().cards.first().present, 0);
        QVERIFY(readingFiles(library, work).first().relative.contains("Gelbooru"));
        QVERIFY(library.locations(work).isEmpty());
    }

    void availability()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("checks.db"));
        auto &db = library.database();
        library.accounts().verify(library.accounts().begin(), "42", "甲");
        library.accounts().verify(library.accounts().begin(), "43", "乙");
        assignWork(db, "11", 0);
        QCOMPARE(latestChecks(db, "42").first().state, "尚未检查");
        recordCheck(db, "42", "11", 200, decode(R"({"body":{"id":"11","userId":"9","pageCount":1}})"));
        recordCheck(db, "43", "11", 403, QJsonObject());
        QCOMPARE(latestChecks(db, "43").first().state, "访问受限");
        QCOMPARE(latestChecks(db, "42").first().state, "正常");
        recordCheck(db, "42", "11", 404, QJsonObject());
        recordCheck(db, "42", "11", 404, QJsonObject());
        QCOMPARE(latestChecks(db, "42").first().state, "疑似删除");
        recordCheck(db, "42", "11", 200, decode(R"({"body":{"id":"11","isDeleted":true}})"));
        QCOMPARE(latestChecks(db, "42").first().state, "已删除");
        QVERIFY(latestChecks(db, "42").first().lastGood > 0);
        QCOMPARE(latestChecks(db, "43").first().lastGood, 0);
    }

    void calendar()
    {
        Schedule clock;
        clock.zone = "UTC";
        const auto now = QDateTime::fromString("2027-01-31T09:00:00Z", Qt::ISODate).toSecsSinceEpoch();
        QCOMPARE(clock.next(now), 0);
        clock.trigger = "间隔";
        clock.expression = "5";
        QCOMPARE(clock.next(now, now - 987), now + 213);
        clock.trigger = "Cron";
        clock.expression = "*/15 8-9 * * 0,6";
        QCOMPARE(clock.next(now), now + 900);
        clock.expression = "0 9 31 * *";
        QCOMPARE(clock.next(now), now + 59 * 86400);
        clock.expression = "0 9 30 2 *";
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, clock.next(now));
    }

    void schedules()
    {
        QTemporaryDir dir;
        const auto file = dir.filePath("plan.db");
        const auto now = QDateTime::currentSecsSinceEpoch();
        qint64 due = 0;
        Schedule schedule;
        schedule.trigger = "间隔";
        schedule.expression = "5";
        schedule.window.whole = true;
        {
            Library library(file);
            library.accounts().verify(library.accounts().begin(), "42", "甲");
            Tasks tasks(library);
            tasks.create("收藏", "42", 0, decode(R"({"mode":"仅建档"})"));
            Plan plan;
            plan.source = tasks.list().first();
            plan.schedule = schedule;
            tasks.automate(plan, now);
            Query row(library.database(), "SELECT next_due FROM task_plan");
            QVERIFY(row.next());
            due = row.number();
            QVERIFY(due > now && due <= now + 300);
            tasks.control(1, "暂停");
            QVERIFY(!tasks.tick(now + 3600));
        }
        Library library(file);
        Tasks tasks(library);
        tasks.revise(1, schedule, true, "", "备注", QJsonObject());
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_plan WHERE next_due=?", due).next());
        QVERIFY(tasks.list().first().paused);
        tasks.control(1, "取消");
        tasks.manage(1, "暂停");
        QVERIFY(!tasks.tick(now + 3600));
        tasks.manage(1, "继续");
        QVERIFY(tasks.tick(now + 3600));
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_plan WHERE json_extract(snapshot,'$.nominal')=?",
            now + 3900).next());
        QVERIFY(!tasks.tick(now + 7200));
        QCOMPARE(tasks.list().size(), 2);
        tasks.control(2, "取消");
        QVERIFY(tasks.tick(now + 7200));
        tasks.control(3, "取消");
        schedule.trigger = "启动";
        schedule.expression.clear();
        schedule.window.whole = false;
        schedule.window.late = 120;
        tasks.revise(1, schedule, false, "", "", QJsonObject());
        tasks.startup();
        Query startup(library.database(), "SELECT next_due FROM task_plan");
        QVERIFY(startup.next());
        due = startup.number();
        QVERIFY(due >= now && due <= QDateTime::currentSecsSinceEpoch() + 120);
        tasks.startup();
        QVERIFY(!tasks.tick(due - 1));
        QVERIFY(tasks.tick(due));
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_plan WHERE next_due=0").next());
        tasks.manage(1, "取消");
        QVERIFY(tasks.list(true).isEmpty());
    }

    void randomSchedule()
    {
        Schedule clock;
        clock.zone = "UTC";
        clock.trigger = "间隔";
        clock.expression = "1";
        clock.window.whole = true;
        const auto start = QDateTime::fromString("2027-01-31T00:00:00Z", Qt::ISODate).toSecsSinceEpoch();
        auto slot = clock.reserve(start);
        for (int i = 1; i <= 60; ++i)
        {
            QCOMPARE(slot.nominal, start + i * 60);
            QVERIFY(slot.due >= slot.nominal - 60 && slot.due < slot.nominal);
            slot = clock.reserve(slot.due, slot.nominal);
        }
        clock.trigger = "每日";
        clock.expression = "0 9 * * *";
        slot = clock.reserve(start + 54000);
        QVERIFY(slot.due > start + 54000 && slot.due < start + 86400);
        slot = clock.reserve(slot.due, slot.nominal);
        QVERIFY(slot.due >= start + 86400 && slot.due < start + 172800);
        slot = clock.reserve(start + 172810, slot.nominal);
        QVERIFY(slot.due >= start + 3 * 86400 && slot.due < start + 4 * 86400);
        clock.zone = "America/New_York";
        clock.expression = "30 2 * * *";
        const QTimeZone zone(clock.zone);
        if (zone.isValid())
        {
            const QDate spring(2027, 3, 14);
            slot = clock.reserve(spring.startOfDay(zone).toSecsSinceEpoch());
            QCOMPARE(QDateTime::fromSecsSinceEpoch(slot.due, zone).date(), spring);
        }
        clock.zone = "UTC";
        clock.trigger = "Cron";
        clock.expression = "0 0 * * *";
        clock.window = TimeWindow::read(decode(R"({"early":75,"late":10})"));
        slot = clock.reserve(start);
        QVERIFY(slot.due >= start + 86400 - 75 && slot.due <= start + 86400 + 10);
        QCOMPARE(clock.reserve(slot.nominal - 60, slot.nominal).nominal, start + 172800);
    }

    void subscriptions()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("sub.db"));
        library.accounts().verify(library.accounts().begin(), "42", "甲");
        Tasks tasks(library);
        Plan plan;
        plan.source.uid = "42";
        plan.source.options.insert("mode", "仅建档");
        plan.schedule.window.late = 90;
        QCOMPARE(tasks.subscribe(plan, QStringList() << "9"), 1);
        const auto next = [&]()
        {
            return tasks.next(tasks.list().first());
        };
        tasks.receive(next(), decode(R"({"body":{"illusts":{"11":null},"manga":[]}})"));
        tasks.receive(next(), decode(R"({"body":{"id":"11","userId":"9","pageCount":2,"isFollowed":false}})"));
        next();
        QCOMPARE(library.gallery().cards.first().origins.first().entry, "订阅");
        tasks.manage(1, "完整核对");
        tasks.receive(next(), decode(R"({"body":{"illusts":[],"manga":[],"total":1}})"));
        next();
        QVERIFY(Query(library.database(), "SELECT 1 FROM plan_item WHERE missing=0").next());
        tasks.manage(1, "完整核对");
        tasks.receive(next(), decode(R"({"body":{"illusts":[],"manga":[]}})"));
        next();
        QVERIFY(Query(library.database(), "SELECT 1 FROM plan_item WHERE missing=1").next());
        QCOMPARE(library.gallery().cards.size(), 1);
        QCOMPARE(tasks.subscribe(plan, QStringList() << "9" << "10"), 1);
        QCOMPARE(tasks.list(true).first().options.value("history").toString(), "仅未来");
        const auto path = dir.filePath("personal.json");
        exportPersonal(library, path);
        Library other(dir.filePath("other.db"));
        importPersonal(other, path);
        QVERIFY(Query(other.database(), "SELECT 1 FROM task_plan WHERE artist='9' AND paused AND json_extract(snapshot,'$.timeWindow.late')=90").next());
        QVERIFY(Tasks(other).list().isEmpty());
    }

    void artistBookmarks()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("artist.db"));
        auto &db = library.database();
        auto &accounts = library.accounts();
        accounts.verify(accounts.begin(), "42", "下载");
        accounts.verify(accounts.begin(), "43", "收藏");
        QDir(dir.path()).mkdir("images");
        Plan plan;
        plan.source.uid = "42";
        plan.source.root = library.addRoot(dir.filePath("images"));
        plan.source.options = decode(R"({"mode":"直接下载","autoBookmark":{"uid":"43"}})");
        Tasks tasks(library);
        tasks.save(tasks.namingKey(plan.source.root, defaultPattern), "1");
        QCOMPARE(tasks.subscribe(plan, QStringList() << "9"), 1);
        const auto next = [&]()
        {
            return tasks.next(tasks.list().first());
        };
        const auto discover = [&](const QString &pid)
        {
            auto reply = decode(R"({"error":false,"body":{"userId":"9","userName":"画师","title":"海",
                "pageCount":1,"bookmarkData":null,"createDate":"2099-01-01T08:00:00+08:00"}})");
            auto body = reply.value("body").toObject();
            body.insert("id", pid);
            if (pid == "11")
            {
                body.insert("createDate", "2020-01-01T00:00:00Z");
            }
            reply.insert("body", body);
            tasks.receive(next(), reply);
            tasks.receive(next(), decode(QString(
                R"({"body":[{"urls":{"original":"https:\/\/i.pximg.net/img-original/%1_p0.png"}}]})").arg(pid)));
            return reply;
        };
        tasks.receive(next(), decode(R"({"body":{"illusts":{"11":null,"12":null},"manga":[]}})"));
        auto detail = discover("12");
        discover("11");
        QVERIFY(next().url.isEmpty());
        QVERIFY(Query(db, "SELECT 1 FROM task_page WHERE state='queued' GROUP BY run HAVING count(*)=2").next());
        QVERIFY(!Query(db, "SELECT 1 FROM artist_bookmark WHERE pid='11'").next());
        tasks.manage(1, "暂停");
        QVERIFY(tasks.nextArtistBookmark().url.isEmpty());
        tasks.manage(1, "继续");
        auto check = tasks.nextArtistBookmark();
        QCOMPARE(check.pid, "12");
        QCOMPARE(check.session.uid, "43");
        QVERIFY(!check.addBookmark);
        tasks.receive(check, detail);
        tasks.save("pixiv.lastRequest", "0");
        auto add = tasks.nextArtistBookmark();
        QVERIFY(add.addBookmark);
        QVERIFY(add.run.options.value("private").toBool());
        tasks.receive(add, QJsonObject(), 408);
        QVERIFY(!Query(db, "SELECT 1 FROM account_work WHERE bookmarked=1").next());
        // 写入成功但未收到回包。重启后复查，不能覆盖已存在的公开收藏。
        db.script("UPDATE artist_bookmark SET wake=0");
        tasks.save("artistBookmark.last", "0");
        tasks.save("pixiv.lastRequest", "0");
        Tasks restarted(library);
        check = restarted.nextArtistBookmark();
        QVERIFY(!check.addBookmark);
        auto body = detail.value("body").toObject();
        body.insert("bookmarkData", decode(R"({"private":false})"));
        detail.insert("body", body);
        restarted.receive(check, detail);
        QVERIFY(Query(db, "SELECT 1 FROM bookmark_item WHERE uid='43' AND visibility='show'").next());
        QVERIFY(!Query(db, "SELECT 1 FROM account_work WHERE uid='42' AND bookmarked=1").next());
        QVERIFY(Query(db, "SELECT 1 FROM artist_bookmark WHERE state='done'").next());
        QVERIFY(restarted.nextArtistBookmark().url.isEmpty());

        // 完整核对重遇旧 PID 时只处理新作，收藏账号未登录也不妨碍下载入队。
        accounts.signOut("43");
        db.script("UPDATE task_run SET phase='done'; UPDATE task_page SET state='stored'");
        tasks.manage(1, "完整核对");
        tasks.receive(next(), decode(R"({"body":{"illusts":{"12":null,"13":null},"manga":[]}})"));
        detail = discover("13");
        discover("12");
        next();
        QVERIFY(Query(db, "SELECT 1 FROM task_page WHERE pid='13' AND state='queued'").next());
        db.script("DELETE FROM download_setting WHERE key IN ('pixiv.lastRequest','pixiv.lastDetail','artistBookmark.last')");
        QVERIFY(tasks.nextArtistBookmark().url.isEmpty());
        accounts.verify(accounts.begin("43"), "43", "收藏");
        Engine engine(library);
        db.script("UPDATE task_run SET phase='done'");
        QSignalSpy requests(&engine, &Engine::requestReady);
        engine.schedule();
        QCOMPARE(requests.size(), 1);
        check = requests.takeFirst().first().value<Request>();
        QCOMPARE(check.pid, "13");
        engine.receive(check, detail, 200, 0);
        tasks.save("pixiv.lastRequest", "0");
        engine.schedule();
        QCOMPARE(requests.size(), 1);
        add = requests.takeFirst().first().value<Request>();
        QVERIFY(add.addBookmark && engine.tasks.canBookmark(add));
        {
            Transaction concurrent(db);
            Observation saved;
            saved.entry = "收藏同步";
            saved.bookmarked = true;
            accounts.observe(add.session, assignWork(db, "13", -1), saved);
            QVERIFY(!engine.tasks.canBookmark(add));
        }
        engine.receive(add, decode(R"({"error":false})"), 200, 0);
        QVERIFY(Query(db, "SELECT 1 FROM bookmark_item WHERE uid='43' AND visibility='hide'").next());
        QVERIFY(Query(db, "SELECT 1 FROM artist_bookmark WHERE state='done' GROUP BY plan HAVING count(*)=2").next());
    }

    void popularity()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("review.db"));
        library.accounts().verify(library.accounts().begin(), "42", "甲");
        QDir(dir.path()).mkdir("images");
        auto options = decode(R"({"mode":"直接下载","input":{"11":[]},"filter":{"schemaVersion":1,"mode":"任一页",
            "rule":{"field":"bookmarks","op":"至少","value":"1000"}}})");
        Tasks tasks(library);
        tasks.create("作品", "42", library.addRoot(dir.filePath("images")), options);
        const auto now = QDateTime::currentSecsSinceEpoch();
        const auto evaluate = [&](int bookmarks)
        {
            auto work = decode(R"({"id":"11","userId":"9","pageCount":1})");
            work.insert("bookmarkCount", bookmarks);
            work.insert("createDate", QDateTime::fromSecsSinceEpoch(now, QTimeZone::UTC).toString(Qt::ISODate));
            QJsonObject reply;
            reply.insert("body", work);
            tasks.receive(tasks.next(tasks.list(true).first()), reply);
            tasks.receive(tasks.next(tasks.list(true).first()), decode(
                R"({"body":[{"urls":{"original":"https:\/\/i.pximg.net/img-original/2020/11_p0.png"}}]})"));
            tasks.next(tasks.list(true).first());
            library.database().script("UPDATE task_run SET phase='done' WHERE NOT EXISTS (SELECT 1 FROM task_page WHERE state='queued')");
        };
        evaluate(30);
        TimeWindow window;
        window.early = 60;
        tasks.setReviewWindow(window);
        QVERIFY(Query(library.database(), "SELECT 1 FROM reevaluation WHERE nominal=? AND due BETWEEN nominal-60 AND nominal",
            now + 86400).next());
        library.database().script("UPDATE reevaluation SET due=nominal-60");
        QVERIFY(!tasks.tick(now + 86339));
        QVERIFY(tasks.tick(now + 86340));
        QVERIFY(!tasks.tick(now + 86400));
        evaluate(900);
        tasks.setReviewWindow(TimeWindow());
        QVERIFY(!tasks.tick(now + 3 * 86400 - 1));
        QVERIFY(tasks.tick(now + 3 * 86400));
        evaluate(1000);
        QVERIFY(!tasks.tick(now + 30 * 86400));
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE state='queued' GROUP BY pid HAVING count(*)=1").next());
        QVERIFY(Query(library.database(), "SELECT 1 FROM reevaluation WHERE state='matched'").next());
    }

    void transfer()
    {
        QTemporaryDir dir;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        const QUrl url(QString("http://127.0.0.1:%1/test").arg(server.serverPort()));
        QList<QByteArray> responses;
        QList<QByteArray> requests;
        connect(&server, &QTcpServer::newConnection, this, [&]()
        {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket]()
            {
                requests << socket->readAll();
                socket->write("HTTP/1.1 " + responses.takeFirst());
                socket->disconnectFromHost();
            });
        });
        const QByteArray full = "200 OK\r\nContent-Length: 6\r\nETag: \"a\"\r\n\r\nabcdef";
        const QByteArray range = "206 Partial Content\r\nContent-Range: bytes 3-5/6\r\nContent-Length: 3\r\nETag: \"a\"\r\n\r\ndef";
        for (int i = 0; i < 4; ++i)
        {
            QFile file(dir.filePath("test.part"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(i == 0 ? "abc" : "old");
            file.close();
            if (i != 1)
            {
                auto reply = range;
                if (i == 2)
                {
                    reply.replace("3-5", "1-5");
                }
                if (i == 3)
                {
                    reply.replace("\"a\"", "\"b\"");
                }
                responses << reply;
            }
            if (i)
            {
                responses << full;
            }
            Network::Budget budget;
            requests.clear();
            const auto result = Network::fetch(url, file.fileName(), QNetworkProxy::NoProxy, budget, "\"a\"",
                [](const QByteArray &)
            {
            });
            QCOMPARE(result.state, Network::Result::Success);
            QCOMPARE(requests.size(), i < 2 ? 1 : 2);
            QCOMPARE(result.sha256.isEmpty(), i == 0);
            QVERIFY(requests.first().toLower().contains("range: bytes=3-"));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), "abcdef");
        }
        Network::Budget budget;
        for (const int rate : {0, 1024 * 1024})
        {
            const QByteArray body(rate ? 256 * 1024 : 4 * 1024 * 1024, 'x');
            responses << "200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body;
            budget.bytesPerSecond = rate;
            QFile file(dir.filePath("speed.part"));
            QElapsedTimer clock;
            clock.start();
            const auto result = Network::fetch(url, file.fileName(), QNetworkProxy::NoProxy, budget, {}, [](const QByteArray &)
            {
            });
            QCOMPARE(result.state, Network::Result::Success);
            QVERIFY(!rate || clock.elapsed() >= 240);
            QCOMPARE(result.sha256, QString::fromLatin1(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex()));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), body);
        }
    }

    void publicBookmarks()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("test.db"));
        auto &accounts = library.accounts();
        accounts.verify(accounts.begin(), "42", "小号");
        Tasks tasks(library);
        Plan plan;
        plan.monthly = false;
        plan.source.uid = "42";
        plan.source.entry = "收藏";
        plan.source.options.insert("owner", "77");
        plan.source.options.insert("description", true);
        QDir(dir.path()).mkdir("images");
        plan.source.root = library.addRoot(dir.filePath("images"));
        const auto id = tasks.automate(plan);
        const auto next = [&]()
        {
            return tasks.next(tasks.list().first());
        };
        auto request = next();
        QCOMPARE(request.session.uid, "42");
        QCOMPARE(request.url.path(), "/ajax/user/77/illusts/bookmarks");
        QVERIFY(request.url.query().contains("rest=show"));
        tasks.receive(request, decode(R"({"body":{"works":[{"id":"99"}],"total":1}})"));
        QVERIFY(next().url.isEmpty());
        QCOMPARE(tasks.list().first().phase, "done");
        QVERIFY(library.gallery().cards.isEmpty());
        tasks.manage(id, "立即执行");
        tasks.receive(next(), decode(R"({"body":{"works":[{"id":"11"},{"id":"99"}],"total":50}})"));
        request = next();
        QCOMPARE(request.pid, "11");
        tasks.receive(request, decode(R"({"body":{"id":"11","userId":"9","userName":"甲","title":"海",
            "description":"简介","likeCount":88,"pageCount":2}})"));
        tasks.receive(next(), decode(R"({"body":[{"urls":{"original":"https:\/\/i.pximg.net/img-original/11_p0.png"}},
            {"urls":{"original":"https:\/\/i.pximg.net/img-original/11_p1.png"}}]})"));
        QVERIFY(next().url.isEmpty());
        QCOMPARE(tasks.list().first().phase, "queue");
        QVERIFY(Query(library.database(), "SELECT 1 FROM account_work WHERE uid='42' AND bookmarked IS NULL").next());
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE state='queued' AND pid='11'").next());
        Engine engine(library);
        engine.transfer = [](const QUrl &url, const QString &path, const QNetworkProxy &, Network::Budget &budget,
            const QByteArray &, const std::function<void(const QByteArray &)> &)
        {
            if (budget.bytesPerSecond != 0)
            {
                throw std::runtime_error("默认传输应不限速");
            }
            QImage image(8, 6, QImage::Format_RGB32);
            image.fill(url.fileName().endsWith("p0.png") ? Qt::blue : Qt::red);
            image.save(path, "PNG");
            return Network::Result();
        };
        engine.schedule();
        const auto run = tasks.list().first();
        QCOMPARE(run.phase, "preview");
        tasks.save(tasks.namingKey(run.root, defaultPattern), "1");
        tasks.save("fileInterval", "1");
        tasks.save("parallelFiles", "2");
        QCOMPARE(tasks.parallelFiles(), 2);
        tasks.control(run.id, "确认");
        engine.schedule();
        QTRY_VERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE page=0 AND state='stored'").next());
        const auto started = tasks.setting("pixiv.lastWork");
        QCOMPARE(decode(started).value("pid").toString(), "11");
        QTRY_COMPARE(tasks.list().first().phase, "done");
        QCOMPARE(tasks.setting("pixiv.lastWork"), started);
        QVERIFY(tasks.setting("pixiv.lastFile").toLongLong() - decode(started).value("time").toInteger() >= 1000);
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE page=1 AND state='stored' AND attempts=0").next());
        const auto stem = dir.filePath("images/pixiv/甲-9/甲_pid11_海p0");
        QVERIFY(QFile::exists(stem + ".png"));
        QFile json(stem + "-meta.json"), txt(stem + "-简介.txt");
        QVERIFY(json.open(QIODevice::ReadOnly) && txt.open(QIODevice::ReadOnly));
        const auto result = QJsonDocument::fromJson(json.readAll()).object();
        QCOMPARE(result.value("likeCount").toInt(), 88);
        QCOMPARE(result.value("id").toString(), "11_p0");
        QCOMPARE(QString::fromUtf8(txt.readAll()), "简介");
    }

    void bookmarkSync()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("bookmarks.db");
        const auto next = [](Tasks &tasks)
        {
            tasks.save("bookmarks.last", "0");
            tasks.save("pixiv.lastRequest", "0");
            return tasks.nextBookmarks();
        };
        const auto empty = decode(R"({"body":{"works":[],"total":0}})");
        const auto page = decode(R"({"body":{"works":[{"id":"11","title":"海","userId":"8",
            "userName":"甲","pageCount":2,"description":"收藏简介","tags":["海"],"bookmarkData":{"private":false}}],"total":2}})");
        {
            Library library(path);
            auto &accounts = library.accounts();
            accounts.verify(accounts.begin(), "42", "甲");
            accounts.verify(accounts.begin(), "43", "乙");
            Tasks tasks(library);
            const auto first = tasks.nextBookmarks();
            QVERIFY(first.url.query().contains("rest=show"));
            QCOMPARE(first.session.uid, "42");
            tasks.receive(first, page);
            QVERIFY(tasks.nextBookmarks().url.isEmpty());
            const auto other = next(tasks);
            QCOMPARE(other.session.uid, "43");
            tasks.receive(other, empty);
        }
        Library library(path);
        Tasks tasks(library);
        auto &accounts = library.accounts();
        GalleryIndex index(library);
        QCOMPARE(index.select("heart", "bookmark:42 description:收藏简介", 0).cards.first().title, "海");
        QVERIFY(next(tasks).url.isEmpty());
        accounts.verify(accounts.begin("42"), "42", "甲");
        const auto resume = next(tasks);
        QCOMPARE(resume.run.cursor, 1);
        tasks.receive(resume, decode(R"({"body":{"works":[{"id":"12"}],"total":2}})"));
        tasks.receive(next(tasks), empty);
        accounts.verify(accounts.begin("43"), "43", "乙");
        const auto hidden = next(tasks);
        QVERIFY(hidden.url.query().contains("rest=hide"));
        tasks.receive(hidden, decode(R"({"body":{"works":[{"id":"11"},{"id":"13"}],"total":2}})"));
        const auto both = index.select("heart", "bookmark:42 AND bookmark:43", 0);
        QCOMPARE(both.cards.size(), 1);
        QCOMPARE(both.cards.first().origins.last().visibility, "hide");
        QVERIFY(!both.cards.first().source.contains("bookmarkData"));
        QCOMPARE(index.select("heart", "bookmark:42 OR bookmark:43", 0).cards.size(), 3);
        QVERIFY(next(tasks).url.isEmpty());

        // 首项和总数未变时只读首屏，不能据此取消第二页的收藏。
        TimeWindow check, audit;
        check.late = 10;
        audit.whole = true;
        tasks.setBookmarkWindows("42", check, audit);
        auto state = tasks.bookmarkStatus("42");
        const auto delta = state.value("next").toInteger() - state.value("checked").toInteger();
        QVERIFY(delta >= 1799001 && delta <= 1810000);
        const auto full = state.value("auditDue").toInteger();
        QVERIFY(full > state.value("verified").toInteger() && full <= state.value("verified").toInteger() + 604800000);
        QVERIFY(!tasks.bookmarkStatus("43").contains("checkWindow"));
        tasks.setBookmarkWindows("42", check, audit);
        QCOMPARE(tasks.bookmarkStatus("42"), state);
        state.remove("next");
        tasks.save("bookmarks/42", encode(state));
        tasks.receive(next(tasks), page);
        const auto incremental = next(tasks);
        QVERIFY(incremental.url.query().contains("rest=hide"));
        tasks.receive(incremental, empty);
        QCOMPARE(index.select("heart", "bookmark:42", 0).cards.size(), 2);

        // 过期回包、半份清单和限流均不能清空收藏。
        tasks.setBookmarkSync("42", true, true);
        const auto stale = next(tasks);
        tasks.setBookmarkSync("42", false);
        tasks.receive(stale, empty);
        QVERIFY(next(tasks).url.isEmpty());
        tasks.setBookmarkSync("42", true);
        tasks.receive(next(tasks), empty);
        tasks.receive(next(tasks), QJsonObject(), 429);
        QVERIFY(next(tasks).url.isEmpty());
        QCOMPARE(index.select("heart", "bookmark:42", 0).cards.size(), 2);
        tasks.save("pixiv.wait", "0");
        tasks.receive(next(tasks), empty);
        QVERIFY(index.select("heart", "bookmark:42", 0).cards.isEmpty());
        QCOMPARE(index.select("heart", "bookmark:43", 0).cards.size(), 2);
        QCOMPARE(index.select("all", "", 0).cards.size(), 3);
        tasks.setBookmarkSync("42", true, true);
        tasks.receive(next(tasks), page);
        tasks.receive(next(tasks), decode(R"({"body":{"works":[{"id":"11"}],"total":3}})"));
        const auto shifted = next(tasks);
        QCOMPARE(shifted.run.cursor, 2);
        tasks.receive(shifted, decode(R"({"body":{"works":[{"id":"12"}],"total":3}})"));
        tasks.receive(next(tasks), empty);
        QVERIFY(tasks.bookmarkStatus("42").value("audit").toBool());
        tasks.setBookmarkSync("43", true, true);
        tasks.receive(next(tasks), page);
        tasks.receive(next(tasks), page);
        QVERIFY(tasks.bookmarkStatus("43").contains("retry"));
        QCOMPARE(index.select("heart", "bookmark:43", 0).cards.size(), 2);
        QVERIFY(tasks.list().isEmpty());
    }

    void refreshLibrary()
    {
        QTemporaryDir dir;
        const auto db = dir.filePath("gallery.db");
        const auto login = [](Library &library)
        {
            auto &accounts = library.accounts();
            for (const auto &item : accounts.list())
            {
                accounts.verify(accounts.begin(item.uid), item.uid, item.name);
            }
        };
        const auto advance = [](Tasks &tasks)
        {
            auto state = decode(tasks.setting("refresh.progress"));
            state.insert("last", 0);
            tasks.save("refresh.progress", encode(state));
            tasks.save("pixiv.lastRequest", "0");
        };
        {
            Library library(db);
            auto &accounts = library.accounts();
            accounts.verify(accounts.begin(), "42", "甲");
            accounts.verify(accounts.begin(), "43", "乙");
            assignWork(library.database(), "11", 0);
            QDir root(dir.filePath("images"));
            QVERIFY(root.mkpath("."));
            QImage image(8, 6, QImage::Format_RGB32);
            image.fill(Qt::red);
            QVERIFY(image.save(root.filePath("11_p0.png")));
            QVERIFY(image.save(root.filePath("11_p1.png")));
            QVERIFY(image.save(root.filePath("12_p0.png")));
            ScanControl scan;
            scanRoot(library.databasePath(), library.addRoot(root.path()), false, scan);
            assignWork(library.database(), "", 0);
            Tasks tasks(library);
            QVERIFY(tasks.nextRefresh().url.isEmpty());
            tasks.configureRefresh(decode(R"({"enabled":true,"uid":"42","workers":["43"]})"));
            QCOMPARE(tasks.refreshInterval(2), 30000);
            const auto first = tasks.nextRefresh();
            QCOMPARE(first.pid, "11");
            QCOMPARE(first.session.uid, "43");
            tasks.receive(first, decode(R"({"body":{"id":"11","userId":"9","pageCount":2,"likeCount":88,"description":"新简介"}})"));
            QVERIFY(tasks.nextRefresh().url.isEmpty());
            QVERIFY(Query(library.database(), "SELECT 1 FROM source_info WHERE json_extract(data,'$.likes')=88").next());
        }
        Library library(db);
        login(library);
        Engine engine(library);
        auto &tasks = engine.tasks;
        advance(tasks);
        QList<Request> requests;
        connect(&engine, &Engine::requestReady, this, [&](const Request &request)
        {
            requests << request;
        });
        engine.schedule();
        QCOMPARE(requests.size(), 1);
        QCOMPARE(requests.first().pid, "12");
        QCOMPARE(requests.first().session.uid, "42");
        engine.receive(requests.first(), QJsonObject(), 429, 90);
        advance(tasks);
        QVERIFY(tasks.nextRefresh().url.isEmpty());
        tasks.save("pixiv.wait", "0");
        auto retry = tasks.nextRefresh();
        QCOMPARE(retry.pid, "12");
        tasks.receive(retry, QJsonObject(), 403);
        advance(tasks);
        const auto secondRound = tasks.nextRefresh();
        QCOMPARE(secondRound.pid, "11");
        tasks.receive(secondRound, decode(R"({"body":{"id":"11","userId":"9","pageCount":2,"likeCount":99}})"));
        QVERIFY(Query(library.database(), "SELECT 1 FROM source_info WHERE json_extract(data,'$.likes')=99 "
            "AND json_extract(data,'$.description')='新简介'").next());
        QVERIFY(tasks.list().isEmpty());
        QCOMPARE(decode(tasks.setting("refresh.progress")).value("round").toInt(), 2);
        auto config = decode(tasks.setting("refresh.config"));
        config.insert("schedule", decode(R"({"trigger":"间隔","expression":"1","timeWindow":{"late":10}})"));
        const auto now = QDateTime::currentSecsSinceEpoch();
        tasks.configureRefresh(config);
        const auto due = decode(tasks.setting("refresh.progress")).value("roundDue").toInteger();
        QVERIFY(due >= now + 60 && due <= QDateTime::currentSecsSinceEpoch() + 70);
        advance(tasks);
        const auto last = tasks.nextRefresh();
        QCOMPARE(last.pid, "12");
        tasks.receive(last, QJsonObject(), 403);
        advance(tasks);
        QVERIFY(tasks.nextRefresh().url.isEmpty());
        config.insert("speed", 1);
        tasks.configureRefresh(config);
        auto progress = decode(tasks.setting("refresh.progress"));
        QCOMPARE(progress.value("roundDue").toInteger(), due);
        progress.insert("roundDue", now - 1);
        progress.insert("roundNominal", now - 1);
        tasks.save("refresh.progress", encode(progress));
        QCOMPARE(tasks.nextRefresh().pid, "11");
        QCOMPARE(decode(tasks.setting("refresh.progress")).value("round").toInt(), 3);
    }

    void workers()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("test.db"));
        auto &accounts = library.accounts();
        accounts.verify(accounts.begin(), "42", "甲");
        accounts.verify(accounts.begin(), "43", "乙");
        Tasks tasks(library);
        const auto options = decode(R"({"mode":"仅建档","input":{"11":[],"12":[]},"workers":["43"]})");
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, tasks.create("收藏", "42", 0, options));
        tasks.create("作品", "42", 0, options);
        const auto run = tasks.list().first();
        const auto request = tasks.next(run);
        QCOMPARE(request.session.uid, "43");
        auto wrong = request;
        wrong.session = accounts.session("42");
        tasks.receive(wrong, QJsonObject(), 403);
        QCOMPARE(tasks.next(run).pid, "11");
        tasks.receive(request, QJsonObject(), 401);
        QVERIFY(tasks.next(run).url.isEmpty());
        accounts.verify(accounts.begin("43"), "43", "乙");
        QVERIFY(tasks.reserveRequest(request.pid));
        tasks.receive(tasks.next(run), decode(R"({"body":{"id":"11","userId":"9","pageCount":1}})"));
        QCOMPARE(library.gallery().cards.first().origins.first().uid, "43");
        QCOMPARE(tasks.next(run).session.uid, "42");
        tasks.save("pixiv.lastRequest", "0");
        qint64 due = 0;
        QVERIFY(!tasks.reserveRequest(tasks.next(run).pid, &due));
        QCOMPARE(due, decode(tasks.setting("pixiv.lastDetail")).value("time").toInteger() + 30000);
        QVERIFY(tasks.reserveRequest());
    }

    void engine()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("queue.db"));
        auto &accounts = library.accounts();
        accounts.verify(accounts.begin(), "42", "甲");
        accounts.verify(accounts.begin(), "43", "乙");
        Engine engine(library);
        auto &tasks = engine.tasks;
        QJsonObject options;
        options.insert("mode", "仅建档");
        options.insert("query", "猫");
        tasks.create("收藏", "42", 0, options);
        tasks.create("搜索", "43", 0, options);
        const auto paused = tasks.create("排行", "43", 0, options);
        tasks.control(paused, "暂停");
        QList<Request> requests;
        connect(&engine, &Engine::requestReady, this, [&](const Request &request)
        {
            requests << request;
        });
        engine.schedule();
        QCOMPARE(requests.size(), 1);
        tasks.save("pixiv.lastRequest", "0");
        engine.schedule();
        QCOMPARE(requests.size(), 2);
        for (const auto &request : std::as_const(requests))
        {
            engine.receive(request, QJsonDocument::fromJson(
                R"({"body":{"works":[{"id":"11"}],"illustManga":{"data":[{"id":"11"}],"total":1},"total":1}})").object(), 200, 0);
        }
        requests.clear();
        tasks.save("pixiv.lastRequest", "0");
        engine.schedule();
        QCOMPARE(requests.size(), 1);
        tasks.save("pixiv.lastRequest", "0");
        engine.schedule();
        QCOMPARE(requests.size(), 2);
        for (const auto &request : std::as_const(requests))
        {
            engine.receive(request, QJsonDocument::fromJson(
                R"({"body":{"id":"11","pageCount":1,"userId":"9"}})").object(), 200, 0);
        }
        engine.schedule();
        const auto gallery = library.gallery();
        QCOMPARE(gallery.cards.size(), 1);
        QCOMPARE(gallery.cards.first().origins.size(), 2);
        QCOMPARE(gallery.files, 0);
        tasks.control(paused, "继续");
        requests.clear();
        tasks.save("pixiv.lastRequest", "0");
        engine.schedule();
        QCOMPARE(requests.size(), 1);
        engine.receive(requests.first(), QJsonObject(), 429, 60);
        QVERIFY(tasks.limited());
        QVERIFY(Tasks::reserveDownload(library.database(), paused, "11") > QDateTime::currentMSecsSinceEpoch());
        QVERIFY(!tasks.reserveRequest());
        tasks.control(paused, "取消");
        QVERIFY(tasks.list(true).isEmpty());
    }

    void original()
    {
        QTemporaryDir dir;
        Job job;
        job.database = dir.filePath("test.db");
        job.id = 1;
        job.pid = "11";
        job.global = QNetworkProxy::NoProxy;
        Library library(job.database);
        auto &accounts = library.accounts();
        accounts.verify(accounts.begin(), "42", "乙");
        Tasks tasks(library);
        QDir(dir.path()).mkdir("images");
        const auto root = library.addRoot(dir.filePath("images"));
        QJsonObject options;
        options.insert("input", parseInput("11").pages);
        options.insert("mode", "直接下载");
        options.insert("description", true);
        options.insert("pattern", "{pid}_p{page}.{ext}");
        tasks.create("作品", "42", root, options);
        tasks.receive(tasks.next(tasks.list().first()), QJsonDocument::fromJson(
            R"({"body":{"id":"11","userId":"9","pageCount":1,"description":"画<br /><a href='https://www.pixiv.net/artworks/12'>illust/12</a>"}})").object());
        QVERIFY(library.gallery().cards.first().source.value("description").toString().startsWith("画"));
        tasks.receive(tasks.next(tasks.list().first()), QJsonDocument::fromJson(
            R"({"body":[{"urls":{"original":"https:\/\/i.pximg.net/img-original/2020/11_p0.png"}}]})").object());
        tasks.next(tasks.list().first());
        job.run = tasks.list().first();
        const auto firstRun = job.run.id;
        QImage image(8, 6, QImage::Format_RGB32);
        image.fill(Qt::red);
        QByteArray png;
        QBuffer bytes(&png);
        bytes.open(QIODevice::WriteOnly);
        QVERIFY(image.save(&bytes, "png"));
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        int hits = 0;
        connect(&server, &QTcpServer::newConnection, this, [&]()
        {
            ++hits;
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket]()
            {
                socket->readAll();
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(png.size()) + "\r\n\r\n" + png);
                socket->disconnectFromHost();
            });
        });
        static QUrl local;
        local = QUrl(QString("http://127.0.0.1:%1/test").arg(server.serverPort()));
        const auto serve = [](const QUrl &, const QString &path, const QNetworkProxy &proxy, Network::Budget &budget,
                              const QByteArray &etag, const std::function<void(const QByteArray &)> &checkpoint)
        {
            return Network::fetch(local, path, proxy, budget, etag, checkpoint);
        };
        QFile json(dir.filePath("images/11-meta.json"));
        QVERIFY(json.open(QIODevice::WriteOnly));
        json.write("existing");
        json.close();
        auto result = archive(job, serve);
        QVERIFY2(result.state == Network::Result::Success, qPrintable(result.message));
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE state='repair'").next());
        QVERIFY(json.remove());
        library.database().script("DELETE FROM original; DELETE FROM file_location; UPDATE task_page SET state='queued'");
        result = archive(job, serve);
        QVERIFY2(result.state == Network::Result::Success, qPrintable(result.message));
        QVERIFY(json.open(QIODevice::ReadOnly));
        const auto data = QJsonDocument::fromJson(json.readAll()).object();
        json.close();
        QFile txt(dir.filePath("images/11-简介-links.txt"));
        QVERIFY(txt.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(txt.readAll()), "画\nhttps://www.pixiv.net/artworks/12");
        QCOMPARE(data.value("idNum").toInt(), 11);
        QCOMPARE(data.value("id").toString(), "11_p0");
        QCOMPARE(data.value("type").toInt(-1), 0);
        QCOMPARE(data.value("userId").toString(), "9");
        QCOMPARE(data.value("original").toString(), "https://i.pximg.net/img-original/2020/11_p0.png");
        QCOMPARE(data.value("fullWidth").toInt(), 8);
        QVERIFY(!data.value("pages").toArray().isEmpty());
        ScanControl scan;
        QVERIFY(json.remove());
        const auto issues = findings(library.database(), inspectLibrary(library.databasePath(), Inspection(), scan));
        QCOMPARE(issues.size(), 1);
        QCOMPARE(issues.first().toObject()["status"].toString(), "档案缺失");
        repairManifest(library.database(), issues.first().toObject()["work"].toInteger());
        QVERIFY(json.exists());
        QCOMPARE(hits, 1);
        QVERIFY(findings(library.database(), inspectLibrary(library.databasePath(), Inspection(), scan)).isEmpty());
        const auto rebuilt = dir.filePath("rebuilt.db");
        rebuildLibrary(rebuilt, QStringList() << dir.filePath("images"), scan);
        Library recovered(rebuilt);
        QVERIFY(Query(recovered.database(), "SELECT 1 FROM original").next());
        Marks marks;
        marks.rating = 5;
        marks.tags << "本地标记";
        marks.categories << "插画";
        library.setMarks(library.gallery().cards.first().id, marks);
        const auto personal = dir.filePath("marks.json");
        exportPersonal(library, personal);
        importPersonal(recovered, personal);
        QCOMPARE(recovered.gallery().cards.first().marks.rating, 5);
        QCOMPARE(recovered.gallery().cards.first().marks.categories, marks.categories);
        QCOMPARE(statistics(recovered).tags.value("本地标记"), 1);
        library.database().script("UPDATE task_page SET state='queued',digest=''");
        QCOMPARE(archive(job, serve).state, Network::Result::Success);
        QCOMPARE(hits, 1);
        const auto card = library.gallery().cards.first();
        QCOMPARE(card.files, 1);
        QCOMPARE(card.cover.bytes, png.size());
        QCOMPARE(card.cover.hash, QString::fromLatin1(QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex()));
        QVERIFY(card.cover.available());
        options.insert("input", parseInput("12").pages);
        options.insert("sidecar", false);
        options.insert("description", false);
        const auto queue = [&]()
        {
            tasks.create("作品", "42", root, options);
            tasks.receive(tasks.next(tasks.list().first()), decode(R"({"body":{"id":"12","userId":"9","pageCount":1,"description":"简介"}})"));
            tasks.receive(tasks.next(tasks.list().first()), decode(
                R"({"body":[{"urls":{"original":"https:\/\/i.pximg.net/img-original/2020/12_p0.png"}}]})"));
            tasks.next(tasks.list().first());
            job.run = tasks.list().first();
            job.pid = "12";
            ++job.id;
        };
        queue();
        tasks.save("pixiv.lastFile", "0");
        const auto deferred = archive(job, serve);
        QCOMPARE(deferred.state, Network::Result::Deferred);
        QCOMPARE(deferred.resumeAt, decode(tasks.setting("pixiv.lastWork")).value("time").toInteger() + 30000);
        tasks.save("downloadSpeed", "0.5");
        QCOMPARE(archive(job, serve).resumeAt, deferred.resumeAt + 90000);
        QCOMPARE(hits, 1);
        tasks.save("pixiv.lastWork", "");
        QCOMPARE(archive(job, serve).state, Network::Result::Success);
        QCOMPARE(hits, 2);
        QCOMPARE(library.gallery().cards.first().cover.id, card.cover.id);
        // 另一件已开始，原任务续传只需遵守逐文件间隔，不能挤占下一个作品名额。
        tasks.save("pixiv.lastFile", "0");
        QCOMPARE(Tasks::reserveDownload(library.database(), firstRun, "11"), 0);
        QCOMPARE(decode(tasks.setting("pixiv.lastWork")).value("pid").toString(), "12");
        QVERIFY(!QFile::exists(dir.filePath("images/12_p0.png")));
        QVERIFY(!QFile::exists(dir.filePath("images/12-meta.json")));
        QVERIFY(!QFile::exists(dir.filePath("images/12-简介.txt")));
        QVERIFY(Query(library.database(), "SELECT 1 FROM source_info WHERE json_extract(data,'$.description')='简介'").next());
        queue();
        library.database().script("INSERT INTO exclusion VALUES('画师','9',-1)");
        QCOMPARE(archive(job, serve).state, Network::Result::Success);
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE id=3 AND reason='画师黑名单'").next());
        library.database().script("DELETE FROM exclusion; INSERT INTO exclusion VALUES('忽略页','12',0)");
        queue();
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE id=4 AND state='skipped' AND reason='已忽略此页'").next());
        QCOMPARE(hits, 2);
        auto &db = library.database();
        db.script("DELETE FROM exclusion");
        const auto content = duplicateContents(db).first();
        applyCopy(db, planCopy(copies(db, content), CopyAction::Remove, 0, 0));
        QVERIFY(library.gallery().cards.first().cover.available());
        const auto moveAside = [](const Location &file)
        {
            return QFile::rename(file.path(), file.path() + ".bin");
        };
        applyCopy(db, planCopy(copies(db, content), CopyAction::Trash, 0, 0), true, moveAside);
        queue();
        tasks.save("pixiv.lastFile", "0");
        QCOMPARE(archive(job, serve).state, Network::Result::Success);
        QCOMPARE(hits, 3);
        QVERIFY(library.gallery().cards.first().cover.available());
        queue();
        tasks.save("pixiv.lastWork", "");
        QCOMPARE(archive(job, serve).state, Network::Result::Success);
        QCOMPARE(hits, 3);
        QVERIFY(tasks.setting("pixiv.lastWork").isEmpty());
    }

    void preview()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("test.db");
        QJsonObject options;
        options.insert("input", parseInput("11\n12").pages);
        const auto detail = QJsonDocument::fromJson(R"({"body":{"id":"11","userId":"9","userName":"甲","title":"测试","pageCount":1,"tags":{"tags":[{"tag":"猫"}]}}})").object();
        {
            Library library(path);
            auto &accounts = library.accounts();
            accounts.verify(accounts.begin(), "42", "乙");
            Tasks tasks(library);
            QDir(dir.path()).mkdir("images");
            const auto root = library.addRoot(dir.filePath("images"));
            const auto run = tasks.create("作品", "42", root, options);
            const auto next = [&]()
            {
                return tasks.next(tasks.list().first());
            };
            tasks.receive(next(), detail);
            tasks.receive(next(), QJsonDocument::fromJson(R"({"body":[{"urls":{"original":"https:\/\/i.pximg.net/img-original/2020/11_p0.png"}}]})").object());
            tasks.receive(next(), QJsonObject(), 403);
            next();
            QCOMPARE(tasks.list().first().phase, "preview");
            tasks.choose(run, 1, false);
        }
        Library library(path);
        Tasks tasks(library);
        QCOMPARE(tasks.list().first().phase, "preview");
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE selected=0").next());
        tasks.control(1, "确认");
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_page WHERE state='skipped'").next());
        const auto card = library.gallery().cards.first();
        QCOMPARE(card.pid, "11");
        QCOMPARE(card.files, 0);
        QCOMPARE(card.tags.first(), "猫");
        QCOMPARE(card.origins.first().uid, "42");
    }

    void sources()
    {
        QJsonObject options;
        options.insert("query", "猫 & 海");
        QVERIFY(Pixiv::request("搜索", "42", options, 0).isValid());
        const auto read = [](const char *json)
        {
            return QJsonDocument::fromJson(json).object();
        };
        const auto search = read(R"({"body":{"illustManga":{"data":[{"id":"11"}],"total":1}}})");
        const auto rank = read(R"({"contents":[{"illust_id":11,"rank":3}],"next":false})");
        const auto profile = read(R"({"body":{"illusts":{"11":null},"manga":{"20":null}}})");
        const auto saved = read(R"({"body":{"works":[{"id":"11"}],"total":1}})");
        const auto following = read(R"({"body":{"users":[{"userId":"42","userName":"甲"}],"total":1}})");
        const auto feed = read(R"({"body":{"page":{"ids":["11"]}}})");
        QCOMPARE(Pixiv::list("搜索", options, search, 0).ids.first(), "11");
        QCOMPARE(Pixiv::list("排行", options, rank, 0).ranks.value("11"), 3);
        QCOMPARE(Pixiv::list("画师", options, profile, 0).ids.first(), "20");
        QCOMPARE(Pixiv::list("收藏", options, saved, 0).ids.first(), "11");
        QCOMPARE(Pixiv::list("关注", options, following, 0).artists.value("42"), "甲");
        QVERIFY(!Pixiv::list("关注新作", options, feed, 0).complete);
        QVERIFY(!Pixiv::image(QUrl("https://i.pximg.net.evil.test/")));
    }

    void filtering()
    {
        QJsonObject rule;
        rule.insert("field", "width");
        rule.insert("op", "至少");
        rule.insert("value", "1920");
        QJsonObject preset;
        preset.insert("schemaVersion", 1);
        preset.insert("rule", rule);
        QJsonArray pages;
        for (int i = 0; i < 20; ++i)
        {
            QJsonObject page;
            page.insert("width", i > 0 && i <= 5 ? 1920 : 100);
            pages.append(page);
        }
        QList<int> counts;
        for (const auto &mode : Rules::modes())
        {
            preset.insert("mode", mode);
            const auto rows = Rules::evaluate(preset, QJsonObject(), pages);
            int selected = 0;
            for (const auto &row : rows)
            {
                selected += row.match;
            }
            counts << selected;
        }
        QList<int> expected;
        expected << 20 << 0 << 0 << 5;
        QCOMPARE(counts, expected);
        pages.append(QJsonObject());
        QCOMPARE(Rules::evaluate(preset, QJsonObject(), pages).last().match, -1);
        const auto composite = decode(R"({"schemaVersion":1,"mode":"逐页","rule":{"op":"AND","children":[
            {"field":"ai","op":"等于","value":"false"},
            {"op":"NOT","children":[{"field":"bookmarks","op":"至多","value":"99"}]}]}})");
        QJsonObject work;
        work.insert("bookmarks", 100);
        work.insert("ai", "unknown");
        QCOMPARE(Rules::evaluate(composite, work, pages).first().match, 0);
        work.insert("ai", "false");
        QCOMPARE(Rules::evaluate(decode(encode(composite)), work, pages).first().match, 1);
        work.insert("bookmarks", 30);
        QVERIFY(Rules::evaluate(composite, work, pages).first().mayPass);
        work.insert("ai", "true");
        QVERIFY(!Rules::evaluate(composite, work, pages).first().mayPass);
        work.insert("ai", "false");
        work.remove("bookmarks");
        QCOMPARE(Rules::evaluate(composite, work, pages).first().match, -1);
        rule.insert("op", "正则");
        rule.insert("value", "[");
        preset.insert("rule", rule);
        QVERIFY_THROWS_EXCEPTION(std::invalid_argument, Rules::validate(preset));
    }

    void input()
    {
        const auto meta = R"({"idNum":123,"id":"123_p0","index":0,"type":1,"pageCount":3})";
        QCOMPARE(parseInput(meta).pages, decode(R"({"123":[]})"));
        const auto results = parseInput(R"([{"idNum":123,"id":"123_p2","type":1,"index":2,"pageCount":3},
            {"idNum":124,"id":"124","type":2},{"idNum":125,"id":"125","type":3},
            {"idNum":126,"id":"127_p0","type":0}])");
        QCOMPARE(results.pages, decode(R"({"123":[2],"124":[0]})"));
        QCOMPARE(results.messages.size(), 2);
        const auto input = parseInput("pid,page\n12,1\n\"12\",0\n13\nhttps://www.pixiv.net/en/artworks/13\n"
                                      "https://other.test/artworks/99\n14,-1");
        QCOMPARE(input.pages.size(), 2);
        QCOMPARE(input.pages.value("12").toArray().size(), 2);
        QCOMPARE(input.messages.size(), 3);
        QCOMPARE(parseInput("https://www.pixiv.net/users/24", true).pages.keys().first(), "24");
        QJsonObject work, page;
        work.insert("id", "42");
        work.insert("artistName", "a/b");
        work.insert("artistId", "56");
        work.insert("pageCount", 2);
        page.insert("page", 0);
        page.insert("ext", "jpg");
        work.insert("title", "猫:昼");
        QCOMPARE(targetName(defaultPattern, work, page, ""), "pixiv/a／b-56/a／b_pid42_猫：昼p0.jpg");
        QCOMPARE(targetName("{user}/{id}-{title}", work, page, ""), "a／b/42_p0-猫：昼.jpg");
        QCOMPARE(targetName(legacyPattern, work, page, ""), "a_b (UID56)/42_p0.jpg");
        work.insert("bookmarks", 1250);
        work.insert("rank", 3);
        QCOMPARE(targetName("[{series_title}/]{rank}-{id}-[评价{AI}]{bmk_1000}", work, page, ""), "#3-42_p0-1000+.jpg");
        const QStringList invalid =
        {
            "../{pid}_{page}.{ext}", "{pid}.{ext}", "NUL/{pid}_{page}.{ext}"
        };
        for (const auto &bad : invalid)
        {
            QVERIFY_THROWS_EXCEPTION(std::invalid_argument, targetName(bad, work, page, ""));
        }
    }
};

QTEST_GUILESS_MAIN(DownloadTest)
#include "download_test.moc"
