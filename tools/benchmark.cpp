#include "MainWindow.h"
#include "GalleryView.h"

#include <QApplication>
#include <QLineEdit>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QScrollBar>
#include <QTest>
#include <QTextStream>
#include <qt_windows.h>
#include <psapi.h>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    if (argc < 2)
    {
        return 2;
    }
    Settings settings(app.arguments().at(1));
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
            << memory.WorkingSetSize << ',' << memory.PeakWorkingSetSize << Qt::endl;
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
    if (app.arguments().contains("--scroll"))
    {
        auto *bar = view->verticalScrollBar();
        QElapsedTimer run;
        run.start();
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
