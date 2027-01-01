#pragma once

#include "library/Library.h"

#include <QAbstractScrollArea>
#include <QCache>
#include <QImage>
#include <QSet>

class GalleryView final : public QAbstractScrollArea
{
    Q_OBJECT

public:
    enum Layout
    {
        Waterfall, Rows, Squares, List, Timeline, Artist
    };
    explicit GalleryView(const QString &cache);
    void setCards(QList<Card> cards, qint64 selected, int mode = Waterfall);
    void selectAll();
    QList<Card> selection() const;
    void setScale(int percent);
    qint64 selected() const;
    int currentIndex() const;
    const QList<Card> &cards() const;

signals:
    void chosen(const Card &card);
    void activated();
    void selectionChanged(int count);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    void layoutCards();
    void select(int index, Qt::KeyboardModifiers modifiers = Qt::NoModifier);
    void request(const Location &file);
    int firstVisible() const;

    QString cache_;
    QList<Card> cards_;
    QList<QRect> rects_;
    QList<int> bottoms_;
    QMap<int, QString> headings_;
    QSet<qint64> selection_;
    int anchor_ = -1;
    int mode_ = Waterfall;
    QCache<QString, QImage> images_;
    QSet<QString> loading_;
    QSet<QString> unavailable_;
    int selected_ = -1;
    int scale_ = 100;
    int width_ = 208;
    int caption_ = 0;
};
