#include "CompareView.h"
#include "image/Tile.h"

#include <QMouseEvent>
#include <QPainter>
#include <QtConcurrentRun>

namespace
{
QImage region(const Location &file, const QRectF &area)
{
    const auto full = file.size;
    const auto size = QSize(qMax(1, qRound(area.width() * full.width())), qMax(1, qRound(area.height() * full.height())));
    const auto start = QPoint(qBound(0, qRound(area.x() * full.width()), full.width() - size.width()),
        qBound(0, qRound(area.y() * full.height()), full.height() - size.height()));
    auto output = size;
    if (qMax(output.width(), output.height()) > 1600)
    {
        output = size.scaled(1600, 1600, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    }
    const auto tile = decodeTile(file, QRect(start, size), output);
    if (tile.isNull())
    {
        return QImage();
    }
    QImage result(output, QImage::Format_RGB32);
    result.fill(Qt::white);
    QPainter painter(&result);
    painter.drawImage(0, 0, tile);
    return result;
}

QRect fitted(const QImage &image, const QRect &bounds)
{
    QRect rect(QPoint(), image.size().scaled(bounds.size(), Qt::KeepAspectRatio));
    rect.moveCenter(bounds.center());
    return rect;
}
}

CompareView::CompareView()
{
    setObjectName("comparison");
    setMinimumSize(300, 180);
    setCursor(Qt::OpenHandCursor);
    connect(&watcher_, &QFutureWatcherBase::finished, this, [this]()
    {
        loading_ = false;
        if (pending_)
        {
            load();
            return;
        }
        const auto images = watcher_.result();
        left_ = images.first;
        right_ = images.second;
        update();
        emit ready(!left_.isNull() && !right_.isNull());
    });
}

void CompareView::showPair(const Location &left, const Location &right)
{
    a_ = left;
    b_ = right;
    left_ = right_ = QImage();
    zoomBy(0);
    update();
}

void CompareView::setMode(int mode)
{
    mode_ = mode;
    update();
}

void CompareView::zoomBy(double factor)
{
    zoom_ = qBound(1.0, zoom_ * factor, 32.0);
    emit zoomChanged(qRound(100 * zoom_));
    request();
}

void CompareView::request()
{
    const auto half = 0.5 / zoom_;
    center_.setX(qBound(half, center_.x(), 1 - half));
    center_.setY(qBound(half, center_.y(), 1 - half));
    emit ready(false);
    if (loading_)
    {
        pending_ = true;
    }
    else
    {
        load();
    }
}

void CompareView::load()
{
    pending_ = false;
    if (!a_.id || !b_.id)
    {
        return;
    }
    loading_ = true;
    // 用同一相对区域读取两张原图。拖动只保留最后一个请求，避免积压解码。
    const QSizeF size(1 / zoom_, 1 / zoom_);
    const QRectF area(center_ - QPointF(size.width() / 2, size.height() / 2), size);
    watcher_.setFuture(QtConcurrent::run([a = a_, b = b_, area]()
    {
        return qMakePair(region(a, area), region(b, area));
    }));
}

void CompareView::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), QColor("#19202d"));
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    if (left_.isNull() || right_.isNull())
    {
        painter.setPen(Qt::white);
        painter.drawText(rect(), Qt::AlignCenter, loading_ ? "正在读取原图…" :
            a_.id ? "文件已变化或无法解码，请重新扫描" : "暂无可对比的图片");
        return;
    }
    if (mode_ == 0)
    {
        const auto width = this->width() / 2;
        painter.drawImage(fitted(left_, QRect(0, 0, width - 2, height())), left_);
        painter.drawImage(fitted(right_, QRect(width + 2, 0, width - 2, height())), right_);
        return;
    }
    const auto target = fitted(left_, rect());
    painter.drawImage(target, left_);
    if (mode_ == 1)
    {
        painter.setOpacity(0.5);
    }
    else
    {
        painter.setCompositionMode(QPainter::CompositionMode_Difference);
    }
    painter.drawImage(target, right_);
}

void CompareView::wheelEvent(QWheelEvent *event)
{
    zoomBy(event->angleDelta().y() > 0 ? 1.25 : 0.8);
    event->accept();
}

void CompareView::mousePressEvent(QMouseEvent *event)
{
    start_ = event->position();
}

void CompareView::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & Qt::LeftButton) || zoom_ <= 1 || left_.isNull())
    {
        return;
    }
    const auto move = event->position() - start_;
    start_ = event->position();
    const auto area = fitted(left_, QRect(0, 0, mode_ ? width() : width() / 2, height()));
    center_ -= QPointF(move.x() / qMax(1, area.width()), move.y() / qMax(1, area.height())) / zoom_;
    request();
}
