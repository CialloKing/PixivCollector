#include "MainWindow.h"
#include "Style.h"
#include "ArchiveDialog.h"
#include "AccountDialog.h"
#include "GalleryView.h"
#include "Inspector.h"
#include "Keys.h"
#include "components/Layouts.h"

#include <QApplication>
#include <QCloseEvent>
#include <QJsonArray>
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
    rows->setSpacing(1);
    auto *home = button("首页", "home", Style::Button::Nav);
    home->setObjectName("home");
    rows->addWidget(home);
    rows->addWidget(label("我的图库", Style::Text::Group));
    auto *selected = button("全部作品", "images", Style::Button::Nav);
    selected->setObjectName("all");
    selected->setCheckable(true);
    selected->setChecked(true);
    selected->setAutoExclusive(true);
    rows->addWidget(selected);
    const auto enabled = [rows](const QString &text, const QString &icon, bool scope = false)
    {
        auto *action = button(text, icon, Style::Button::Nav);
        action->setObjectName(icon);
        action->setCheckable(scope);
        action->setAutoExclusive(scope);
        rows->addWidget(action);
    };
    enabled("作品收藏", "heart", true);
    enabled("最近添加", "clock");
    enabled("画师", "artist");
    enabled("标签", "tag");
    enabled("分类", "folder");
    enabled("智能分类", "smart");
    enabled("Ugoira 动图", "animation");
    enabled("隐藏作品", "hidden", true);
    auto *pending = button("待识别", "unknown", Style::Button::Nav);
    pending->setObjectName("pending");
    pending->setCheckable(true);
    pending->setAutoExclusive(true);
    rows->addWidget(pending);
    rows->addWidget(label("下载与订阅", Style::Text::Group));
    enabled("新建下载", "add");
    enabled("下载管理", "download");
    enabled("画师订阅", "follow");
    enabled("自动任务", "auto");
    rows->addWidget(label("整理与维护", Style::Text::Group));
    enabled("重复图片", "copies");
    enabled("失效作品", "alert");
    auto *manage = button("归档管理", "archive", Style::Button::Nav);
    manage->setObjectName("archive");
    rows->addWidget(manage);
    rows->addStretch();
    auto *scroll = new QScrollArea;
    scroll->setObjectName("sidebar");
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
    stats_ = label("", Style::Text::Note);
    stats_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    stats_->setMinimumWidth(0);
    progress_ = label("本地模式", Style::Text::Note);
    progress_->setTextFormat(Qt::PlainText);
    progress_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    progress_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto *pause = new QPushButton("暂停");
    pause->setObjectName("scanPause");
    pause->hide();
    layout->addWidget(stats_);
    layout->addWidget(progress_, 1);
    layout->addWidget(pause);
    layout->addWidget(label("v" + QApplication::applicationVersion(), Style::Text::Note));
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
    leftToggle_ = button("折叠导航栏", "left", Style::Button::Icon);
    rightToggle_ = button("折叠详情栏", "right", Style::Button::Icon);
    leftToggle_->setObjectName("toggleNavigation");
    rightToggle_->setObjectName("toggleDetails");
    row->addWidget(leftToggle_);
    auto *mark = label("");
    mark->setObjectName("mark");
    row->addWidget(mark);
    row->addWidget(label("PixivCollector", Style::Text::Heading));
    row->addStretch();

    search_ = new QWidget;
    auto *actions = new QHBoxLayout(search_);
    actions->setContentsMargins(0, 0, 0, 0);
    query_ = new QLineEdit;
    query_->setObjectName("search");
    Style::setupSearch(*query_, "搜索作品、标签、画师或 PID");
    query_->setToolTip("例如 tag:猫 rating:>=4，按 Enter 搜索");
    actions->addWidget(query_, 1);
    auto *delay = new QTimer(this);
    delay->setSingleShot(true);
    connect(query_, &QLineEdit::textEdited, delay, [delay]()
    {
        delay->start(240);
    });
    connect(delay, &QTimer::timeout, this, [this]()
    {
        refreshGallery();
    });
    connect(query_, &QLineEdit::returnPressed, this, [this, delay]()
    {
        delay->stop();
        refreshGallery();
        if (!hint_->isVisible())
        {
            gallery_->setFocus();
        }
    });
    auto *download = button("新建任务", "add", Style::Button::Flat);
    download->setObjectName("newDownload");
    actions->addWidget(download);
    auto *account = button("账号", "account", Style::Button::Flat);
    account->setObjectName("account");
    actions->addWidget(account);
    connect(account, &QPushButton::clicked, accounts_, &AccountDialog::manage);
    connect(accounts_, &AccountDialog::currentChanged, account, [account](const QString &name, const QString &description)
    {
        account->setText(account->fontMetrics().elidedText(name, Qt::ElideRight, 88).replace("&", "&&"));
        account->setToolTip(description.toHtmlEscaped());
    });
    connect(accounts_, &AccountDialog::filter, this, [this](const QString &uid)
    {
        chooseScope("all", "account:" + uid);
    });
    row->addWidget(search_, 5);
    auto *settings = button("设置", "settings", Style::Button::Flat);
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
    title_ = label("全部作品", Style::Text::Heading);
    count_ = label("0", Style::Text::Count);
    row->addWidget(title_);
    row->addWidget(count_, 0, Qt::AlignVCenter);
    row->addStretch();
    buildTools(row);
    row->addWidget(makeOrganize());
    auto *manage = button("图库目录", "folder", Style::Button::Icon);
    row->addWidget(manage);
    connect(manage, &QPushButton::clicked, archive_, &ArchiveDialog::manage);
    column->addLayout(row);
    bookmarkBar_ = makeBookmarkBar();
    column->addWidget(bookmarkBar_);
    hint_ = label("", Style::Text::Muted);
    hint_->setTextFormat(Qt::PlainText);
    hint_->setWordWrap(true);
    hint_->hide();
    column->addWidget(hint_);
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
    intro->addWidget(label("图库还是空的", Style::Text::Title), 0, Qt::AlignHCenter);
    intro->addWidget(label("从已有图片目录开始，或设置新的归档位置。", Style::Text::Muted), 0, Qt::AlignHCenter);
    intro->addSpacing(16);
    auto *actions = new QHBoxLayout;
    actions->addStretch();
    auto *add = button("添加已有目录", "add", Style::Button::Primary);
    auto *destination = button("设置归档位置", "folder", Style::Button::Outline);
    actions->addWidget(add);
    actions->addWidget(destination);
    actions->addStretch();
    intro->addLayout(actions);
    intro->addSpacing(6);
    intro->addWidget(label("原地建立索引，保留原文件和目录结构", Style::Text::Note), 0, Qt::AlignHCenter);
    intro->addStretch(6);
    scroll->setWidget(welcome);
    stack_->addWidget(scroll);
    stack_->addWidget(gallery_);
    auto *none = new QWidget;
    auto *message = new QVBoxLayout(none);
    message->addStretch();
    message->addWidget(label("没有符合条件的作品", Style::Text::Heading), 0, Qt::AlignCenter);
    auto *clear = new QPushButton("返回全部作品");
    message->addWidget(clear, 0, Qt::AlignCenter);
    message->addStretch();
    stack_->addWidget(none);
    connect(clear, &QPushButton::clicked, this, [this]()
    {
        chooseScope("all");
    });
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

MainWindow::MainWindow(Settings &settings, Library &library)
    : settings_(settings), library_(library), archive_(new ArchiveDialog(library, this, &settings)),
      accounts_(new AccountDialog(library.accounts(), this)),
      gallery_(new GalleryView(library.thumbnailPath(), settings.values().value("cache").toObject().value("limitMiB").toInt(1024))),
      inspector_(new Inspector),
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
    setupDownloads();
    connect(findChild<QPushButton *>("home"), &QPushButton::clicked, this, &MainWindow::dashboard);
    connect(archive_, &ArchiveDialog::rebuildCache, gallery_, &GalleryView::rebuildCache);
    connect(gallery_, &GalleryView::cacheRebuilt, this, [this](qint64 left)
    {
        progress_->setText(left ? "部分缓存未清理，已开始重建" : "缓存已清理，正在重建缩略图");
    });
    if (!library_.backupWarning.isEmpty())
    {
        progress_->setText(library_.backupWarning);
        progress_->setToolTip(library_.backupWarning);
    }

    connect(findChild<QPushButton *>("archive"), &QPushButton::clicked, archive_, &ArchiveDialog::manage);
    const QStringList scopes =
    {
        "all", "heart", "hidden", "pending"
    };
    for (const auto &scope : scopes)
    {
        connect(findChild<QPushButton *>(scope), &QPushButton::clicked, this, [this, scope]()
        {
            chooseScope(scope);
        });
    }
    connect(findChild<QPushButton *>("artist"), &QPushButton::clicked, this, [this]()
    {
        mode_ = GalleryView::Artist;
        refreshGallery(gallery_->selected());
    });
    connect(findChild<QPushButton *>("clock"), &QPushButton::clicked, this, [this]()
    {
        order_ = 0;
        mode_ = GalleryView::Timeline;
        chooseScope("all");
    });
    connect(findChild<QPushButton *>("smart"), &QPushButton::clicked, this, &MainWindow::showCollections);
    connect(findChild<QPushButton *>("animation"), &QPushButton::clicked, this, [this]()
    {
        animations(false);
    });
    connect(findChild<QPushButton *>("tag"), &QPushButton::clicked, this, &MainWindow::showTags);
    connect(findChild<QPushButton *>("folder"), &QPushButton::clicked, this, &MainWindow::browseCategory);
    connect(findChild<QPushButton *>("copies"), &QPushButton::clicked, this, [this]()
    {
        showCopies();
    });
    connect(inspector_, &Inspector::manage, this, &MainWindow::showCopies);
    connect(gallery_, &GalleryView::selectionChanged, this, [this](int count)
    {
        if (!count)
        {
            inspector_->display(Card(), QList<Location>());
        }
        count_->setText(count > 1 ? QString("%1 / %2").arg(count).arg(gallery_->cards().size())
                                  : QString::number(gallery_->cards().size()));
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
    mode_ = qBound(0, state.value("view").toInt(), 5);
    order_ = qBound(0, state.value("order").toInt(), 3);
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
    setupTray();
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
    else if (action == "搜索")
    {
        if (query_->isVisible())
        {
            query_->setFocus();
            query_->selectAll();
        }
        else
        {
            editRules();
        }
    }
    else if (action == "全选")
    {
        gallery_->selectAll();
    }
    else if (action == "刷新")
    {
        // 介质上的第三方文件和动图也可能在程序外被更改。
        index_.invalidate();
        refreshGallery(gallery_->selected());
    }
    else if (action == "设置")
    {
        openSettings();
    }
    else
    {
        try
        {
            organize(action);
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(this, "整理未完成", QString::fromUtf8(e.what()));
        }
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
    state.insert("view", mode_);
    state.insert("order", order_);
    state.insert("geometry", QString::fromLatin1(saveGeometry().toBase64()));
    state.insert("leftWidth", leftWidth_);
    state.insert("rightWidth", rightWidth_);
    state.insert("leftOpen", leftOpen_);
    state.insert("rightOpen", rightOpen_);
    state.insert("preferRight", preferRight_);
    state.insert("trayClose", trayClose_);
    state.insert("bookmarkChoice", bookmarkChoice_);
    state.insert("bookmarkGroup", QJsonArray::fromStringList(bookmarkGroup_));
    state.insert("bookmarkAll", bookmarkMode_->currentIndex() == 1);
    return state;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (!quitting_ && !qApp->isSavingSession() && hideToTray())
    {
        event->ignore();
        return;
    }
    archive_->pause();
    archive_->hide();
    const auto error = settings_.save(appearance_, layoutState());
    if (!error.isEmpty())
    {
        QMessageBox::warning(this, "未保存窗口布局", error);
    }
    QMainWindow::closeEvent(event);
}
