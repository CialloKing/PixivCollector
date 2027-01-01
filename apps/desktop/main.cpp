#include "MainWindow.h"
#include "library/Library.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>

int main(int argc, char *argv[])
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
        if (error.isEmpty())
        {
            try
            {
                Library library(settings.databasePath(), &settings);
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
        message.addButton("退出", QMessageBox::RejectRole);
        message.exec();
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
