#include "MainWindow.h"
#include "GalleryView.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QLineEdit>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QUuid>
#include "library/Content.h"
#include <QTest>
#include <QTextStream>
#include <qt_windows.h>
#include <psapi.h>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    if (app.arguments().size() < 2)
    {
        return 2;
    }
    const auto arguments = app.arguments();
    Settings settings(arguments.at(1));
    if (!settings.load().isEmpty() || !QFileInfo::exists(settings.databasePath()))
    {
        return 2;
    }
    QTextStream out(stdout);
    out.setEncoding(QStringConverter::Utf8);
    QElapsedTimer timer;
    timer.start();
    Library library(settings.databasePath(), &settings, Library::Backup::Background);
    MainWindow window(settings, library);
    window.show();
    app.processEvents();
    auto *view = window.findChild<GalleryView *>();
    auto *input = window.findChild<QLineEdit *>("search");
    const auto report = [&](const QString &label)
    {
        const auto elapsed = timer.nsecsElapsed();
        PROCESS_MEMORY_COUNTERS memory;
        GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
        out << label << ',' << elapsed / 1e6 << ',' << view->cards().size() << ','
            << (view->cards().isEmpty() ? 0 : view->cards().first().id) << ','
            << memory.WorkingSetSize << ',' << memory.PeakWorkingSetSize;
        if (arguments.contains("--writes"))
        {
            // 在计时结束后核对整个结果集的顺序，不能只比较件数和首件。
            QCryptographicHash digest(QCryptographicHash::Sha256);
            for (const auto &card : view->cards())
            {
                digest.addData(QByteArray::number(card.id) + '\n');
            }
            out << ',' << digest.result().toHex();
        }
        out << Qt::endl;
    };
    QTest::keyClick(view, Qt::Key_Right);
    report("window");
    if (!view->selected())
    {
        return 1;
    }
    const auto queries = QStringList() << "pid:100090000" << "pid:999999999" << "artist:画師987"
        << "tag:猫" << "空" << "夜空" << "tag:猫 pages:>=5 夜空" << "100090000" << "";
    for (const auto &text : queries)
    {
        input->setText(text);
        timer.restart();
        input->returnPressed();
        app.processEvents();
        report(text.isEmpty() ? "all" : text);
    }
    if (arguments.contains("--writes"))
    {
        // 模拟主窗口保存设置和后台传输清理断点，两次提交都不改变可见作品。
        const auto key = QUuid::createUuid().toString();
        Database worker(settings.databasePath());
        Query(library.database(), "INSERT INTO download_setting VALUES(?,'probe')", key).next();
        const auto labels = QStringList() << "local" << "worker";
        for (const auto &label : labels)
        {
            if (label == "worker")
            {
                Query(worker, "DELETE FROM download_setting WHERE key=?", key).next();
            }
            timer.restart();
            input->returnPressed();
            app.processEvents();
            report(label);
        }
    }
    if (arguments.contains("--thumb"))
    {
        QTemporaryDir dir(QFileInfo(settings.databasePath()).absolutePath() + "/probe-XXXXXX");
        QImage image(1600, 1200, QImage::Format_RGB32);
        image.fill(Qt::green);
        Card card;
        card.id = card.files = 1;
        auto &file = card.cover;
        file.root = dir.path();
        file.identity = directoryIdentity(file.root);
        file.relative = "green.png";
        file.size = image.size();
        file.status = "ok";
        if (!dir.isValid() || !image.save(file.path()))
        {
            return 3;
        }
        file.stamp = fileStamp(file.path());
        file.hash = fileDigest(file.path());
        for (int i = 0; i < 2; ++i)
        {
            GalleryView sample(dir.filePath("cache"));
            sample.resize(300, 270);
            sample.setCards(QList<Card>() << card, 0);
            timer.restart();
            sample.show();
            // 必须观察到原图颜色。第二次重新创建视图，排除进程内缓存。
            while (sample.viewport()->grab().toImage().pixelColor(100, 100) != QColor(Qt::green))
            {
                if (timer.elapsed() > 3000)
                {
                    return 4;
                }
                QTest::qWait(1);
            }
            report(i ? "disk" : "decode");
            if (!QFileInfo::exists(dir.filePath("cache/v1/" + file.hash.left(2) + "/" + file.hash + ".png")))
            {
                return 5;
            }
        }
    }
    if (arguments.contains("--scroll"))
    {
        auto *bar = view->verticalScrollBar();
        QElapsedTimer run;
        run.start();
        qint64 previous = 0;
        for (int i = 1; i <= 3600; ++i)
        {
            const auto remaining = i * 1000000000LL / 60 - run.nsecsElapsed();
            if (remaining > 0)
            {
                QTest::qWait(int(remaining / 1000000));
            }
            timer.restart();
            bar->setValue(i * 24);
            app.processEvents();
            const auto now = run.nsecsElapsed();
            out << (now - previous) / 1e6 << ',';
            previous = now;
            report("frame");
        }
        out << "scroll_ms," << run.elapsed() << ',' << bar->value() << ',' << view->viewport()->width()
            << ',' << view->viewport()->height() << Qt::endl;
        QTest::qWait(3000);
        const auto cpu = []()
        {
            FILETIME start, end, kernel, user;
            GetProcessTimes(GetCurrentProcess(), &start, &end, &kernel, &user);
            return (quint64(kernel.dwHighDateTime) + user.dwHighDateTime) * 4294967296ULL
                + kernel.dwLowDateTime + user.dwLowDateTime;
        };
        const auto start = cpu();
        timer.restart();
        QEventLoop idle;
        QTimer::singleShot(15000, &idle, &QEventLoop::quit);
        idle.exec();
        out << "idle_ms," << timer.elapsed() << ',' << (cpu() - start) / 1e4 << Qt::endl;
    }
}
