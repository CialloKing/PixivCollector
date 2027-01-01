#include "GalleryView.h"

#include <QDir>
#include <QFutureWatcher>
#include <QImageReader>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSaveFile>
#include <QScrollBar>
#include <QtConcurrentRun>

namespace
{
QImage thumbnail(const QString &cache, const Location &file)
{
    const auto dir = QDir(cache + "/v1/" + file.hash.left(2));
    const QString path = dir.filePath(file.hash + ".png");
    if (QFileInfo::exists(path))
    {
        QImage cached(path);
        if (!cached.isNull())
        {
            return cached;
        }
    }
    if (!file.available())
    {
        return QImage();
    }
    QImageReader reader(file.path());
    reader.setAutoTransform(true);
    reader.setDecideFormatFromContent(true);
    const auto size = reader.size();
    if (size.width() > 720 || size.height() > 720)
    {
        reader.setScaledSize(size.scaled(720, 720, Qt::KeepAspectRatio));
    }
    auto image = reader.read();
    if (image.isNull() || !file.available())
    {
        return QImage();
    }
    if (dir.mkpath("."))
    {
        QSaveFile output(path);
        if (output.open(QIODevice::WriteOnly) && image.save(&output, "PNG"))
        {
            output.commit();
        }
    }
    return image;
}
}

GalleryView::GalleryView(const QString &cache)
    : cache_(cache), images_(64 * 1024 * 1024)
{
    setObjectName("gallery");
    setAccessibleName("作品瀑布流");
    setFrameStyle(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    verticalScrollBar()->setSingleStep(64);
}

void GalleryView::setCards(QList<Card> cards, qint64 selected)
{
    cards_ = std::move(cards);
    for (const auto &hash : std::as_const(unavailable_))
    {
        images_.remove(hash);
    }
    unavailable_.clear();
    selected_ = -1;
    for (int i = 0; i < cards_.size(); ++i)
    {
        if (cards_[i].id == selected)
        {
            selected_ = i;
            break;
        }
    }
    layoutCards();
    if (selected_ < 0)
    {
        verticalScrollBar()->setValue(0);
    }
    else
    {
        emit chosen(cards_[selected_]);
    }
}

qint64 GalleryView::selected() const
{
    return selected_ < 0 ? 0 : cards_[selected_].id;
}

void GalleryView::setScale(int percent)
{
    scale_ = percent;
    layoutCards();
}

int GalleryView::currentIndex() const
{
    return selected_;
}

const QList<Card> &GalleryView::cards() const
{
    return cards_;
}

void GalleryView::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    layoutCards();
}

void GalleryView::layoutCards()
{
    const int gap = scale_ * 12 / 100;
    const int available = qMax(1, viewport()->width() - gap);
    const int columns = qMax(1, available / (width_ * scale_ / 100 + gap));
    const int width = qMax(1, available / columns - gap);
    caption_ = fontMetrics().height() * 2 + gap;
    QList<int> heights(columns, gap / 2);
    rects_.clear();
    bottoms_.clear();
    int bottom = 0;
    for (const auto &card : cards_)
    {
        const auto size = card.cover.size;
        const int height = qMax(1, qRound(double(width) * size.height() / size.width()));
        const auto shortest = std::min_element(heights.begin(), heights.end());
        const int column = int(shortest - heights.begin());
        rects_.append(QRect(gap / 2 + column * (width + gap), *shortest, width, height + caption_));
        *shortest += rects_.last().height() + gap;
        bottom = qMax(bottom, *shortest);
        // 前缀最大底边单调递增，超长图也不会在滚动时被错误跳过。
        bottoms_.append(bottom);
    }
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setRange(0, qMax(0, bottom - viewport()->height()));
    viewport()->update();
}

int GalleryView::firstVisible() const
{
    const auto start = std::lower_bound(bottoms_.begin(), bottoms_.end(), verticalScrollBar()->value());
    return int(start - bottoms_.begin());
}

void GalleryView::request(const Location &file)
{
    if (loading_.size() >= 3 || loading_.contains(file.hash))
    {
        return;
    }
    loading_.insert(file.hash);
    auto *job = new QFutureWatcher<QImage>(this);
    connect(job, &QFutureWatcher<QImage>::finished, this, [this, job, hash = file.hash]()
    {
        const auto image = job->result();
        job->deleteLater();
        loading_.remove(hash);
        if (image.isNull())
        {
            unavailable_.insert(hash);
        }
        // 任务结束时列表可能已经切换，只按内容键缓存，下一帧再从可见卡片取图。
        images_.insert(hash, new QImage(image), qMax<qsizetype>(1024, image.sizeInBytes()));
        viewport()->update();
    });
    job->setFuture(QtConcurrent::run(thumbnail, cache_, file));
}

void GalleryView::paintEvent(QPaintEvent *)
{
    QPainter painter(viewport());
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    painter.fillRect(viewport()->rect(), palette().window());
    const int offset = verticalScrollBar()->value();
    const auto metrics = fontMetrics();
    for (int i = firstVisible(); i < rects_.size(); ++i)
    {
        const auto bounds = rects_[i].translated(0, -offset);
        if (bounds.top() >= viewport()->height())
        {
            break;
        }
        if (bounds.bottom() < 0)
        {
            continue;
        }
        const auto &card = cards_[i];
        const auto &file = card.cover;
        const auto picture = bounds.adjusted(0, 0, 0, -caption_);
        QPainterPath clip;
        clip.addRoundedRect(bounds, 8, 8);
        painter.fillPath(clip, palette().base());
        painter.save();
        painter.setClipPath(clip);
        const auto *image = images_.object(file.hash);
        if (image && !image->isNull())
        {
            painter.drawImage(picture, *image);
        }
        else
        {
            if (!image)
            {
                request(file);
            }
            painter.fillRect(picture, palette().midlight());
            painter.setPen(palette().text().color());
            painter.drawText(picture, Qt::AlignCenter, image ? "暂无预览" : "加载中…");
        }
        painter.restore();
        if (selected_ == i)
        {
            painter.setPen(QPen(palette().highlight(), 3));
            painter.drawPath(clip);
        }
        auto line = QRect(bounds.left() + 10, picture.bottom() + 5, bounds.width() - 20, metrics.height());
        QString title = card.title;
        if (title.isEmpty())
        {
            title = card.pid.isEmpty() ? file.relative.section('/', -1) : "PID " + card.pid;
        }
        painter.setPen(palette().text().color());
        painter.drawText(line, Qt::AlignVCenter, metrics.elidedText(title, Qt::ElideRight, line.width()));
        QStringList tags;
        if (file.status != "ok")
        {
            tags << (file.status == "offline" ? "离线" : file.status == "missing" ? "缺失" : "未核实");
        }
        if (card.pending)
        {
            tags << "待识别";
        }
        if (card.pages)
        {
            tags << QString("%1 页").arg(card.pages);
        }
        if (card.files != card.pages)
        {
            tags << QString("%1 个文件").arg(card.files);
        }
        if (!card.artist.isEmpty())
        {
            tags << card.artist;
        }
        painter.setPen(palette().placeholderText().color());
        painter.drawText(line.translated(0, metrics.height()), Qt::AlignVCenter,
            metrics.elidedText(tags.join(" · "), Qt::ElideRight, line.width()));
    }
}

void GalleryView::select(int index)
{
    if (index >= 0 && index < cards_.size())
    {
        selected_ = index;
        viewport()->update();
        emit chosen(cards_[index]);
    }
}

void GalleryView::mousePressEvent(QMouseEvent *event)
{
    const auto point = event->position().toPoint() + QPoint(0, verticalScrollBar()->value());
    for (int i = firstVisible(); i < rects_.size() && rects_[i].top() <= point.y(); ++i)
    {
        if (rects_[i].contains(point))
        {
            select(i);
            return;
        }
    }
}

void GalleryView::keyPressEvent(QKeyEvent *event)
{
    const auto key = event->key();
    if ((key == Qt::Key_Left || key == Qt::Key_Right) && !cards_.isEmpty())
    {
        select(qBound(0, selected_ + (key == Qt::Key_Left ? -1 : 1), int(cards_.size()) - 1));
        const auto rect = rects_[selected_];
        auto *bar = verticalScrollBar();
        if (rect.top() < bar->value() || rect.bottom() > bar->value() + viewport()->height())
        {
            bar->setValue(rect.top());
        }
        return;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void GalleryView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && selected_ >= 0
        && rects_[selected_].contains(event->pos() + QPoint(0, verticalScrollBar()->value())))
    {
        emit activated();
    }
}

void GalleryView::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers() & Qt::ControlModifier)
    {
        width_ = qBound(128, width_ + (event->angleDelta().y() > 0 ? 24 : -24), 420);
        layoutCards();
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}
