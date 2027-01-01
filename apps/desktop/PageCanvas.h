#pragma once

#include "library/Library.h"
#include <QAbstractScrollArea>
#include <QCache>
#include <QImage>
#include <QSet>

class PageCanvas final : public QAbstractScrollArea
{
    Q_OBJECT

public:
    explicit PageCanvas(QWidget *parent);
    void load(const Card &work, const QList<Location> &files);
    void turn(int delta);
    void configure(int mode, bool rtl, int fit, double custom);
    const Location &current() const;
    QString position() const;
    double scale() const;

signals:
    void changed();
    void zoomed();

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;

private:
    struct Page
    {
        Location file;
        QString label;
        QRect rect;
    };

    void layoutPages();
    void draw(QPainter &painter, const Page &page, const QRect &area);
    void request(const Location &file, const QString &key, QRect region, QSize output);

    QList<Page> pages_;
    int active_ = 0;
    int mode_ = 0;
    bool rtl_ = false;
    int fit_ = 0;
    double custom_ = 1;
    double zoom_ = 1;
    QPoint drag_;
    QCache<QString, QImage> tiles_;
    QSet<QString> pending_;
};
