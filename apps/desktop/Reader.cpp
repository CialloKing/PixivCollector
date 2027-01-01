#include "components/Layouts.h"
#include "MainWindow.h"
#include "GalleryView.h"
#include "Keys.h"
#include "PageCanvas.h"
#include "library/Media.h"
#include "library/Statistics.h"
#include "Style.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRandomGenerator>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace
{
class ReaderDialog final : public QDialog
{
public:
    using QDialog::QDialog;

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        // Esc 可被重新绑定，返回行为由阅读作用域统一处理。
        event->ignore();
    }
};
}

void MainWindow::openReader(bool preview)
{
    const auto works = gallery_->cards();
    int index = gallery_->currentIndex();
    if (index >= 0 && works.at(index).animated && !works.at(index).versions.isEmpty())
    {
        animations(true);
        return;
    }
    if (index < 0 || (!works.at(index).files && works.at(index).versions.isEmpty()))
    {
        return;
    }
    ReaderDialog dialog(this);
    dialog.setObjectName("reader");
    dialog.resize(size() * (preview ? 0.72 : 0.96));
    auto *column = new QVBoxLayout(&dialog);
    column->setContentsMargins(6, 6, 6, 6);
    auto *bar = new Style::ToolRow;
    column->addWidget(bar);
    auto *back = new QPushButton("返回");
    auto *title = Style::label("", Style::Text::Heading);
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    title->setTextFormat(Qt::PlainText);
    auto *layout = new Style::Segments(QStringList() << "单页" << "双页" << "连续滚动");
    layout->setAccessibleName("阅读模式");
    auto *rtl = new QCheckBox("从右向左");
    auto *fit = new QComboBox;
    fit->addItems(QStringList() << "适应窗口" << "适应宽度" << "原尺寸" << "自定义");
    auto *more = new QPushButton("更多");
    auto *menu = new QMenu(more);
    more->setMenu(menu);
    bar->leading->addWidget(back);
    bar->leading->addWidget(title, 1);
    bar->trailing->addWidget(layout);
    bar->trailing->addWidget(rtl);
    bar->trailing->addWidget(fit);
    bar->trailing->addWidget(more);
    auto *canvas = new PageCanvas(&dialog);
    column->addWidget(canvas, 1);
    auto *bottom = new QHBoxLayout;
    auto *prevWork = new QPushButton("上一件");
    auto *nextWork = new QPushButton("下一件");
    auto *prev = new QPushButton("上一页");
    auto *next = new QPushButton("下一页");
    auto *status = Style::label("", Style::Text::Muted);
    status->setAlignment(Qt::AlignCenter);
    bottom->addWidget(prevWork);
    bottom->addWidget(nextWork);
    bottom->addWidget(status, 1);
    bottom->addWidget(prev);
    bottom->addWidget(next);
    column->addLayout(bottom);
    if (preview)
    {
        layout->hide();
        rtl->hide();
        prevWork->hide();
        nextWork->hide();
    }
    else
    {
        layout->setCurrentIndex(qBound(0, reading_.value("mode").toInt(), 2));
        fit->setCurrentIndex(qBound(0, reading_.value("fit").toInt(), 3));
        rtl->setChecked(reading_.value("rtl").toBool());
    }
    double custom = reading_.value("zoom").toDouble(1);
    const auto configure = [&]()
    {
        canvas->configure(layout->currentIndex(), rtl->isChecked(), fit->currentIndex(), custom);
    };
    configure();
    const auto show = [&](int target)
    {
        index = (target + int(works.size())) % int(works.size());
        const auto &work = works[index];
        title->setText(work.name());
        dialog.setWindowTitle((preview ? "快速预览 · " : "查看器 · ") + work.name());
        try
        {
            canvas->load(work, readingFiles(library_, work.id));
            if (!work.marks.hidden)
            {
                recordVisit(library_.database(), work.id);
            }
        }
        catch (const std::exception &e)
        {
            canvas->load(work, QList<Location>());
            QMessageBox::warning(&dialog, "无法载入", QString::fromUtf8(e.what()));
        }
    };
    connect(canvas, &PageCanvas::changed, &dialog, [&]()
    {
        status->setText(canvas->position());
    });
    connect(canvas, &PageCanvas::zoomed, &dialog, [&]()
    {
        custom = canvas->scale();
        const QSignalBlocker block(fit);
        fit->setCurrentIndex(3);
    });
    connect(layout, &Style::Segments::currentIndexChanged, &dialog, configure);
    connect(fit, &QComboBox::currentIndexChanged, &dialog, configure);
    connect(rtl, &QCheckBox::toggled, &dialog, configure);
    QTimer timer;
    timer.setInterval(4500);
    auto *play = menu->addAction("放映");
    play->setCheckable(true);
    connect(&timer, &QTimer::timeout, &dialog, [&]()
    {
        show(index + 1);
    });
    const auto act = [&](const QString &action)
    {
        if (action == "返回")
        {
            dialog.accept();
        }
        else if (action == "全屏")
        {
            dialog.isFullScreen() ? dialog.showNormal() : dialog.showFullScreen();
        }
        else if (action == "放映")
        {
            timer.isActive() ? timer.stop() : timer.start();
            play->setChecked(timer.isActive());
        }
        else if (action == "随机")
        {
            show(index + 1 + QRandomGenerator::global()->bounded(qMax(1, int(works.size()) - 1)));
        }
        else if (action == "上一件" || action == "下一件")
        {
            show(index + (action == "上一件" ? -1 : 1));
        }
        else if (action == "上一页" || action == "下一页")
        {
            canvas->turn(action == "上一页" ? -1 : 1);
        }
        else if (action == "适应窗口" || action == "原尺寸")
        {
            fit->setCurrentIndex(action == "适应窗口" ? 0 : 2);
        }
        else
        {
            const auto file = canvas->current();
            const auto &work = works[index];
            if (action == "元数据")
            {
                QMessageBox info(&dialog);
                info.setWindowTitle("元数据");
                info.setTextFormat(Qt::PlainText);
                info.setText(work.name() + "\n" + work.artist + "\n" + work.link() + "\n"
                    + work.source.value("description").toString() + "\n" + work.tags.join("、") + "\n"
                    + canvas->position() + "\n" + file.path() + "\n" + file.metadata + "\n" + file.evidence + "\n" + file.hash);
                info.exec();
            }
            else if (action == "定位文件")
            {
                Style::locate(&dialog, file);
            }
            else if (!file.available() || !QDesktopServices::openUrl(QUrl::fromLocalFile(file.path())))
            {
                QMessageBox::warning(&dialog, "无法打开", "文件离线、已变化或未关联外部程序。");
            }
        }
    };
    Keys::install(&dialog, bindings_, true, [&](const QString &action)
    {
        if (rtl->isChecked() && (action == "上一页" || action == "下一页"))
        {
            canvas->turn(action == "上一页" ? 1 : -1);
        }
        else
        {
            act(action);
        }
    });
    const QList<QPushButton *> controls =
    {
        back, prevWork, nextWork, prev, next
    };
    for (auto *control : controls)
    {
        connect(control, &QPushButton::clicked, &dialog, [&, control]()
        {
            act(control->text());
        });
    }
    const QStringList actions =
    {
        "全屏", "随机", "元数据", "外部打开", "定位文件"
    };
    for (const auto &name : actions)
    {
        menu->addAction(name, &dialog, [&, name]()
        {
            act(name);
        });
    }
    connect(play, &QAction::triggered, &dialog, [&]()
    {
        act("放映");
    });
    show(index);
    canvas->setFocus();
    dialog.exec();
    if (!preview)
    {
        reading_.insert("mode", layout->currentIndex());
        reading_.insert("rtl", rtl->isChecked());
        reading_.insert("fit", fit->currentIndex());
        reading_.insert("zoom", custom);
    }
    gallery_->setFocus();
}
