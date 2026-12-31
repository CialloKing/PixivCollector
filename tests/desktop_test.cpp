#include "MainWindow.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QSplitter>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QWindow>
#include <qpa/qplatformnativeinterface.h>

class DesktopTest : public QObject
{
    Q_OBJECT

private slots:
    void startup()
    {
        QApplication::setStyle("Fusion");
        QTemporaryDir dir;
        Settings settings(dir.filePath("config/settings.json"));
        QVERIFY(settings.load().isEmpty());
        MainWindow first(settings);
        first.show();
        QVERIFY(QTest::qWaitForWindowExposed(&first));
        first.resize(1140, 740);
        QVERIFY(!first.findChild<QLabel *>("empty")->pixmap().isNull());
        auto *panes = first.findChild<QSplitter *>();
        QCOMPARE(panes->count(), 3);
        QVERIFY(panes->widget(0)->isVisible() && panes->widget(2)->isVisible());

        QTimer::singleShot(0, &first, [&]()
        {
            auto *dialog = first.findChild<QDialog *>();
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
        QCOMPARE(settings.appearance().scale, 110);
        QCOMPARE(settings.appearance().density, "compact");
        MainWindow second(settings);
        second.show();
        QVERIFY(QTest::qWaitForWindowExposed(&second));
        panes = second.findChild<QSplitter *>();
        QCOMPARE(panes->sizes()[0], width);
        QVERIFY(panes->widget(2)->isHidden());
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
        MainWindow window(settings);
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
