#include "MainWindow.h"
#include "Runtime.h"
#include "library/Library.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>

int runDesktop(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("PixivCollector");
    QApplication::setApplicationVersion(APP_VERSION);
    QApplication::setStyle("Fusion");

    QString root = QApplication::applicationDirPath();
    Settings settings(QDir(root).filePath("config/settings.json"));
    for (;;)
    {
        auto error = settings.load();
        const bool configured = error.isEmpty();
        if (error.isEmpty())
        {
            try
            {
                // 目录设置在重启后统一生效，避免图库和正在运行的缓存实例指向不同目录。
                const Settings session = settings;
                Library library(session.databasePath(), &session, Library::Backup::Background);
                MainWindow window(settings, library);
                window.show();
                return app.exec();
            }
            catch (const std::exception &e)
            {
                error = QString::fromUtf8(e.what()) + "\n" + QDir::toNativeSeparators(settings.databasePath());
            }
        }
        QMessageBox message(QMessageBox::Warning, "无法打开配置或图库",
            error + "\n请检查便携目录。\n" + QDir::toNativeSeparators(root));
        auto *choose = message.addButton("选择其他根目录", QMessageBox::AcceptRole);
        auto *other = configured ? message.addButton("打开其他图库", QMessageBox::ActionRole) : nullptr;
        message.addButton("退出", QMessageBox::RejectRole);
        message.exec();
        if (other && message.clickedButton() == other)
        {
            const auto file = QFileDialog::getSaveFileName(nullptr, "打开其他图库或新建空库以恢复备份",
                "recovery.db", "图库 (*.db)", nullptr, QFileDialog::DontConfirmOverwrite);
            if (!file.isEmpty())
            {
                QJsonObject config, values;
                values.insert("database", file);
                config.insert("library", values);
                const auto issue = settings.configure(config);
                if (!issue.isEmpty())
                {
                    QMessageBox::warning(nullptr, "无法切换图库", issue);
                }
            }
            continue;
        }
        if (message.clickedButton() != choose)
        {
            return 2;
        }
        root = QFileDialog::getExistingDirectory(nullptr, "选择便携根目录", root);
        if (root.isEmpty())
        {
            return 2;
        }
        settings = Settings(QDir(root).filePath("config/settings.json"));
    }
}
