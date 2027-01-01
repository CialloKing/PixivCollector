#pragma once

#include "core/Settings.h"
#include "library/Search.h"

#include <QMainWindow>

class QPushButton;
class QSplitter;
class QStackedWidget;
class QLabel;
class GalleryView;
class ArchiveDialog;
class AccountDialog;
class Inspector;
class QLineEdit;
class QMenu;
class QSystemTrayIcon;
class QHBoxLayout;
class QComboBox;
namespace Style
{
class Segments;
}

class MainWindow final : public QMainWindow
{
public:
    MainWindow(Settings &settings, Library &library);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    QWidget *makeHeader();
    QWidget *makeCanvas();
    QWidget *makeBookmarkBar();
    QString bookmarkFilter();
    void manageBookmarks();
    QWidget *makeFooter();
    void refreshGallery(qint64 select = 0);
    void openSettings();
    void setupDownloads();
    void dashboard();
    void setupTray();
    bool hideToTray();
    void openReader(bool preview);
    void animations(bool open);
    void command(const QString &action);
    void chooseScope(const QString &scope, const QString &expression = QString());
    void buildTools(QHBoxLayout *row);
    QPushButton *makeOrganize();
    void organize(const QString &action);
    void review(const QString &action, const QList<Change> &plans);
    void editRules();
    void showCollections();
    void showTags();
    void showCopies(qint64 file = 0, qint64 work = 0, int page = -1);
    void browseCategory();
    void applyAppearance(const Appearance &value);
    void arrange();
    void fitToScreen();
    QJsonObject layoutState() const;

    Settings &settings_;
    QJsonObject reading_;
    QJsonObject bindings_;
    QList<Change> undo_;
    Library &library_;
    ArchiveDialog *archive_;
    AccountDialog *accounts_;
    GalleryView *gallery_;
    Inspector *inspector_;
    QStackedWidget *stack_;
    QLabel *title_;
    QLabel *count_;
    QLabel *stats_;
    QLabel *progress_;
    QLabel *hint_;
    QLineEdit *query_;
    QWidget *bookmarkBar_;
    QComboBox *bookmarkAccounts_;
    Style::Segments *bookmarkMode_;
    QPushButton *bookmarkManage_;
    QLabel *bookmarkNote_;
    QString bookmarkChoice_;
    QStringList bookmarkGroup_;
    GalleryIndex index_ = GalleryIndex(library_);
    QString scope_ = "all";
    int mode_ = 0;
    int order_ = 0;
    Appearance appearance_;
    QSplitter *panes_;
    QPushButton *leftToggle_;
    QPushButton *rightToggle_;
    QWidget *search_;
    QWidget *tools_;
    int leftWidth_ = 208;
    int rightWidth_ = 270;
    bool leftOpen_ = true;
    bool rightOpen_ = true;
    bool preferRight_ = false;
    QSystemTrayIcon *tray_ = nullptr;
    bool quitting_ = false;
    bool trayClose_ = true;
};
