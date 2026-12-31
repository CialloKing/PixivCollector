#pragma once

#include "core/Settings.h"

#include <QMainWindow>

class QPushButton;
class QSplitter;

class MainWindow final : public QMainWindow
{
public:
    explicit MainWindow(Settings &settings);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    QWidget *makeHeader();
    QWidget *makeCanvas();
    void openSettings();
    void applyAppearance(const Appearance &value);
    void arrange();
    void fitToScreen();
    QJsonObject layoutState() const;

    Settings &settings_;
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
