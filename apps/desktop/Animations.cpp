#include "MainWindow.h"
#include "GalleryView.h"
#include "Style.h"
#include "library/Statistics.h"
#include "image/Convert.h"

#include <QComboBox>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace
{
void background(QWidget *parent, const QString &title, const std::function<void(const std::atomic_bool &)> &work)
{
    QProgressDialog progress(title, "取消", 0, 0, parent);
    progress.setWindowTitle("Ugoira");
    progress.setMinimumDuration(0);
    std::atomic_bool stop = false;
    QFutureWatcher<QString> watcher;
    QObject::connect(&watcher, &QFutureWatcher<QString>::finished, &progress, &QDialog::accept);
    watcher.setFuture(QtConcurrent::run([&]()
    {
        try
        {
            work(stop);
            return QString();
        }
        catch (const std::exception &e)
        {
            return QString::fromUtf8(e.what());
        }
    }));
    progress.exec();
    stop = true;
    // 取消后等子进程和临时目录收尾，避免窗口释放仍在使用的数据。
    watcher.waitForFinished();
    if (!watcher.result().isEmpty())
    {
        throw std::runtime_error(watcher.result().toStdString());
    }
}

void play(QWidget *parent, const Media &asset)
{
    Ugoira::Animation clip;
    background(parent, "正在核实原帧与时间表…", [&](const std::atomic_bool &stop)
    {
        clip = Ugoira::load(asset, &stop);
    });
    QDialog player(parent);
    player.setObjectName("ugoiraPlayer");
    player.setWindowTitle("PID " + asset.pid + " · Ugoira");
    player.resize(920, 680);
    auto *column = new QVBoxLayout(&player);
    auto *view = new QLabel;
    view->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    view->setAlignment(Qt::AlignCenter);
    column->addWidget(view, 1);
    auto *row = new QHBoxLayout;
    column->addLayout(row);
    auto *toggle = new QPushButton("暂停");
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setRange(0, int(clip.frames.size() - 1));
    auto *note = Style::label("", Style::Text::Note);
    row->addWidget(toggle);
    row->addWidget(slider, 1);
    row->addWidget(note);
    QList<int> starts;
    int time = 0;
    for (const auto &frame : clip.frames)
    {
        starts.append(time);
        time += frame.delay;
    }
    QElapsedTimer clock;
    int position = 0;
    bool playing = true;
    QTimer timer;
    timer.setSingleShot(true);
    timer.setTimerType(Qt::PreciseTimer);
    const auto now = [&]()
    {
        return int((position + (playing ? clock.elapsed() : 0)) % clip.duration);
    };
    const auto draw = [&]()
    {
        // 根据绝对播放时间找帧，解码和绘制耗时不累加到下一轮。
        const auto elapsed = now();
        const auto index = int(std::upper_bound(starts.cbegin(), starts.cend(), elapsed) - starts.cbegin()) - 1;
        const auto &frame = clip.frames.at(index);
        const QSignalBlocker block(slider);
        slider->setValue(index);
        try
        {
            view->setPixmap(QPixmap::fromImage(clip.image(index)).scaled(view->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        }
        catch (const std::exception &e)
        {
            view->setText(QString::fromUtf8(e.what()));
            return;
        }
        note->setText(QString("第 %1 / %2 帧 · %3 ms · 共 %4 ms")
            .arg(index + 1).arg(starts.size()).arg(frame.delay).arg(clip.duration));
        if (playing)
        {
            const int spent = (now() - elapsed + clip.duration) % clip.duration;
            timer.start(qMax(1, starts.at(index) + frame.delay - elapsed - spent));
        }
    };
    QObject::connect(&timer, &QTimer::timeout, &player, draw);
    QObject::connect(slider, &QSlider::valueChanged, &player, [&](int index)
    {
        position = starts.at(index);
        clock.restart();
        draw();
    });
    QObject::connect(toggle, &QPushButton::clicked, &player, [&]()
    {
        position = now();
        clock.restart();
        playing = !playing;
        toggle->setText(playing ? "暂停" : "播放");
        timer.stop();
        draw();
    });
    clock.start();
    timer.start(0);
    player.exec();
}

void exportClips(QWidget *parent, Library &library, const QList<Media> &clips)
{
    if (clips.isEmpty())
    {
        throw std::invalid_argument("请先选中动图。");
    }
    QDialog dialog(parent);
    dialog.setWindowTitle("批量导出 Ugoira");
    dialog.resize(760, 430);
    auto *layout = new QVBoxLayout(&dialog);
    auto *top = new QHBoxLayout;
    layout->addLayout(top);
    auto *format = new QComboBox;
    format->addItems(QStringList() << "Animated WebP" << "GIF" << "APNG" << "WebM" << "MP4" << "原始 ZIP 与帧表");
    top->addWidget(format);
    auto *note = Style::label("选择目录预览目标。已有文件将跳过。", Style::Text::Note);
    layout->addWidget(note);
    auto *preview = new QPlainTextEdit;
    preview->setReadOnly(true);
    layout->addWidget(preview, 1);
    QString folder;
    QList<Media> ready;
    const auto extension = [&]()
    {
        return Ugoira::formats().at(format->currentIndex());
    };
    const auto update = [&]()
    {
        if (folder.isEmpty())
        {
            return;
        }
        ready.clear();
        QStringList lines;
        for (const auto &clip : clips)
        {
            const auto paths = Ugoira::targets(clip, folder, extension());
            bool conflict = false;
            for (const auto &path : paths)
            {
                conflict |= QFileInfo::exists(path);
            }
            if (!conflict)
            {
                ready << clip;
            }
            lines << (conflict ? "冲突 · 跳过  " : "待导出  ") + paths.join("\n             ");
        }
        note->setText(QString("可导出 %1 件 · 冲突 %2 件").arg(ready.size()).arg(clips.size() - ready.size()));
        preview->setPlainText(lines.join('\n'));
    };
    QObject::connect(format, &QComboBox::currentIndexChanged, &dialog, update);
    Style::action(top, "选择目标目录", [&]()
    {
        const auto path = QFileDialog::getExistingDirectory(&dialog, "选择导出目录", folder);
        if (!path.isEmpty())
        {
            folder = path;
            update();
        }
    });
    top->addStretch();
    Style::action(top, "开始导出", [&]()
    {
        if (ready.isEmpty())
        {
            throw std::invalid_argument("请先选择没有冲突的输出位置。");
        }
        const auto database = library.databasePath();
        const auto type = extension();
        const auto scratch = library.settings() ? library.settings()->path("cache", "temporary", folder) : folder;
        QStringList results;
        background(&dialog, QString("正在导出 %1 件作品…").arg(ready.size()), [&](const std::atomic_bool &stop)
        {
            Database db(database);
            for (const auto &clip : std::as_const(ready))
            {
                if (stop)
                {
                    break;
                }
                try
                {
                    Ugoira::convert(db, clip, folder, type, stop, scratch);
                    results << clip.pid + " · 已导出";
                }
                catch (const std::exception &e)
                {
                    results << clip.pid + " · " + QString::fromUtf8(e.what());
                }
            }
        });
        update();
        preview->setPlainText(results.join('\n'));
        note->setText("本次结果 · 已完成文件保留，未完成项可另行导出");
    });
    dialog.exec();
}
}

void MainWindow::animations(bool open)
{
    const auto selected = gallery_->selected();
    if (open)
    {
        for (const auto &clip : versions(library_.database(), selected))
        {
            if (clip.kind == "ugoira" && clip.preferred)
            {
                try
                {
                    play(this, clip);
                    recordVisit(library_.database(), clip.work);
                }
                catch (const std::exception &e)
                {
                    QMessageBox::warning(this, "无法播放", QString::fromUtf8(e.what()));
                }
                return;
            }
        }
    }
    QDialog dialog(this);
    dialog.setWindowTitle("Ugoira 动图与转换");
    dialog.resize(860, 520);
    auto *column = new QVBoxLayout(&dialog);
    auto *row = new QHBoxLayout;
    column->addLayout(row);
    auto *list = new QTreeWidget;
    list->setRootIsDecorated(false);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list->setHeaderLabels(QStringList() << "PID" << "帧数" << "时长" << "原包与版本");
    list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    column->addWidget(list, 1);
    column->addWidget(Style::label("双击播放，Ctrl 或 Shift 多选后导出。导入会复制原包和 JSON 到默认归档目录。", Style::Text::Note));
    QList<Media> clips;
    qint64 focus = selected;
    const auto reload = [&]()
    {
        clips.clear();
        list->clear();
        for (const auto &asset : versions(library_.database()))
        {
            if (asset.kind == "ugoira")
            {
                auto *item = new QTreeWidgetItem(list, QStringList() << asset.pid
                    << QString::number(asset.details.value("frames").toInt())
                    << QString::number(asset.details.value("duration").toInt()) + " ms" << asset.label());
                item->setToolTip(3, asset.file.path());
                clips.append(asset);
                if (asset.work == focus && asset.preferred)
                {
                    list->setCurrentItem(item);
                }
            }
        }
    };
    reload();
    Style::action(row, "导入原包", [&]()
    {
        const auto root = writableRoot(library_);
        const auto zip = QFileDialog::getOpenFileName(&dialog, "选择原帧 ZIP", QString(), "原帧包 (*.zip *.ugoira)");
        if (zip.isEmpty())
        {
            return;
        }
        QByteArray package, timeline;
        background(&dialog, "正在检查内嵌帧表…", [&](const std::atomic_bool &stop)
        {
            package = Ugoira::read(zip);
            timeline = Ugoira::embeddedTimeline(package);
            if (stop)
            {
                throw std::runtime_error("已取消");
            }
        });
        if (timeline.isEmpty())
        {
            const auto json = QFileDialog::getOpenFileName(&dialog, "选择帧时间表或作品元数据", zip + ".frames.json", "JSON (*.json)");
            if (json.isEmpty())
            {
                return;
            }
            timeline = Ugoira::read(json, true);
        }
        const auto info = QJsonDocument::fromJson(timeline).object();
        auto suggestion = info.value("idNum").toVariant().toString();
        if (suggestion.isEmpty())
        {
            suggestion = info.value("id").toVariant().toString();
        }
        if (suggestion.isEmpty())
        {
            suggestion = QFileInfo(zip).completeBaseName().section('_', 0, 0).section('-', 0, 0);
        }
        const auto pid = QInputDialog::getText(&dialog, "确认归属", "作品 PID", QLineEdit::Normal, suggestion).trimmed();
        if (pid.isEmpty())
        {
            return;
        }
        const auto database = library_.databasePath();
        background(&dialog, "正在核对动图…", [&](const std::atomic_bool &stop)
        {
            Database db(database);
            focus = Ugoira::save(db, root, pid, QString(), package, timeline, "local", &stop);
        });
        reload();
    });
    row->addStretch();
    auto *button = Style::action(row, "播放", [&]()
    {
        if (list->currentItem())
        {
            const auto &clip = clips.at(list->indexOfTopLevelItem(list->currentItem()));
            play(&dialog, clip);
            recordVisit(library_.database(), clip.work);
        }
    });
    connect(list, &QTreeWidget::itemDoubleClicked, button, &QPushButton::click);
    Style::action(row, "导出所选", [&]()
    {
        QList<Media> chosen;
        for (auto *item : list->selectedItems())
        {
            chosen << clips.at(list->indexOfTopLevelItem(item));
        }
        exportClips(&dialog, library_, chosen);
    });
    dialog.exec();
    refreshGallery(focus);
}
