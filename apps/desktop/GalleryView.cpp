#include "GalleryView.h"

#include <QDir>
#include <QDateTime>
#include <QFutureWatcher>
#include <QImageReader>
#include <QImageWriter>
#include <QReadWriteLock>
#include <QRegularExpression>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSaveFile>
#include <QScrollBar>
#include <QtConcurrentRun>

namespace
{
QReadWriteLock cacheLock;

bool cacheDirectory(const QString &cache, const QDir &dir)
{
    return !directoryIdentity(cache).isEmpty() && !directoryIdentity(cache + "/v1").isEmpty()
        && !directoryIdentity(dir.absolutePath()).isEmpty();
}

QImage thumbnail(const QString &cache, const Location &file)
{
    static const QRegularExpression digest("^[0-9a-f]{64}$");
    if (!digest.match(file.hash).hasMatch())
    {
        return QImage();
    }
    QReadLocker lock(&cacheLock);
    const auto dir = QDir(cache + "/v1/" + file.hash.left(2));
    const QString path = dir.filePath(file.hash + ".png");
    if (QFileInfo::exists(path) && cacheDirectory(cache, dir) && !fileStamp(path).isEmpty())
    {
        QImage cached(path);
        if (!cached.isNull())
        {
            QFile hit(path);
            if (cached.text("PixivCollector") == file.hash && hit.open(QIODevice::ReadWrite))
            {
                hit.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
            }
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
    if (!QFileInfo::exists(path) && dir.mkpath(".") && cacheDirectory(cache, dir))
    {
        QSaveFile output(path);
        QImageWriter writer(&output, "png");
        writer.setText("PixivCollector", file.hash);
        if (output.open(QIODevice::WriteOnly) && writer.write(image))
        {
            output.commit();
        }
    }
    return image;
}
}

qint64 GalleryView::trimCache(const QString &cache, qint64 limit)
{
    QList<QFileInfo> entries;
    qint64 bytes = 0;
    QDir base(cache + "/v1");
    const QRegularExpression pattern("^[0-9a-f]{64}\\.png$");
    for (const auto &name : base.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks))
    {
        const QDir dir(base.filePath(name));
        if (name.size() != 2 || !cacheDirectory(cache, dir))
        {
            continue;
        }
        for (const auto &file : dir.entryInfoList(QDir::Files | QDir::NoSymLinks))
        {
            if (file.fileName().startsWith(name) && pattern.match(file.fileName()).hasMatch())
            {
                entries.append(file);
                bytes += file.size();
            }
        }
    }
    if (bytes <= limit)
    {
        return bytes;
    }
    std::sort(entries.begin(), entries.end(), [](const QFileInfo &a, const QFileInfo &b)
    {
        return a.lastModified() < b.lastModified();
    });
    for (const auto &file : std::as_const(entries))
    {
        if (bytes <= limit)
        {
            break;
        }
        QWriteLocker guard(&cacheLock);
        const auto path = file.absoluteFilePath();
        // 自定义目录内可能有同名用户文件，只清理程序生成的缩略图。
        if (!cacheDirectory(cache, file.dir()) || fileStamp(path).isEmpty()
            || file.lastModified() != QFileInfo(path).lastModified())
        {
            continue;
        }
        const auto owner = QImageReader(path).text("PixivCollector");
        if (owner == file.baseName() && QFile::remove(path))
        {
            bytes -= file.size();
        }
    }
    return bytes;
}

void GalleryView::rebuildCache()
{
    if (rebuilding_)
    {
        return;
    }
    rebuilding_ = true;
    idle_.stop();
    trim_.stop();
    // 待正在解码的缩略图落盘后再清理，避免旧请求写回已清空的目录。
    trim_.start(0);
}

GalleryView::GalleryView(const QString &cache, int capacityMiB)
    : cache_(cache), images_(64 * 1024 * 1024)
{
    setObjectName("gallery");
    setAccessibleName("作品瀑布流");
    setFrameStyle(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    verticalScrollBar()->setSingleStep(64);
    idle_.setInterval(350);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this]()
    {
        warm_ = firstVisible();
        idle_.start();
    });
    connect(&idle_, &QTimer::timeout, this, [this]()
    {
        if (!loading_.isEmpty() || !isVisible())
        {
            return;
        }
        // 只预热邻近两屏。大图库从头遍历会长期占用磁盘，也会挤掉当前可见的图片。
        const auto offset = verticalScrollBar()->value();
        warm_ = qMax(warm_, firstVisible());
        while (warm_ < rects_.size() && rects_.at(warm_).top() < offset + viewport()->height() * 3)
        {
            const auto &file = cards_.at(warm_++).cover;
            if (file.status == "ok" && !images_.contains(file.hash) && !unavailable_.contains(file.hash))
            {
                request(file);
                return;
            }
        }
        idle_.stop();
    });
    trim_.setSingleShot(true);
    connect(&trim_, &QTimer::timeout, this, [this, capacityMiB]()
    {
        if (pruning_.isRunning() || (rebuilding_ && !loading_.isEmpty()))
        {
            trim_.start(200);
            return;
        }
        const auto limit = rebuilding_ ? 0 : qint64(qMax(1, capacityMiB)) * 1024 * 1024;
        pruning_.setFuture(QtConcurrent::run(trimCache, cache_, limit));
    });
    connect(&pruning_, &QFutureWatcher<qint64>::finished, this, [this]()
    {
        if (!rebuilding_ || trim_.isActive())
        {
            return;
        }
        rebuilding_ = false;
        images_.clear();
        unavailable_.clear();
        warm_ = 0;
        idle_.start();
        viewport()->update();
        emit cacheRebuilt(pruning_.result());
    });
    trim_.start(2000);
}

void GalleryView::setCards(QList<Card> cards, qint64 selected, int mode)
{
    mode_ = mode;
    selection_.clear();
    if (mode_ == Artist || mode_ == Timeline)
    {
        // 保持组内原始排序，组间只按画师或收录日期排列。
        std::stable_sort(cards.begin(), cards.end(), [mode](const Card &a, const Card &b)
        {
            if (mode == Artist)
            {
                return a.artist < b.artist;
            }
            return QDateTime::fromMSecsSinceEpoch(a.added).date() > QDateTime::fromMSecsSinceEpoch(b.added).date();
        });
    }
    cards_ = std::move(cards);
    warm_ = 0;
    idle_.start();
    for (const auto &hash : std::as_const(unavailable_))
    {
        images_.remove(hash);
    }
    unavailable_.clear();
    selected_ = -1;
    for (int i = 0; i < cards_.size(); ++i)
    {
        if (cards_.at(i).id == selected)
        {
            selected_ = i;
            selection_.insert(selected);
            break;
        }
    }
    anchor_ = selected_;
    emit selectionChanged(int(selection_.size()));
    layoutCards();
    if (selected_ < 0)
    {
        verticalScrollBar()->setValue(0);
    }
    else
    {
        emit chosen(cards_.at(selected_));
    }
}

qint64 GalleryView::selected() const
{
    return selected_ < 0 ? 0 : cards_.at(selected_).id;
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
    headings_.clear();
    int bottom = gap / 2;
    int x = gap / 2;
    int y = bottom;
    QString previous;
    const int rowHeight = width_ * scale_ / 125;
    for (const auto &card : std::as_const(cards_))
    {
        const auto size = card.cover.size;
        if (mode_ == Artist || mode_ == Timeline)
        {
            const auto group = mode_ == Artist ? (card.artist.isEmpty() ? QString("未知画师") : card.artist)
                : QDateTime::fromMSecsSinceEpoch(card.added).date().toString("yyyy-MM-dd");
            if (group != previous)
            {
                headings_.insert(bottom, group);
                bottom += fontMetrics().height() + gap;
                heights.fill(bottom);
                previous = group;
            }
        }
        if (mode_ == List)
        {
            const int h = caption_ + gap * 3;
            rects_.append(QRect(x, bottom, available - gap, h));
            bottom += h + gap;
        }
        else if (mode_ == Rows)
        {
            const int w = qBound(1, qRound(double(rowHeight) * size.width() / size.height()), qMax(1, available - gap));
            if (x + w > available)
            {
                x = gap / 2;
                y = bottom;
            }
            rects_.append(QRect(x, y, w, rowHeight + caption_));
            x += w + gap;
            bottom = y + rowHeight + caption_ + gap;
        }
        else
        {
            const int h = mode_ == Squares ? width : qMax(1, qRound(double(width) * size.height() / size.width()));
            const auto shortest = std::min_element(heights.begin(), heights.end());
            const int column = int(shortest - heights.begin());
            rects_.append(QRect(gap / 2 + column * (width + gap), *shortest, width, h + caption_));
            *shortest += rects_.last().height() + gap;
            bottom = qMax(bottom, *shortest);
        }
        // 前缀最大底边单调递增，超长图也不会在滚动时被错误跳过。
        bottoms_.append(bottom);
    }
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setRange(0, qMax(0, bottom - viewport()->height()));
    warm_ = firstVisible();
    idle_.start();
    if (selected_ >= 0)
    {
        const auto bounds = rects_.at(selected_);
        auto *bar = verticalScrollBar();
        if (bounds.bottom() < bar->value() || bounds.top() >= bar->value() + viewport()->height())
        {
            bar->setValue(bounds.top());
        }
    }
    viewport()->update();
}

int GalleryView::firstVisible() const
{
    const auto start = std::lower_bound(bottoms_.begin(), bottoms_.end(), verticalScrollBar()->value());
    return int(start - bottoms_.begin());
}

void GalleryView::request(const Location &file)
{
    if (rebuilding_ || loading_.size() >= 3 || loading_.contains(file.hash))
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
        if (!rebuilding_ && !trim_.isActive())
        {
            trim_.start(15000);
        }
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
    painter.setPen(palette().text().color());
    for (auto it = headings_.lowerBound(offset - metrics.height()); it != headings_.end()
        && it.key() < offset + viewport()->height(); ++it)
    {
        painter.drawText(8, it.key() - offset + metrics.ascent(), it.value());
    }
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
        const auto &card = cards_.at(i);
        const auto &file = card.cover;
        auto picture = bounds.adjusted(0, 0, 0, -caption_);
        if (mode_ == List)
        {
            picture = QRect(bounds.topLeft(), QSize(bounds.height(), bounds.height()));
        }
        QPainterPath clip;
        clip.addRoundedRect(bounds, 8, 8);
        painter.fillPath(clip, palette().base());
        painter.save();
        painter.setClipPath(clip);
        const auto *image = images_.object(file.hash);
        if (image && !image->isNull())
        {
            if (mode_ == Squares)
            {
                const int edge = qMin(image->width(), image->height());
                painter.drawImage(picture, *image, QRect((image->width() - edge) / 2, (image->height() - edge) / 2, edge, edge));
            }
            else
            {
                QRect scaled(QPoint(), image->size().scaled(picture.size(), Qt::KeepAspectRatio));
                scaled.moveCenter(picture.center());
                painter.drawImage(scaled, *image);
            }
        }
        else
        {
            if (!image && (card.files || file.id < 0))
            {
                request(file);
            }
            painter.fillRect(picture, palette().midlight());
            painter.setPen(palette().text().color());
            painter.drawText(picture, Qt::AlignCenter, !card.files ? "仅建档" : image ? "暂无预览" : "加载中…");
        }
        painter.restore();
        if (selection_.contains(card.id))
        {
            painter.setPen(QPen(palette().highlight(), 3));
            painter.drawPath(clip);
        }
        auto line = QRect(bounds.left() + 10, picture.bottom() + 5, bounds.width() - 20, metrics.height());
        if (mode_ == List)
        {
            line = QRect(picture.right() + 14, bounds.center().y() - metrics.height(),
                bounds.width() - picture.width() - 24, metrics.height());
        }
        const auto title = card.name();
        if (QColor::isValidColorName(card.marks.color))
        {
            painter.fillRect(bounds.right() - 14, bounds.top() + 7, 8, 16, QColor(card.marks.color));
        }
        painter.setPen(palette().text().color());
        painter.drawText(line, Qt::AlignVCenter, metrics.elidedText(title, Qt::ElideRight, line.width()));
        QStringList tags;
        if (card.bookmarked())
        {
            tags << "♥";
        }
        if (card.marks.favorite)
        {
            tags << "星标";
        }
        if (card.marks.rating)
        {
            tags << QString("★%1").arg(card.marks.rating);
        }
        if (card.incomplete())
        {
            tags << "缺页";
        }
        if (!card.files && card.versions.isEmpty())
        {
            tags << "仅建档";
        }
        else if (file.status != "ok")
        {
            tags << (file.status == "offline" ? "离线" : file.status == "missing" ? "缺失" : "未核实");
        }
        if (card.pending)
        {
            tags << "待识别";
        }
        if (file.id < 0)
        {
            tags << (card.animated ? "动图" : "第三方");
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
        if (mode_ == List && card.files)
        {
            tags << QString("%1 × %2").arg(file.size.width()).arg(file.size.height())
                 << QLocale().formattedDataSize(card.bytes) << card.tags.join("、");
        }
        painter.setPen(palette().placeholderText().color());
        painter.drawText(line.translated(0, metrics.height()), Qt::AlignVCenter,
            metrics.elidedText(tags.join(" · "), Qt::ElideRight, line.width()));
    }
}

QList<Card> GalleryView::selection() const
{
    QList<Card> result;
    for (const auto &card : cards_)
    {
        if (selection_.contains(card.id))
        {
            result << card;
        }
    }
    return result;
}

void GalleryView::selectAll()
{
    if (cards_.isEmpty())
    {
        return;
    }
    if (selected_ < 0)
    {
        select(0);
    }
    for (const auto &card : std::as_const(cards_))
    {
        selection_.insert(card.id);
    }
    emit selectionChanged(int(selection_.size()));
    viewport()->update();
}

void GalleryView::select(int index, Qt::KeyboardModifiers modifiers)
{
    if (index < 0 || index >= cards_.size())
    {
        return;
    }
    if (!(modifiers & Qt::ControlModifier))
    {
        selection_.clear();
    }
    if ((modifiers & Qt::ShiftModifier) && anchor_ >= 0)
    {
        for (int i = qMin(anchor_, index); i <= qMax(anchor_, index); ++i)
        {
            selection_.insert(cards_.at(i).id);
        }
    }
    else
    {
        anchor_ = index;
        if (!selection_.remove(cards_.at(index).id))
        {
            selection_.insert(cards_.at(index).id);
        }
    }
    selected_ = index;
    if (!selection_.contains(cards_.at(index).id))
    {
        selected_ = -1;
        for (int i = 0; i < cards_.size(); ++i)
        {
            if (selection_.contains(cards_.at(i).id))
            {
                selected_ = i;
                break;
            }
        }
    }
    viewport()->update();
    if (selected_ >= 0)
    {
        emit chosen(cards_.at(selected_));
    }
    emit selectionChanged(int(selection_.size()));
}

void GalleryView::mousePressEvent(QMouseEvent *event)
{
    const auto point = event->position().toPoint() + QPoint(0, verticalScrollBar()->value());
    for (int i = firstVisible(); i < rects_.size() && rects_[i].top() <= point.y(); ++i)
    {
        if (rects_[i].contains(point))
        {
            select(i, event->modifiers());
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
