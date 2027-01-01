#pragma once

#include "core/Settings.h"

#include <QMainWindow>

class QPushButton;
class QSplitter;
class QStackedWidget;
class QLabel;
class GalleryView;
class ArchiveDialog;
class Inspector;
class Library;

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
    QWidget *makeFooter();
    void refreshGallery(qint64 select = 0);
    void openSettings();
    void openReader(bool preview);
    void command(const QString &action);
    void applyAppearance(const Appearance &value);
    void arrange();
    void fitToScreen();
    QJsonObject layoutState() const;

    Settings &settings_;
    QJsonObject reading_;
    QJsonObject bindings_;
    Library &library_;
    ArchiveDialog *archive_;
    GalleryView *gallery_;
    Inspector *inspector_;
    QStackedWidget *stack_;
    QLabel *title_;
    QLabel *count_;
    QLabel *stats_;
    QLabel *progress_;
    bool pendingOnly_ = false;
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
};
