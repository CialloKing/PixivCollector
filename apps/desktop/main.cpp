#include <QApplication>
#include <QMainWindow>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("PixivCollector");
    QApplication::setApplicationVersion(APP_VERSION);

    QMainWindow window;
    window.setWindowTitle(QApplication::applicationName());
    window.resize(1200, 760);
    window.show();
    return app.exec();
}
