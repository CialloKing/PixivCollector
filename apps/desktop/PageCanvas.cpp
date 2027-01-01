#include "PageCanvas.h"
#include "image/Tile.h"

#include <QFutureWatcher>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QtConcurrentRun>

PageCanvas::PageCanvas(QWidget *parent) : QAbstractScrollArea(parent), tiles_(96 * 1024 * 1024)
{
    setObjectName("pages");
    setFrameStyle(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int y)
    {
        if (mode_ == 2 && !pages_.isEmpty())
        {
            int index = 0;
            while (index + 1 < pages_.size() && pages_[index + 1].rect.top() <= y + viewport()->height() / 3)
            {
                ++index;
            }
            if (index != active_)
            {
                active_ = index;
                emit changed();
            }
        }
    });
}

void PageCanvas::load(const Card &work, const QList<Location> &files)
{
    pages_.clear();
    active_ = 0;
    QMap<int, Location> numbered;
    for (const auto &file : files)
    {
        if (file.page >= 0 && (!numbered.contains(file.page) || numbered.value(file.page).status != "ok"))
        {
            numbered[file.page] = file;
        }
    }
    const auto append = [this](const Location &file, const QString &label)
    {
        Page page;
        page.file = file;
        page.label = label;
        pages_.append(page);
    };
    // 异常的大页号也只生成一个区间占位，不按不可信的页数分配内存。
    const auto gap = [&](qint64 first, qint64 end)
    {
        if (end - first > 256)
        {
            append(Location(), QString("p%1～p%2 缺页").arg(first).arg(end - 1));
            return;
        }
        for (auto n = first; n < end; ++n)
        {
            append(Location(), QString("p%1 缺页").arg(n));
        }
    };
    qint64 next = 0;
    for (auto it = numbered.cbegin(); it != numbered.cend(); ++it)
    {
        gap(next, it.key());
        append(it.value(), QString("p%1").arg(it.key()));
        next = qint64(it.key()) + 1;
    }
    gap(next, work.total());
    for (const auto &file : files)
    {
        if (file.page < 0)
        {
            append(file, "页号未知");
        }
    }
    if (pages_.isEmpty())
    {
        append(Location(), "无文件");
    }
    for (int i = 0; i < pages_.size(); ++i)
    {
        if (pages_[i].file.id == work.cover.id)
        {
            active_ = i;
            break;
        }
    }
    layoutPages();
}

void PageCanvas::configure(int mode, bool rtl, int fit, double custom)
{
    mode_ = mode;
    rtl_ = rtl;
    fit_ = fit;
    custom_ = qBound(0.001, custom, 32.0);
    layoutPages();
}

const Location &PageCanvas::current() const
{
    return pages_[active_].file;
}

QString PageCanvas::position() const
{
    QString label = pages_[active_].label;
    if (mode_ == 1 && active_ + 1 < pages_.size())
    {
        label += "  /  " + pages_[active_ + 1].label;
    }
    return label + QString("    ·    %1%").arg(qRound(zoom_ * devicePixelRatioF() * 100));
}

double PageCanvas::scale() const
{
    return zoom_;
}

void PageCanvas::turn(int delta)
{
    const int target = active_ + (mode_ == 1 ? 2 : 1) * delta;
    if (target < pages_.size() && (target >= 0 || active_ > 0))
    {
        active_ = qMax(0, target);
        layoutPages();
    }
}

void PageCanvas::layoutPages()
{
    if (pages_.isEmpty())
    {
        return;
    }
    const int first = mode_ == 2 ? 0 : active_;
    const int last = mode_ == 2 ? int(pages_.size()) : qMin(int(pages_.size()), active_ + (mode_ == 1 ? 2 : 1));
    const auto dimensions = [](const Page &page)
    {
        return page.file.size.isEmpty() ? QSize(640, 800) : page.file.size;
    };
    double width = 0;
    double height = 0;
    for (int i = first; i < last; ++i)
    {
        const auto size = dimensions(pages_[i]);
        width = mode_ == 1 ? width + size.width() : qMax(width, double(size.width()));
        height = mode_ == 2 ? height + size.height() : qMax(height, double(size.height()));
    }
    const int gap = last > first + 1 ? 8 : 0;
    const double fitWidth = qMax(1, viewport()->width() - 16 - (mode_ == 1 ? gap : 0)) / width;
    const double fitHeight = qMax(1, viewport()->height() - 16) / double(dimensions(pages_[active_]).height());
    zoom_ = fit_ == 0 ? qMin(fitWidth, mode_ == 2 ? fitHeight : qMax(1, viewport()->height() - 16) / height)
        : fit_ == 1 ? fitWidth : fit_ == 2 ? 1.0 / devicePixelRatioF() : custom_;
    zoom_ = qMin(zoom_, 1.0e9 / qMax(width, height));
    const int actualWidth = qRound(width * zoom_) + (mode_ == 1 ? gap : 0);
    const int actualHeight = qRound(height * zoom_) + (mode_ == 2 ? gap * (last - first - 1) : 0);
    const int left = qMax(8, (viewport()->width() - actualWidth) / 2);
    const int top = qMax(8, (viewport()->height() - actualHeight) / 2);
    double offset = 0;
    for (int i = first; i < last; ++i)
    {
        auto &page = pages_[i];
        const auto size = dimensions(page);
        const int w = qMax(1, qRound(size.width() * zoom_));
        const int h = qMax(1, qRound(size.height() * zoom_));
        int x = left + (actualWidth - w) / 2;
        int y = top + (actualHeight - h) / 2;
        if (mode_ == 2)
        {
            y = top + qRound(offset);
            offset += size.height() * zoom_ + gap;
        }
        if (mode_ == 1)
        {
            x = left + (rtl_ ? actualWidth - w - qRound(offset) : qRound(offset));
            offset += size.width() * zoom_ + gap;
        }
        page.rect = QRect(x, y, w, h);
    }
    auto *x = horizontalScrollBar();
    auto *y = verticalScrollBar();
    const QSignalBlocker block(y);
    x->setPageStep(viewport()->width());
    y->setPageStep(viewport()->height());
    x->setRange(0, qMax(0, actualWidth + 16 - viewport()->width()));
    y->setRange(0, qMax(0, actualHeight + 16 - viewport()->height()));
    x->setValue(rtl_ ? x->maximum() : 0);
    y->setValue(mode_ == 2 ? pages_[active_].rect.top() - 8 : 0);
    viewport()->update();
    emit changed();
}

void PageCanvas::request(const Location &file, const QString &key, QRect region, QSize output)
{
    if (pending_.size() >= 4 || pending_.contains(key))
    {
        return;
    }
    pending_.insert(key);
    auto *job = new QFutureWatcher<QImage>(this);
    connect(job, &QFutureWatcher<QImage>::finished, this, [this, job, key]()
    {
        auto image = job->result();
        job->deleteLater();
        pending_.remove(key);
        // 后台结果只写到对应内容、区域和缩放的键，不能直接画到已翻页的视口。
        tiles_.insert(key, new QImage(image), qMax<qsizetype>(1024, image.sizeInBytes()));
        viewport()->update();
    });
    job->setFuture(QtConcurrent::run(decodeTile, file, region, output));
}

void PageCanvas::draw(QPainter &painter, const Page &page, const QRect &area)
{
    const auto &file = page.file;
    const auto visible = page.rect.intersected(area);
    if (visible.isEmpty())
    {
        return;
    }
    if (!file.id || file.status != "ok")
    {
        painter.fillRect(visible, QColor("#343842"));
        QString label = page.label;
        if (file.id)
        {
            label += file.status == "offline" ? " · 目录离线" : " · 文件缺失或未核实";
        }
        painter.drawText(visible, Qt::AlignCenter, label);
        return;
    }
    const double dpr = devicePixelRatioF();
    const int edge = qMax(64, int(768 / dpr));
    const auto part = visible.translated(-page.rect.topLeft());
    for (int y = part.top() / edge * edge; y <= part.bottom(); y += edge)
    {
        for (int x = part.left() / edge * edge; x <= part.right(); x += edge)
        {
            const int right = qMin(x + edge, page.rect.width());
            const int bottom = qMin(y + edge, page.rect.height());
            const QRect target(page.rect.x() + x, page.rect.y() + y, right - x, bottom - y);
            const double sx = double(file.size.width()) / page.rect.width();
            const double sy = double(file.size.height()) / page.rect.height();
            const int x0 = qRound(x * sx);
            const int y0 = qRound(y * sy);
            const QRect region(x0, y0, qRound(right * sx) - x0, qRound(bottom * sy) - y0);
            const auto output = target.size() * dpr;
            const auto key = file.hash + QString("/%1/%2/%3/%4/%5/%6")
                .arg(x0).arg(y0).arg(region.width()).arg(region.height()).arg(output.width()).arg(output.height());
            const auto *tile = tiles_.object(key);
            if (!tile)
            {
                request(file, key, region, output);
                painter.fillRect(target, QColor("#26292f"));
            }
            else if (tile->isNull())
            {
                painter.drawText(target.intersected(visible), Qt::AlignCenter, "此区域不可用");
            }
            else
            {
                painter.drawImage(target, *tile);
            }
        }
    }
}

void PageCanvas::paintEvent(QPaintEvent *)
{
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), QColor("#17181c"));
    painter.setPen(Qt::white);
    const auto origin = QPoint(horizontalScrollBar()->value(), verticalScrollBar()->value());
    painter.translate(-origin);
    const QRect area(origin, viewport()->size());
    if (mode_ == 2)
    {
        for (const auto &page : std::as_const(pages_))
        {
            if (page.rect.top() > area.bottom())
            {
                break;
            }
            draw(painter, page, area);
        }
    }
    else if (!pages_.isEmpty())
    {
        draw(painter, pages_[active_], area);
        if (mode_ == 1 && active_ + 1 < pages_.size())
        {
            draw(painter, pages_[active_ + 1], area);
        }
    }
}

void PageCanvas::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    layoutPages();
}

void PageCanvas::wheelEvent(QWheelEvent *event)
{
    if (mode_ == 2 && !(event->modifiers() & Qt::ControlModifier))
    {
        QAbstractScrollArea::wheelEvent(event);
        return;
    }
    const auto point = event->position().toPoint();
    auto *x = horizontalScrollBar();
    auto *y = verticalScrollBar();
    const QPoint origin(x->value(), y->value());
    int index = active_;
    if (mode_ == 2 || mode_ == 1)
    {
        for (int i = mode_ == 2 ? 0 : active_; i < pages_.size() && (mode_ == 2 || i <= active_ + 1); ++i)
        {
            if (pages_[i].rect.contains(point + origin))
            {
                index = i;
                break;
            }
        }
    }
    const auto anchor = QPointF(point + origin - pages_[index].rect.topLeft()) / zoom_;
    configure(mode_, rtl_, 3, zoom_ * (event->angleDelta().y() > 0 ? 1.2 : 1 / 1.2));
    const auto position = pages_[index].rect.topLeft() + (anchor * zoom_).toPoint() - point;
    x->setValue(position.x());
    y->setValue(position.y());
    emit zoomed();
    event->accept();
}

void PageCanvas::mousePressEvent(QMouseEvent *event)
{
    drag_ = event->pos();
    viewport()->setCursor(Qt::ClosedHandCursor);
}

void PageCanvas::mouseMoveEvent(QMouseEvent *event)
{
    if (event->buttons() & Qt::LeftButton)
    {
        const auto delta = drag_ - event->pos();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() + delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() + delta.y());
        drag_ = event->pos();
    }
}

void PageCanvas::mouseReleaseEvent(QMouseEvent *)
{
    viewport()->unsetCursor();
}
