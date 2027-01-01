#pragma once

#include "library/Library.h"

#include <QFutureWatcher>
#include <QWidget>

class CompareView final : public QWidget
{
    Q_OBJECT

public:
    CompareView();
    void showPair(const Location &left, const Location &right);
    void setMode(int mode);
    void zoomBy(double factor);

signals:
    void ready(bool success);
    void zoomChanged(int percent);

protected:
    void paintEvent(QPaintEvent *) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;

private:
    void request();
    void load();

    Location a_, b_;
    QImage left_, right_;
    QFutureWatcher<QPair<QImage, QImage>> watcher_;
    QPointF center_;
    QPointF start_;
    double zoom_ = 1;
    int mode_ = 0;
    bool loading_ = false;
    bool pending_ = false;
};
