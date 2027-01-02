#include "MainWindow.h"
#include "DownloadForms.h"
#include "download/Input.h"
#include "components/Layouts.h"
#include "components/Feedback.h"
#include "CompareView.h"
#include "GalleryView.h"
#include "PageCanvas.h"
#include "Keys.h"
#include "LoginView.h"
#include "AccountDialog.h"
#include "OAuthBrowser.h"
#include "OAuthDialog.h"
#include <QCryptographicHash>
#include <QTcpSocket>
#include <QUrlQuery>
#include <QLineEdit>
#include <QListWidget>
#include "ArchiveDialog.h"
#include "library/Scan.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QJsonDocument>
#include <QLabel>
#include <QLabel>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QScreen>
#include <QSignalSpy>
#include <QSpinBox>
#include <QScrollBar>
#include <QSplitter>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QWindow>
#include <qpa/qplatformnativeinterface.h>

class DesktopTest : public QObject
{
    Q_OBJECT

signals:
    void browserOpened(const QUrl &url);

private slots:
    void components()
    {
        Style::SettingsGroup group("浏览");
        auto *mode = new QComboBox;
        mode->addItems(QStringList() << "网格" << "瀑布流");
        group.add("布局", mode);
        auto *pages = new Style::Segments(QStringList() << "单页" << "双页");
        group.add("阅读模式", pages, "左右翻页");
        pages->setCurrentIndex(1);
        QVERIFY(group.filter("瀑布流"));
        QVERIFY(!mode->isHidden() && pages->isHidden());
        QVERIFY(group.filter("左右翻页"));
        QVERIFY(mode->isHidden() && !pages->isHidden());
        QVERIFY(group.filter(""));
        QCOMPARE(pages->currentIndex(), 1);
        QTimer::singleShot(0, &group, []()
        {
            QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Return);
        });
        QVERIFY(!Style::confirm(&group, "确认", "移除？", QMessageBox::Cancel, Style::Button::Danger));
    }

    void loginTargets()
    {
        QVERIFY(LoginView::allowed(QUrl("https://accounts.pixiv.net/login")));
        QVERIFY(LoginView::allowed(QUrl("https://www.pixiv.net/")));
        QVERIFY(!LoginView::allowed(QUrl("https://www.pixiv.net.example.org/")));
        QVERIFY(!LoginView::allowed(QUrl("https://other@www.pixiv.net/")));
        QVERIFY(!LoginView::allowed(QUrl("http://accounts.pixiv.net/")));
        QVERIFY(!LoginView::allowed(QUrl("https://www.pixiv.net:8443/")));
        QVERIFY(!LoginView::allowed(QUrl("file:///C:/test")));
    }

    void oauthBrowser()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("login.db"));
        AccountDialog accounts(library.accounts(), nullptr);
        auto *method = accounts.findChild<QComboBox *>("loginMethod");
        QVERIFY(method && method->currentText() == "OAuth 登录" && method->itemText(1) == "网页登录");
        QTimer::singleShot(0, &accounts, []()
        {
            auto *dialog = QApplication::activeModalWidget();
            QVERIFY(dynamic_cast<OAuthDialog *>(dialog));
            auto *preset = dialog->findChild<QComboBox *>("oauthPreset");
            QVERIFY(preset && preset->count() == 2);
            preset->setCurrentIndex(0);
            QVERIFY(dialog->findChild<QLineEdit *>("oauthClientId")->isHidden());
            QVERIFY(dialog->findChild<QPushButton *>("oauthUseWeb"));
            dialog->close();
        });
        accounts.findChild<QPushButton *>("addAccount")->click();
        QVERIFY(library.accounts().list().isEmpty());

        // 拒绝后在同一窗口重试，不能重用旧回调或拉起真实浏览器。
        OAuthDialog dialog(nullptr, library.accounts(), QString(), Profiles(dir.path()));
        dialog.show();
        auto *start = dialog.findChild<QPushButton *>("oauthStart");
        QSignalSpy opened(this, &DesktopTest::browserOpened);
        const auto open = [&]()
        {
            QDesktopServices::setUrlHandler("https", this, "browserOpened");
            start->click();
            QDesktopServices::unsetUrlHandler("https");
        };
        open();
        QCOMPARE(opened.size(), 1);
        const QUrlQuery first(opened.first().first().toUrl());
        QTcpSocket denial;
        const auto port = QUrl(first.queryItemValue("redirect_uri")).port();
        denial.connectToHost(QHostAddress::LocalHost, port);
        denial.write("GET /oauth/callback?error=access_denied&state=" + first.queryItemValue("state").toLatin1()
            + " HTTP/1.1\r\nHost: 127.0.0.1:" + QByteArray::number(port) + "\r\n\r\n");
        QTRY_VERIFY(start->isEnabled() && dialog.isVisible());
        QVERIFY(dialog.findChild<QLabel *>("oauthStatus")->text().contains("未获得"));
        open();
        QCOMPARE(opened.size(), 2);
        QVERIFY(QUrlQuery(opened.last().first().toUrl()).queryItemValue("state") != first.queryItemValue("state"));
        dialog.close();

        OAuthBrowser callback;
        const auto url = callback.start(OAuthGrant::androidId);
        const QUrlQuery query(url);
        QCOMPARE(query.queryItemValue("client"), "pixiv-android");
        QCOMPARE(query.queryItemValue("client_id"), OAuthGrant::androidId);
        QVERIFY(!query.hasQueryItem("client_secret"));
        const auto state = query.queryItemValue("state");
        const auto address = "127.0.0.1:" + QByteArray::number(callback.serverPort());
        QCOMPARE(query.queryItemValue("redirect_uri"), "http://" + address + "/oauth/callback");
        QVERIFY(!state.isEmpty());
        QSignalSpy done(&callback, &OAuthBrowser::completed);
        const auto get = [&](const QByteArray &params)
        {
            QTcpSocket socket;
            socket.connectToHost(QHostAddress::LocalHost, callback.serverPort());
            socket.write("GET /oauth/callback?" + params + " HTTP/1.1\r\nHost: " + address + "\r\n\r\n");
            QTRY_VERIFY(socket.bytesAvailable() > 0);
        };
        get("state=wrong&code=test");
        get("state=" + state.toLatin1() + "&code=a&code=b");
        QVERIFY(done.isEmpty());
        get("state=" + state.toLatin1() + "&code=test");
        QVERIFY(!callback.isListening() && done.size() == 1);
        const auto code = done.first().first().value<OAuthCode>();
        QCOMPARE(code.code, "test");
        QCOMPARE(QCryptographicHash::hash(code.verifier.toLatin1(), QCryptographicHash::Sha256)
            .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals),
            query.queryItemValue("code_challenge").toLatin1());
    }

    void bookmarkFilters()
    {
        QTemporaryDir dir;
        Settings settings(dir.filePath("config/settings.json"));
        QVERIFY(settings.load().isEmpty());
        Library library(settings.databasePath());
        auto &accounts = library.accounts();
        const auto uids = QStringList() << "11" << "22" << "33";
        for (const auto &uid : uids)
        {
            accounts.verify(accounts.begin(), uid, "账号" + uid);
            Observation source;
            source.entry = "收藏同步";
            source.bookmarked = true;
            const auto pids = QStringList() << uid << "99";
            for (const auto &pid : pids)
            {
                const auto work = assignWork(library.database(), pid, -1);
                saveSource(library.database(), work, pid, decode(R"({"title":"海"})"));
                accounts.observe(accounts.session(uid), work, source);
            }
            accounts.signOut(uid);
        }
        MainWindow window(settings, library);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *view = window.findChild<GalleryView *>();
        auto *choice = window.findChild<QComboBox *>("bookmarkAccounts");
        auto *mode = window.findChild<Style::Segments *>("bookmarkMode");
        QSignalSpy requests(window.findChild<Engine *>(), &Engine::requestReady);
        window.findChild<QPushButton *>("heart")->click();
        QCOMPARE(view->cards().size(), 4);
        mode->setCurrentIndex(1);
        QCOMPARE(view->cards().size(), 1);
        QCOMPARE(view->cards().first().pid, "99");
        mode->setCurrentIndex(0);
        QTimer::singleShot(0, &window, []()
        {
            auto *dialog = QApplication::activeModalWidget();
            dialog->findChild<QTableWidget *>("bookmarkList")->item(2, 0)->setCheckState(Qt::Unchecked);
            dialog->findChild<QPushButton *>("applyBookmarkAccounts")->click();
        });
        window.findChild<QPushButton *>("bookmarkManage")->click();
        QCOMPARE(view->cards().size(), 3);
        choice->setCurrentIndex(choice->findData("22"));
        QCOMPARE(view->cards().size(), 2);
        choice->setCurrentIndex(choice->findData("group"));
        QCOMPARE(view->cards().size(), 3);
        QVERIFY(requests.isEmpty());
    }

    void downloadLimits()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("test.db"));
        Engine engine(library);
        for (const int limit : {2048, 0})
        {
            QTimer::singleShot(0, [limit]()
            {
                auto *dialog = QApplication::activeModalWidget();
                auto *bandwidth = dialog->findChild<QSpinBox *>("downloadBandwidth");
                auto *speed = dialog->findChild<QDoubleSpinBox *>("downloadSpeed");
                auto *estimate = dialog->findChild<QLabel *>("downloadInterval");
                QCOMPARE(bandwidth->value(), limit ? 0 : 2048);
                QCOMPARE(speed->value(), limit ? 2.0 : 0.5);
                bandwidth->setValue(limit);
                speed->setValue(0.5);
                QVERIFY(estimate->text().contains("120.0 秒"));
                dialog->findChild<QPushButton *>()->click();
            });
            DownloadForms::network(nullptr, engine, Run());
            QCOMPARE(engine.tasks.networkValue("rate", -1), limit);
            QCOMPARE(engine.tasks.downloadSpeed(), 0.5);
        }
    }

    void refreshEstimate()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("test.db"));
        QDir root(dir.filePath("images"));
        QVERIFY(root.mkpath("."));
        QImage image(8, 6, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(root.filePath("11_p0.png")));
        QVERIFY(image.save(root.filePath("11_p1.png")));
        QVERIFY(image.save(root.filePath("12_p0.png")));
        ScanControl scan;
        scanRoot(library.databasePath(), library.addRoot(root.path()), false, scan);
        Engine engine(library);
        QTimer::singleShot(0, []()
        {
            auto *plans = QApplication::activeModalWidget();
            for (auto *button : plans->findChildren<QPushButton *>())
            {
                if (button->text() == "全库资料更新")
                {
                    QTimer::singleShot(0, []()
                    {
                        auto *dialog = QApplication::activeModalWidget();
                        auto *estimate = dialog->findChild<QLabel *>("refreshEstimate");
                        auto *speed = dialog->findChild<QDoubleSpinBox *>("refreshSpeed");
                        QCOMPARE(speed->value(), 2.0);
                        QVERIFY(estimate->text().contains("一轮约 1 分钟"));
                        speed->setValue(1);
                        QVERIFY(estimate->text().contains("一轮约 2 分钟"));
                        auto *trigger = dialog->findChild<QComboBox *>("trigger");
                        QCOMPARE(trigger->currentText(), "持续");
                        trigger->setCurrentText("每日");
                        auto *mode = dialog->findChild<QComboBox *>("randomMode");
                        QVERIFY(mode->isVisible());
                        mode->setCurrentText("当天随机");
                        QCOMPARE(mode->currentIndex(), 2);
                        dialog->close();
                    });
                    button->click();
                    break;
                }
            }
            plans->close();
        });
        DownloadForms::automation(nullptr, library, engine, false);
    }

    void firstDownload()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("test.db"));
        Tasks tasks(library);
        Run run;
        QDir(dir.path()).mkdir("images");
        run.root = library.addRoot(dir.filePath("images"));
        run.options.insert("pattern", defaultPattern);
        const QList<QMessageBox::StandardButton> choices =
        {
            QMessageBox::No, QMessageBox::Yes
        };
        for (auto choice : choices)
        {
            QVERIFY(tasks.needsConfirmation(run));
            QTimer::singleShot(0, [choice]()
            {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                QVERIFY(box && box->text().contains("画师_pid12345_星空p0.png"));
                box->button(choice)->click();
            });
            QCOMPARE(DownloadForms::confirmNaming(nullptr, library, tasks, run.root, run.options), choice == QMessageBox::Yes);
        }
        QVERIFY(!tasks.needsConfirmation(run));
        run.options.insert("pattern", "{id}");
        QVERIFY(tasks.needsConfirmation(run));
    }

    void artistBookmarkForm()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("artist.db"));
        library.accounts().verify(library.accounts().begin(), "42", "下载");
        library.accounts().verify(library.accounts().begin(), "43", "收藏");
        Tasks tasks(library);
        QDir(dir.path()).mkdir("images");
        tasks.save(tasks.namingKey(library.addRoot(dir.filePath("images")), defaultPattern), "1");
        QTimer::singleShot(0, []()
        {
            auto *form = QApplication::activeModalWidget();
            auto *enabled = form->findChild<QCheckBox *>("autoBookmark");
            auto *account = form->findChild<QComboBox *>("bookmarkAccount");
            auto *visibility = form->findChild<QComboBox *>("bookmarkVisibility");
            QVERIFY(!enabled->isChecked() && !account->isEnabled());
            QCOMPARE(account->currentIndex(), -1);
            QCOMPARE(visibility->currentText(), "非公开");
            auto *embed = form->findChild<QCheckBox *>("embedTimeline");
            auto *gif = form->findChild<QCheckBox *>("ugoira_gif");
            QVERIFY(embed->isChecked() && !gif->isChecked());
            embed->click();
            gif->click();
            form->findChild<QCheckBox *>("ugoira_mp4")->click();
            auto *mode = form->findChild<QComboBox *>("randomMode");
            QCOMPARE(mode->currentText(), "固定时间");
            mode->setCurrentText("自定义范围");
            form->findChild<QSpinBox *>("randomEarly")->setValue(3);
            form->findChild<QSpinBox *>("randomLate")->setValue(7);
            form->findChild<QComboBox *>("randomUnit")->setCurrentText("分钟");
            enabled->click();
            account->setCurrentIndex(account->findData("43"));
            visibility->setCurrentText("公开");
            form->findChild<QPushButton *>("saveSubscription")->click();
        });
        DownloadForms::subscribe(nullptr, library, tasks, "42", QStringList() << "9");
        Plan plan;
        plan.source = tasks.list().first();
        plan.artist = "9";
        Query saved(library.database(), "SELECT snapshot FROM task_plan");
        QVERIFY(saved.next());
        plan.schedule.window = TimeWindow::read(decode(saved.text()).value("timeWindow"));
        QCOMPARE(plan.schedule.window.early, 180);
        QCOMPARE(plan.schedule.window.late, 420);
        QCOMPARE(plan.source.uid, "42");
        QTimer::singleShot(0, []()
        {
            auto *form = QApplication::activeModalWidget();
            auto *enabled = form->findChild<QCheckBox *>("autoBookmark");
            QVERIFY(enabled->isChecked());
            QCOMPARE(form->findChild<QComboBox *>("randomUnit")->currentText(), "分钟");
            QCOMPARE(form->findChild<QSpinBox *>("randomLate")->value(), 7);
            QCOMPARE(form->findChild<QComboBox *>("bookmarkAccount")->currentData().toString(), "43");
            QCOMPARE(form->findChild<QComboBox *>("bookmarkVisibility")->currentText(), "公开");
            QVERIFY(!form->findChild<QCheckBox *>("embedTimeline")->isChecked());
            QVERIFY(form->findChild<QCheckBox *>("ugoira_gif")->isChecked());
            QVERIFY(form->findChild<QCheckBox *>("ugoira_mp4")->isChecked());
            form->findChild<QCheckBox *>("ugoira_gif")->click();
            enabled->click();
            for (auto *button : form->findChildren<QPushButton *>())
            {
                if (button->text() == "保存计划")
                {
                    button->click();
                    break;
                }
            }
        });
        DownloadForms::schedule(nullptr, library, tasks, plan, plan.source.plan);
        QVERIFY(Query(library.database(), R"(SELECT 1 FROM task_plan WHERE json_extract(snapshot,'$.ugoiraFormats')='["mp4"]')").next());
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_plan WHERE json_extract(snapshot,'$.autoBookmark') IS NULL").next());
    }

    void downloads()
    {
        QTemporaryDir dir;
        Settings settings(dir.filePath("config/settings.json"));
        settings.load();
        Library library(settings.databasePath());
        auto &accounts = library.accounts();
        accounts.verify(accounts.begin(), "42", "甲");
        accounts.signOut("42");
        MainWindow window(settings, library);
        window.show();
        QTimer::singleShot(0, &window, [&window]()
        {
            auto *dialog = QApplication::activeModalWidget();
            QCOMPARE(dialog->objectName(), "newTask");
            dialog->findChild<QPlainTextEdit *>("taskInput")->setPlainText("123");
            dialog->findChild<QComboBox *>("taskMode")->setCurrentText("仅建档");
            QVERIFY(!dialog->findChild<QCheckBox *>("embedTimeline")->isEnabled());
            QTimer::singleShot(0, &window, []()
            {
                auto *manager = QApplication::activeModalWidget();
                QCOMPARE(manager->objectName(), "downloads");
                QVERIFY(manager->findChild<QComboBox *>("taskRuns")->currentText().contains("等待账号"));
                manager->close();
            });
            dialog->findChild<QPushButton *>("submitTask")->click();
        });
        window.findChild<QPushButton *>("newDownload")->click();
        QVERIFY(Query(library.database(), "SELECT 1 FROM discovery WHERE pid='123' AND state='pending'").next());
        QTimer::singleShot(0, &window, [&window]()
        {
            auto *plans = QApplication::activeModalWidget();
            QTimer::singleShot(0, &window, []()
            {
                auto *form = QApplication::activeModalWidget();
                auto *ids = form->findChild<QPlainTextEdit *>("artistIds");
                auto *scope = form->findChild<QComboBox *>("history");
                ids->setPlainText("7");
                QCOMPARE(scope->currentText(), "全部历史");
                ids->setPlainText("7\n8");
                QCOMPARE(scope->currentText(), "仅未来");
                scope->setCurrentText("仅建档");
                QVERIFY(!form->findChild<QCheckBox *>("autoBookmark")->isVisible());
                form->findChild<QPushButton *>("saveSubscription")->click();
            });
            for (auto *button : plans->findChildren<QPushButton *>())
            {
                if (button->text() == "订阅画师")
                {
                    button->click();
                    break;
                }
            }
            plans->close();
        });
        window.findChild<QPushButton *>("follow")->click();
        QVERIFY(Query(library.database(), "SELECT 1 FROM task_plan WHERE artist='8' AND full_due>0").next());
    }

    void reader()
    {
        QJsonObject keys;
        QVERIFY(Keys::conflict(keys).isEmpty());
        keys.insert("快速预览", "Return");
        QVERIFY(!Keys::conflict(keys).isEmpty());
        QTemporaryDir dir;
        Settings settings(dir.filePath("config/settings.json"));
        QVERIFY(settings.load().isEmpty());
        Library library(settings.databasePath());
        QDir root(dir.filePath("原图"));
        QVERIFY(root.mkpath("."));
        QImage image(1200, 1800, QImage::Format_RGB32);
        image.fill(Qt::green);
        QVERIFY(image.save(root.filePath("123_p0.png")));
        ScanControl scan;
        scanRoot(library.databasePath(), library.addRoot(root.path()), false, scan);
        CompareView compare;
        QSignalSpy ready(&compare, &CompareView::ready);
        const auto cover = library.gallery().cards.first().cover;
        compare.showPair(cover, cover);
        QTRY_VERIFY(ready.last().first().toBool());
        compare.setMode(1);
        const auto center = compare.rect().center();
        QCOMPARE(compare.grab().toImage().pixelColor(center), QColor(Qt::green));
        compare.zoomBy(2);
        QTRY_VERIFY(ready.last().first().toBool());
        compare.setMode(2);
        QCOMPARE(compare.grab().toImage().pixelColor(center), QColor(Qt::black));
        MainWindow window(settings, library);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *view = window.findChild<GalleryView *>();
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(60, 55));
        QTimer::singleShot(0, &window, []()
        {
            auto *files = QApplication::activeModalWidget();
            files->findChild<QComboBox *>("copyActions")->setCurrentText("删除本地文件");
            QTimer::singleShot(0, files, []()
            {
                auto *preview = QApplication::activeModalWidget();
                auto *apply = preview->findChild<QPushButton *>("applyCopy");
                QVERIFY(!apply->isEnabled());
                preview->findChild<QCheckBox *>("lastOriginal")->click();
                QVERIFY(apply->isEnabled());
                preview->close();
            });
            files->findChild<QPushButton *>("previewCopy")->click();
            files->close();
        });
        window.findChild<QPushButton *>("manageFile")->click();
        QVERIFY(view->cards().first().cover.available());
        QTest::keyClick(view, Qt::Key_D, Qt::ControlModifier);
        QTest::keyClick(view, Qt::Key_4);
        QVERIFY(view->cards().first().marks.favorite);
        QCOMPARE(view->cards().first().marks.rating, 4);
        auto &accounts = library.accounts();
        accounts.verify(accounts.begin(), "11", "甲");
        accounts.verify(accounts.begin(), "22", "乙");
        Observation source;
        source.entry = "搜索";
        accounts.observe(accounts.session("22"), view->selected(), source);
        QTimer::singleShot(0, &window, []()
        {
            auto *dialog = QApplication::activeModalWidget();
            dialog->findChild<QTableWidget *>("accountList")->selectRow(1);
            dialog->findChild<QPushButton *>("switchAccount")->click();
            dialog->findChild<QPushButton *>("filterAccount")->click();
        });
        window.findChild<QPushButton *>("account")->click();
        QVERIFY(accounts.list().last().selected);
        QCOMPARE(window.findChild<QLineEdit *>("search")->text(), "account:22");
        QCOMPARE(view->cards().size(), 1);
        window.findChild<QPushButton *>("all")->click();
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(60, 55));
        const auto selected = view->selected();
        QVERIFY(selected);
        auto *search = window.findChild<QLineEdit *>("search");
        window.resize(1150, 700);
        search->setFocus();
        QTest::keyClicks(search, "123");
        QCOMPARE(search->text(), "123");
        QTest::keyClick(search, Qt::Key_Return);
        QCOMPARE(view->cards().size(), 1);
        QCOMPARE(view->cards().first().marks.rating, 4);
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(60, 55));
        const Qt::Key keysToTest[] =
        {
            Qt::Key_Space, Qt::Key_Return
        };
        for (auto code : keysToTest)
        {
            bool opened = false;
            QTimer::singleShot(20, &window, [&]()
            {
                auto *dialog = QApplication::activeModalWidget();
                if (dialog)
                {
                    QTest::keyClick(dialog, Qt::Key_F11);
                    opened = dialog->objectName() == "reader" && dialog->isFullScreen();
                    QTest::keyClick(dialog, Qt::Key_Escape);
                    dialog->close();
                }
            });
            QTest::keyClick(view, code);
            QVERIFY(opened);
            QCOMPARE(view->selected(), selected);
        }
        QTimer::singleShot(0, &window, []()
        {
            auto *home = QApplication::activeModalWidget();
            home->close();
            QCOMPARE(home->objectName(), "dashboard");
            const auto totals = home->findChild<QLabel *>("totals")->text();
            home->findChild<QPushButton *>("recount")->click();
            QCOMPARE(home->findChild<QLabel *>("totals")->text(), totals);
            QCOMPARE(home->findChild<QListWidget *>("recentVisits")->count(), 1);
        });
        window.findChild<QPushButton *>("home")->click();
    }

    void waterfall()
    {
        QTemporaryDir dir;
        Library library(dir.filePath("index.db"));
        QDir root(dir.filePath("图片"));
        QVERIFY(root.mkpath("."));
        QImage image(420, 420, QImage::Format_RGB32);
        for (int i = 1; i <= 12; ++i)
        {
            image.fill(i == 1 ? Qt::blue : Qt::red);
            QVERIFY(image.save(root.filePath(QString("%1_p0.png").arg(i))));
        }
        library.addRoot(root.path());
        ArchiveDialog manager(library, nullptr);
        manager.manage();
        manager.findChild<QPushButton *>("scan")->click();
        manager.close();
        QTRY_VERIFY(!manager.busy());
        QCOMPARE(library.roots().first().state, "ready");
        manager.showInspections();
        manager.findChild<QPushButton *>("verify")->click();
        QVERIFY(manager.busy());
        QTRY_VERIFY(!manager.busy());
        QVERIFY(Query(library.database(), "SELECT 1 FROM inspection WHERE state='done'").next());
        manager.findChild<QComboBox *>("randomMode")->setCurrentText("周期内随机");
        manager.findChild<QCheckBox *>("weeklyInspection")->click();
        auto *apply = manager.findChild<QPushButton *>("applyInspectionTime");
        apply->click();
        Tasks tasks(library);
        const auto plan = decode(tasks.setting("inspect.plan"));
        QVERIFY(plan.value("window").toObject().value("whole").toBool());
        QVERIFY(plan.value("due").toInteger() <= plan.value("nominal").toInteger());
        apply->click();
        QCOMPARE(decode(tasks.setting("inspect.plan")), plan);
        manager.close();
        auto cards = library.gallery().cards;
        std::sort(cards.begin(), cards.end(), [](const Card &a, const Card &b)
        {
            return a.pid.toInt() > b.pid.toInt();
        });
        GalleryView view(library.thumbnailPath());
        view.resize(310, 230);
        view.setCards(cards, 0);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        auto *bar = view.verticalScrollBar();
        // 此处只有一列正方形图，每张都要给两行说明留出空间。
        const int minimum = view.viewport()->width() - 24 + view.fontMetrics().height() * 2;
        QVERIFY(bar->maximum() + bar->pageStep() >= cards.size() * minimum);
        bar->setValue(bar->maximum());
        const auto color = [&]()
        {
            return view.viewport()->grab().toImage().pixelColor(70, 60);
        };
        QTRY_COMPARE(color(), QColor(Qt::blue));
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(80, 70));
        QCOMPARE(view.selected(), cards.last().id);
        bar->setValue(0);
        QTRY_COMPARE(color(), QColor(Qt::red));
        QVERIFY(GalleryView::trimCache(library.thumbnailPath(), 10000000) > 0);
        const auto foreign = library.thumbnailPath() + "/v1/aa/" + QString(64, 'a') + ".png";
        QVERIFY(QDir().mkpath(QFileInfo(foreign).absolutePath()));
        QVERIFY(image.save(foreign));
        QCOMPARE(GalleryView::trimCache(library.thumbnailPath(), 0), QFileInfo(foreign).size());
        QVERIFY(QFileInfo::exists(foreign));
        QSignalSpy rebuilt(&view, &GalleryView::cacheRebuilt);
        view.rebuildCache();
        QTRY_COMPARE(rebuilt.size(), 1);
        QTRY_COMPARE(color(), QColor(Qt::red));
        QVERIFY(cards.first().cover.available());
        for (int mode = GalleryView::Waterfall; mode <= GalleryView::Artist; ++mode)
        {
            view.setCards(cards, cards.first().id, mode);
            view.selectAll();
            QCOMPARE(view.selection().size(), cards.size());
            QCOMPARE(view.selected(), cards.first().id);
            QVERIFY(!view.viewport()->grab().isNull());
        }
        PageCanvas pages(nullptr);
        pages.resize(360, 360);
        auto a = cards.first().cover;
        auto b = cards.last().cover;
        b.page = 2;
        pages.load(cards.first(), QList<Location>() << a << b);
        pages.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pages));
        pages.turn(1);
        QVERIFY(pages.position().contains("缺页"));
        pages.turn(1);
        QTRY_COMPARE(pages.viewport()->grab().toImage().pixelColor(150, 150), QColor(Qt::blue));
        pages.configure(1, true, 0, 1);
        pages.turn(-1);
        QVERIFY(pages.position().contains("p0") && pages.position().contains("p1"));
        QTRY_COMPARE(pages.viewport()->grab().toImage().pixelColor(270, 150), QColor(Qt::red));
        pages.configure(2, false, 1, 1);
        QVERIFY(pages.verticalScrollBar()->maximum() > 0);
    }

    void startup()
    {
        QApplication::setStyle("Fusion");
        QTemporaryDir dir;
        Settings settings(dir.filePath("config/settings.json"));
        QVERIFY(settings.load().isEmpty());
        Library library(settings.databasePath());
        MainWindow first(settings, library);
        first.show();
        QVERIFY(QTest::qWaitForWindowExposed(&first));
        first.resize(1140, 740);
        QVERIFY(!first.findChild<QLabel *>("empty")->pixmap().isNull());
        auto *panes = first.findChild<QSplitter *>();
        QCOMPARE(panes->count(), 3);
        QVERIFY(panes->widget(0)->isVisible() && panes->widget(2)->isVisible());

        QTimer::singleShot(0, &first, [&]()
        {
            auto *dialog = QApplication::activeModalWidget();
            dialog->findChild<Style::AccentButton *>("accent")->setColor(QColor("#8543df"));
            dialog->findChild<QCheckBox *>("animations")->click();
            dialog->findChild<QComboBox *>("theme")->setCurrentIndex(2);
            dialog->findChild<QComboBox *>("density")->setCurrentIndex(0);
            dialog->findChild<QComboBox *>("scale")->setCurrentText("110%");
            dialog->findChild<QPushButton *>("saveAppearance")->click();
        });
        first.findChild<QPushButton *>("settings")->click();
        auto *handle = panes->handle(1);
        const auto start = handle->rect().center();
        const auto end = start + QPoint(40, 0);
        QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(handle, end);
        QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, end);
        const int width = panes->sizes()[0];
        QVERIFY(width > 208);
        first.findChild<QPushButton *>("toggleDetails")->click();
        first.resize(510, 540);
        QVERIFY(panes->widget(0)->isHidden());
        first.resize(1140, 740);
        QVERIFY(panes->widget(0)->isVisible());
        first.close();

        QVERIFY(settings.load().isEmpty());
        QCOMPARE(settings.appearance().theme, "dark");
        QCOMPARE(settings.appearance().accent, "#8543df");
        QVERIFY(!settings.appearance().animations);
        QCOMPARE(settings.appearance().scale, 110);
        QCOMPARE(settings.appearance().density, "compact");
        MainWindow second(settings, library);
        second.show();
        QVERIFY(QTest::qWaitForWindowExposed(&second));
        panes = second.findChild<QSplitter *>();
        QCOMPARE(panes->sizes()[0], width);
        QVERIFY(panes->widget(2)->isHidden());
        const auto accent = qApp->palette().highlight().color();
        QTimer::singleShot(0, &second, []()
        {
            auto *dialog = QApplication::activeModalWidget();
            dialog->findChild<QPushButton *>("resetAppearance")->click();
            QTest::keyClick(dialog, Qt::Key_Escape);
        });
        second.findChild<QPushButton *>("settings")->click();
        QCOMPARE(qApp->palette().highlight().color(), accent);
        second.resize(1140, 740);
        second.findChild<QPushButton *>("toggleDetails")->click();
        QVERIFY(panes->widget(2)->isVisible());
    }

    void removeHighDpiScreen()
    {
        // Qt 离屏插件的动态屏幕配置仅限此测试进程。
        auto *iface = QGuiApplication::platformNativeInterface();
        using Configure = void (*)(const QJsonObject &, QPlatformNativeInterface *);
        auto configure = reinterpret_cast<Configure>(iface->nativeResourceForIntegration("setConfiguration"));
        QVERIFY(configure);
        const auto primary = R"({"name":"","width":1440,"height":900})";
        const auto extra = R"({"name":"Extra","x":1440,"width":1920,"height":1080,"logicalDpi":144})";
        const auto screens = [&](const QByteArray &list)
        {
            configure(QJsonDocument::fromJson("{\"screens\":[" + list + "]}").object(), iface);
        };
        screens(QByteArray(primary) + "," + extra);
        QTRY_COMPARE(QGuiApplication::screens().size(), 2);
        QTemporaryDir dir;
        Settings settings(dir.filePath("settings.json"));
        QVERIFY(settings.load().isEmpty());
        Library library(settings.databasePath());
        MainWindow window(settings, library);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.move(1500, 40);
        QTRY_COMPARE(window.devicePixelRatioF(), 1.5);
        QTRY_VERIFY(window.screen()->availableGeometry().contains(window.frameGeometry()));
        screens(primary);
        QTRY_COMPARE(window.devicePixelRatioF(), 1.0);
        const auto area = QGuiApplication::primaryScreen()->availableGeometry();
        QTRY_VERIFY(area.contains(window.windowHandle()->frameGeometry()));
        QTRY_VERIFY(area.contains(window.frameGeometry()));
        auto *button = window.findChild<QPushButton *>("settings");
        QVERIFY(button->isVisible() && button->isEnabled());
        QVERIFY(area.contains(button->mapToGlobal(button->rect().center())));
    }
};

QTEST_MAIN(DesktopTest)
#include "desktop_test.moc"
