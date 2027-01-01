#include "MainWindow.h"
#include "Style.h"
#include "ArchiveDialog.h"
#include "GalleryView.h"
#include "Inspector.h"
#include "Keys.h"

#include <QApplication>
#include <QCloseEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyleHints>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>

using Style::button;
using Style::label;

namespace
{
QWidget *navigation()
{
    auto *list = new QWidget;
    list->setObjectName("navigation");
    auto *rows = new QVBoxLayout(list);
    rows->setContentsMargins(12, 12, 12, 16);
    rows->setSpacing(2);
    const auto item = [rows](const QString &text, const QString &icon)
    {
        rows->addWidget(button(text, icon, "nav", false));
    };
    item("首页", "home");
    rows->addWidget(label("我的图库", "group"));
    auto *selected = button("全部作品", "images", "nav");
    selected->setObjectName("all");
    selected->setCheckable(true);
    selected->setChecked(true);
    selected->setAutoExclusive(true);
    rows->addWidget(selected);
    item("我的收藏", "heart");
    item("最近添加", "clock");
    item("画师", "artist");
    item("标签", "tag");
    item("分类", "folder");
    item("智能分类", "smart");
    item("隐藏作品", "hidden");
    auto *pending = button("待识别", "unknown", "nav");
    pending->setObjectName("pending");
    pending->setCheckable(true);
    pending->setAutoExclusive(true);
    rows->addWidget(pending);
    rows->addWidget(label("下载与订阅", "group"));
    item("新建下载", "add");
    item("下载管理", "download");
    item("画师订阅", "follow");
    item("自动任务", "auto");
    rows->addWidget(label("整理与维护", "group"));
    item("重复图片", "copies");
    item("失效作品", "alert");
    auto *manage = button("归档管理", "archive", "nav");
    manage->setObjectName("archive");
    rows->addWidget(manage);
    rows->addStretch();
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setWidget(list);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setAccessibleName("导航");
    return scroll;
}
}

QWidget *MainWindow::makeFooter()
{
    auto *bar = new QFrame;
    bar->setObjectName("footer");
    auto *layout = new QHBoxLayout(bar);
    layout->setContentsMargins(18, 8, 18, 8);
    stats_ = label("", "note");
    stats_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    stats_->setMinimumWidth(0);
    progress_ = label("本地模式", "note");
    progress_->setTextFormat(Qt::PlainText);
    progress_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    progress_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto *pause = new QPushButton("暂停");
    pause->hide();
    layout->addWidget(stats_);
    layout->addWidget(progress_, 1);
    layout->addWidget(pause);
    layout->addWidget(label("v" + QApplication::applicationVersion(), "note"));
    connect(pause, &QPushButton::clicked, archive_, &ArchiveDialog::pause);
    connect(archive_, &ArchiveDialog::progress, this, [this, pause](const QString &message, bool running)
    {
        progress_->setText(message);
        progress_->setToolTip(message);
        pause->setVisible(running);
        inspector_->enableEditing(!running);
    });
    return bar;
}

QWidget *MainWindow::makeHeader()
{
    auto *header = new QFrame;
    header->setObjectName("header");
    auto *row = new QHBoxLayout(header);
    row->setContentsMargins(14, 12, 14, 12);
    row->setSpacing(8);
    leftToggle_ = button("折叠导航栏", "left", "icon");
    rightToggle_ = button("折叠详情栏", "right", "icon");
    leftToggle_->setObjectName("toggleNavigation");
    rightToggle_->setObjectName("toggleDetails");
    row->addWidget(leftToggle_);
    auto *mark = label("");
    mark->setObjectName("mark");
    row->addWidget(mark);
    row->addWidget(label("PixivCollector", "heading"));
    row->addStretch();

    search_ = new QWidget;
    auto *actions = new QHBoxLayout(search_);
    actions->setContentsMargins(0, 0, 0, 0);
    auto *search = new QLineEdit;
    search->setPlaceholderText("搜索作品、标签、画师或 PID");
    search->setToolTip("搜索暂不可用");
    search->setEnabled(false);
    actions->addWidget(search, 1);
    actions->addWidget(button("新建任务", "add", "flat", false));
    actions->addWidget(button("账号", "account", "flat", false));
    row->addWidget(search_, 5);
    auto *settings = button("设置", "settings", "flat");
    settings->setObjectName("settings");
    row->addWidget(settings);
    row->addWidget(rightToggle_);
    connect(settings, &QPushButton::clicked, this, &MainWindow::openSettings);
    connect(leftToggle_, &QPushButton::clicked, this, [this]()
    {
        leftOpen_ = panes_->widget(0)->isHidden();
        preferRight_ = false;
        arrange();
    });
    connect(rightToggle_, &QPushButton::clicked, this, [this]()
    {
        rightOpen_ = panes_->widget(2)->isHidden();
        preferRight_ = rightOpen_;
        arrange();
    });
    return header;
}

QWidget *MainWindow::makeCanvas()
{
    auto *canvas = new QWidget;
    canvas->setObjectName("canvas");
    auto *column = new QVBoxLayout(canvas);
    column->setContentsMargins(18, 16, 12, 6);
    auto *row = new QHBoxLayout;
    title_ = label("全部作品", "heading");
    count_ = label("0", "count");
    row->addWidget(title_);
    row->addWidget(count_, 0, Qt::AlignVCenter);
    row->addStretch();
    tools_ = new QWidget;
    auto *tools = new QHBoxLayout(tools_);
    tools->setContentsMargins(0, 0, 0, 0);
    tools->addWidget(button("排序", "sort", "flat", false));
    tools->addWidget(button("筛选", "filter", "flat", false));
    tools->addWidget(button("切换视图", "grid", "icon", false));
    row->addWidget(tools_);
    auto *manage = button("图库目录", "folder", "icon");
    row->addWidget(manage);
    connect(manage, &QPushButton::clicked, archive_, &ArchiveDialog::manage);
    column->addLayout(row);
    stack_ = new QStackedWidget;
    column->addWidget(stack_, 1);

    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto *welcome = new QWidget;
    auto *intro = new QVBoxLayout(welcome);
    intro->addStretch(4);
    auto *empty = label("");
    empty->setObjectName("empty");
    intro->addWidget(empty, 0, Qt::AlignHCenter);
    intro->addSpacing(10);
    intro->addWidget(label("图库还是空的", "title"), 0, Qt::AlignHCenter);
    intro->addWidget(label("从已有图片目录开始，或设置新的归档位置。", "muted"), 0, Qt::AlignHCenter);
    intro->addSpacing(16);
    auto *actions = new QHBoxLayout;
    actions->addStretch();
    auto *add = button("添加已有目录", "add", "primary");
    auto *destination = button("设置归档位置", "folder", "outline");
    actions->addWidget(add);
    actions->addWidget(destination);
    actions->addStretch();
    intro->addLayout(actions);
    intro->addSpacing(6);
    intro->addWidget(label("原地建立索引，保留原文件和目录结构", "note"), 0, Qt::AlignHCenter);
    intro->addStretch(6);
    scroll->setWidget(welcome);
    stack_->addWidget(scroll);
    stack_->addWidget(gallery_);
    auto *done = label("没有待识别的作品", "muted");
    done->setAlignment(Qt::AlignCenter);
    stack_->addWidget(done);
    connect(add, &QPushButton::clicked, this, [this]()
    {
        archive_->add(false);
    });
    connect(destination, &QPushButton::clicked, this, [this]()
    {
        archive_->add(true);
    });
    return canvas;
}

void MainWindow::refreshGallery(qint64 select)
{
    try
    {
        auto result = library_.gallery(pendingOnly_);
        const auto count = result.cards.size();
        title_->setText(pendingOnly_ ? "待识别" : "全部作品");
        count_->setText(QString::number(count));
        stats_->setText(QString("%1 件作品    ·    %2 个文件    ·    %3")
            .arg(count).arg(result.files).arg(QLocale().formattedDataSize(result.bytes)));
        inspector_->display(Card(), QList<Location>());
        stack_->setCurrentIndex(count ? 1 : pendingOnly_ ? 2 : 0);
        gallery_->setCards(std::move(result.cards), select);
    }
    catch (const std::exception &e)
    {
        QMessageBox::warning(this, "无法读取图库", QString::fromUtf8(e.what()));
    }
}

MainWindow::MainWindow(Settings &settings, Library &library)
    : settings_(settings), library_(library), archive_(new ArchiveDialog(library, this)),
      gallery_(new GalleryView(library.thumbnailPath())), inspector_(new Inspector),
      appearance_(settings.appearance()), panes_(new QSplitter)
{
    setWindowTitle(QApplication::applicationName());
    // 允许先缩小窗口再切换到窄布局，避免工具栏的最小尺寸卡住断点。
    setMinimumSize(440, 320);
    auto *body = new QWidget;
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(makeHeader());
    panes_->addWidget(navigation());
    panes_->addWidget(makeCanvas());
    panes_->addWidget(inspector_);
    panes_->setChildrenCollapsible(false);
    panes_->widget(0)->setMaximumWidth(600);
    panes_->widget(2)->setMaximumWidth(800);
    panes_->setHandleWidth(1);
    panes_->setStretchFactor(1, 1);
    layout->addWidget(panes_, 1);
    layout->addWidget(makeFooter());
    setCentralWidget(body);

    connect(findChild<QPushButton *>("archive"), &QPushButton::clicked, archive_, &ArchiveDialog::manage);
    connect(findChild<QPushButton *>("pending"), &QPushButton::toggled, this, [this](bool pending)
    {
        pendingOnly_ = pending;
        refreshGallery();
    });
    connect(archive_, &ArchiveDialog::indexChanged, this, [this]()
    {
        refreshGallery(gallery_->selected());
    });
    connect(gallery_, &GalleryView::chosen, this, [this](const Card &card)
    {
        try
        {
            inspector_->display(card, library_.locations(card.id));
            if (inspector_->isHidden() && rightToggle_->isEnabled())
            {
                rightToggle_->click();
            }
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(this, "无法读取作品", QString::fromUtf8(e.what()));
        }
    });
    connect(inspector_, &Inspector::confirm, this, [this](qint64 file, const QString &pid, int page)
    {
        try
        {
            refreshGallery(library_.confirm(file, pid, page));
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(this, "未确认归属", QString::fromUtf8(e.what()));
        }
    });
    connect(gallery_, &GalleryView::activated, this, [this]()
    {
        openReader(false);
    });

    const auto state = settings.window();
    reading_ = state.value("reading").toObject();
    bindings_ = state.value("keys").toObject();
    Keys::install(this, bindings_, false, [this](const QString &action)
    {
        command(action);
    });
    leftWidth_ = qBound(1, state.value("leftWidth").toInt(208), 600);
    rightWidth_ = qBound(1, state.value("rightWidth").toInt(270), 800);
    leftOpen_ = state.value("leftOpen").toBool(true);
    rightOpen_ = state.value("rightOpen").toBool(true);
    preferRight_ = state.value("preferRight").toBool(false);
    applyAppearance(appearance_);
    refreshGallery();
    for (const auto &root : library_.roots())
    {
        if (!root.online || root.state == "paused")
        {
            progress_->setText(root.online ? "扫描已暂停，请在归档管理中继续" : "有目录离线，请在归档管理中核实");
            break;
        }
    }
    resize(1220, 820);
    restoreGeometry(QByteArray::fromBase64(state.value("geometry").toString().toLatin1()));
    connect(panes_, &QSplitter::splitterMoved, this, [this]()
    {
        const auto widths = panes_->sizes();
        if (widths[0] > 0)
        {
            leftWidth_ = widths[0];
        }
        if (widths[2] > 0)
        {
            rightWidth_ = widths[2];
        }
        tools_->setVisible(widths[1] >= qRound(505 * appearance_.scale / 100.0));
    });
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this]()
    {
        if (appearance_.theme == "system")
        {
            applyAppearance(appearance_);
        }
    });
    // Qt 会在屏幕移除通知之后继续换算窗口的物理尺寸，等切换结束再约束边框。
    auto *relocate = new QTimer(this);
    relocate->setSingleShot(true);
    connect(relocate, &QTimer::timeout, this, &MainWindow::fitToScreen);
    connect(qApp, &QGuiApplication::screenRemoved, relocate, qOverload<>(&QTimer::start));
    QTimer::singleShot(0, this, [this, relocate]()
    {
        fitToScreen();
        connect(windowHandle(), &QWindow::screenChanged, relocate, qOverload<>(&QTimer::start));
    });
}

void MainWindow::command(const QString &action)
{
    if (action == "打开作品" || action == "快速预览")
    {
        openReader(action == "快速预览");
    }
    else if (action == "刷新")
    {
        refreshGallery(gallery_->selected());
    }
    else if (action == "设置")
    {
        openSettings();
    }
}

void MainWindow::applyAppearance(const Appearance &value)
{
    appearance_ = value;
    Style::apply(this, value);
    gallery_->setScale(value.scale);
    arrange();
}

void MainWindow::arrange()
{
    const auto px = [this](int n)
    {
        return qRound(n * appearance_.scale / 100.0);
    };
    // 窄窗口只临时收起侧栏，不覆盖用户在宽屏上选择的宽度和展开状态。
    const int available = width() - px(380) - 2;
    const int leftMin = px(164);
    const int rightMin = px(184);
    const bool bothFit = available >= leftMin + rightMin;
    const bool left = leftOpen_ && available >= leftMin
        && (bothFit || !rightOpen_ || !preferRight_ || available < rightMin);
    const bool right = rightOpen_ && available >= rightMin && (bothFit || !left);
    const int l = left ? qBound(leftMin, leftWidth_, available - (right ? rightMin : 0)) : 0;
    const int r = right ? qBound(rightMin, rightWidth_, available - l) : 0;

    panes_->widget(0)->setMinimumWidth(leftMin);
    panes_->widget(1)->setMinimumWidth(left || right ? px(380) : 0);
    panes_->widget(2)->setMinimumWidth(rightMin);
    panes_->widget(0)->setVisible(left);
    panes_->widget(2)->setVisible(right);
    panes_->setSizes(QList<int>() << l << width() - l - r - left - right << r);
    tools_->setVisible(width() - l - r >= px(505));
    search_->setVisible(width() >= px(880));
    const auto toggle = [](QPushButton *control, bool expanded, bool fits, const QString &name)
    {
        const QString action = (expanded ? "折叠" : "展开") + name;
        control->setEnabled(fits);
        control->setAccessibleName(action);
        control->setToolTip(fits ? action : "请拉宽窗口以展开" + name);
    };
    toggle(leftToggle_, left, available >= leftMin, "导航栏");
    toggle(rightToggle_, right, available >= rightMin, "详情栏");
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    arrange();
}

void MainWindow::fitToScreen()
{
    auto *handle = windowHandle();
    if (!handle || isMaximized() || isFullScreen() || isMinimized())
    {
        return;
    }
    const auto area = screen()->availableGeometry();
    const auto bounds = area.marginsRemoved(handle->frameMargins());
    QRect target = geometry();
    target.setSize(target.size().boundedTo(bounds.size()));
    target.moveLeft(qBound(bounds.left(), target.left(), bounds.right() - target.width() + 1));
    target.moveTop(qBound(bounds.top(), target.top(), bounds.bottom() - target.height() + 1));
    // 跨 DPI 移除屏幕后，控件的缓存尺寸可能仍与目标相同，但原生窗口已放大。
    // 直接设置完整窗口矩形，避免 QWidget 只更新坐标而跳过尺寸同步。
    if (handle->geometry() != target)
    {
        handle->setGeometry(target);
    }
}

QJsonObject MainWindow::layoutState() const
{
    auto state = settings_.window();
    state.insert("keys", bindings_);
    state.insert("reading", reading_);
    state.insert("geometry", QString::fromLatin1(saveGeometry().toBase64()));
    state.insert("leftWidth", leftWidth_);
    state.insert("rightWidth", rightWidth_);
    state.insert("leftOpen", leftOpen_);
    state.insert("rightOpen", rightOpen_);
    state.insert("preferRight", preferRight_);
    return state;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    archive_->pause();
    archive_->hide();
    const auto error = settings_.save(appearance_, layoutState());
    if (!error.isEmpty())
    {
        QMessageBox::warning(this, "未保存窗口布局", error);
    }
    QMainWindow::closeEvent(event);
}
