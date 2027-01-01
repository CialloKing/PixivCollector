#include "components/Feedback.h"
#include "components/Layouts.h"
#include "components/Theme.h"
#include "components/Views.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCommandLineParser>
#include <QHeaderView>
#include <QLineEdit>
#include <QProgressBar>
#include <QScrollArea>
#include <QRadioButton>
#include <QSpinBox>
#include <QTableWidget>

namespace
{
using namespace Style;

// 展示项按实际字体和可用宽度分列，避免在窄窗口压缩按钮文字。
class Samples final : public QWidget
{
public:
    explicit Samples(int minWidth = 0, int gap = 12) : minWidth_(minWidth)
    {
        grid_->setContentsMargins(0, 0, 0, 0);
        grid_->setSpacing(gap);
        grid_->setSizeConstraint(QLayout::SetNoConstraint);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }

    QVBoxLayout *cell()
    {
        auto *item = new QWidget(this);
        cells_ << item;
        auto *column = new QVBoxLayout(item);
        column->setContentsMargins(0, 0, 0, 0);
        return column;
    }

    void sample(QPushButton *control, const QString &name)
    {
        auto *column = cell();
        column->addWidget(control, 1, Qt::AlignCenter);
        column->addWidget(label(name, Text::Note), 0, Qt::AlignHCenter);
        QObject::connect(control, &QPushButton::clicked, this, [this, control]()
        {
            notify(this, control->accessibleName() + "  ·  组件演示");
        });
    }

    QSize minimumSizeHint() const override
    {
        return QSize(0, sizeHint().height());
    }

protected:
    bool event(QEvent *event) override
    {
        if ((event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest) && !cells_.isEmpty())
        {
            int cellWidth = minWidth_;
            for (auto *cell : cells_)
            {
                cellWidth = qMax(cellWidth, cell->sizeHint().width());
            }
            const int gap = grid_->spacing();
            const int total = int(cells_.size());
            const int fit = qBound(1, (width() + gap) / (cellWidth + gap), total);
            const int rows = (total + fit - 1) / fit;
            const int columns = (total + rows - 1) / rows;
            if (columns != columns_)
            {
                for (int i = 0; i < columns_; ++i)
                {
                    grid_->setColumnStretch(i, 0);
                }
                columns_ = columns;
                for (int i = 0; i < total; ++i)
                {
                    grid_->addWidget(cells_.at(i), i / columns, i % columns);
                    grid_->setColumnStretch(i % columns, 1);
                }
                updateGeometry();
            }
        }
        return QWidget::event(event);
    }

private:
    QGridLayout *grid_ = new QGridLayout(this);
    QList<QWidget *> cells_;
    int minWidth_;
    int columns_ = 0;
};

void addControls(QVBoxLayout *page)
{
    auto *buttons = new Samples;
    card(page, "操作按钮", label("Button", Text::Note))->addWidget(buttons);
    buttons->sample(button("新建任务", "add", Button::Primary), "Primary");
    buttons->sample(button("编辑信息"), "Outline");
    buttons->sample(button("刷新", "auto", Button::Flat), "Flat");
    buttons->sample(button("移除作品", QString(), Button::Danger), "Danger");
    buttons->sample(button("查看详情", QString(), Button::Link), "Link");
    buttons->sample(button("作品收藏", "heart", Button::Nav), "Nav");
    auto *disabled = button("不可用");
    disabled->setDisabled(true);
    buttons->sample(disabled, "Disabled");
}

void addText(QVBoxLayout *page)
{
    auto *column = card(page, "文字与选择", label("Text", Text::Note));
    const auto example = [column](const QString &text, Text role, const QString &name)
    {
        auto *row = new QHBoxLayout;
        row->addWidget(label(text, role), 1);
        row->addWidget(label(name, Text::Note));
        column->addLayout(row);
    };
    example("我的图库", Text::Title, "Title");
    example("全部作品", Text::Heading, "Heading");
    example("最近添加", Text::CardTitle, "CardTitle");
    example("雨后的公园 · 青叶", Text::Body, "Body");
    example("按 Ctrl + F 搜索作品", Text::Note, "Note");
    auto *options = new ToolRow;
    auto *all = new QRadioButton("全部");
    all->setChecked(true);
    options->leading->addWidget(all);
    options->leading->addWidget(new QRadioButton("仅收藏"));
    auto *pages = new QCheckBox("多页作品");
    pages->setCheckState(Qt::PartiallyChecked);
    options->trailing->addWidget(pages);
    column->addWidget(options);
}

void addIcons(QVBoxLayout *page)
{
    auto *icons = new Samples;
    card(page, "图标", label("Glyph", Text::Note))->addWidget(icons);
    const auto names = QStringList() << "home" << "images" << "heart" << "clock" << "artist"
        << "folder" << "tag" << "filter" << "search" << "download" << "settings";
    for (const auto &name : names)
    {
        auto *icon = button(name, name);
        icon->setText(QString());
        icons->sample(icon, name);
    }
}

void addExamples(QVBoxLayout *page)
{
    auto *metrics = new Samples(0, 8);
    page->addWidget(metrics);
    metric(metrics->cell(), "图库作品", "1,284");
    metric(metrics->cell(), "关注画师", "86");
    metric(metrics->cell(), "归档空间", "12.6 GiB");

    auto *count = label("3 项", Text::Count);
    auto *tasks = card(page, "任务列表", count);
    auto *tools = new ToolRow;
    tasks->addWidget(tools);
    auto *search = new QLineEdit;
    setupSearch(*search, "搜索任务或画师");
    search->setObjectName("taskSearch");
    tools->leading->addWidget(search, 1);
    auto *add = button("新建任务", "add", Button::Primary);
    auto *remove = button("移除", QString(), Button::Danger);
    auto *retry = button("重试失败");
    auto *info = button("查看详情", "unknown", Button::Icon);
    auto *actions = new ToolRow;
    actions->leading->addWidget(add);
    actions->leading->addWidget(retry);
    actions->trailing->addWidget(remove);
    actions->trailing->addWidget(info);
    tools->trailing->addWidget(actions);

    auto *table = new QTableWidget(0, 4);
    setupPreview(*table);
    table->setHorizontalHeaderLabels(QStringList() << "作品" << "画师" << "页数" << "状态");
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setAccessibleName("示例任务");
    tasks->addWidget(table);
    const auto append = [table](const QStringList &fields)
    {
        const int row = table->rowCount();
        table->insertRow(row);
        for (int i = 0; i < fields.size(); ++i)
        {
            table->setItem(row, i, new QTableWidgetItem(fields.at(i)));
        }
    };
    append(QStringList() << "雨后的公园" << "青叶" << "8 / 12" << "下载中");
    append(QStringList() << "风从海上来" << "南川" << "6 / 6" << "已归档");
    append(QStringList() << "夜行列车" << "水原" << "0 / 4" << "失败");

    auto *progress = new QProgressBar;
    progress->setTextVisible(false);
    progress->setFixedHeight(8);
    progress->setAccessibleName("当前任务进度");
    tasks->addWidget(progress);
    auto *status = label("", Text::Muted);
    tasks->addWidget(status);
    const auto update = [=]()
    {
        const int row = table->currentRow();
        const bool selected = row >= 0 && !table->isRowHidden(row) && !table->selectedItems().isEmpty();
        remove->setEnabled(selected);
        info->setEnabled(selected);
        retry->setEnabled(selected && table->item(row, 3)->text() == "失败");
        if (!selected)
        {
            progress->setValue(0);
            setRole(*status, Text::Muted);
            status->setText("没有选中的任务");
            return;
        }
        const auto pages = table->item(row, 2)->text().split(" / ");
        progress->setRange(0, pages.last().toInt());
        progress->setValue(pages.first().toInt());
        const auto state = table->item(row, 3)->text();
        setRole(*status, state == "失败" ? Text::Danger : state == "已归档" ? Text::Success : Text::Muted);
        status->setText(state + "  ·  " + table->item(row, 0)->text() + "  ·  " + pages.join(" / ") + " 页");
    };
    const auto filter = [=]()
    {
        int first = -1;
        int visible = 0;
        for (int row = 0; row < table->rowCount(); ++row)
        {
            const auto text = table->item(row, 0)->text() + " " + table->item(row, 1)->text();
            const bool match = text.contains(search->text().trimmed(), Qt::CaseInsensitive);
            table->setRowHidden(row, !match);
            if (match)
            {
                ++visible;
                if (first == -1)
                {
                    first = row;
                }
            }
        }
        count->setText(QString::number(visible) + " 项");
        if (first >= 0)
        {
            table->selectRow(first);
        }
        update();
    };
    filter();
    QObject::connect(table, &QTableWidget::itemSelectionChanged, table, update);
    QObject::connect(search, &QLineEdit::textChanged, table, filter);
    QObject::connect(add, &QPushButton::clicked, table, [=]()
    {
        search->clear();
        append(QStringList() << "清晨的港口" << "青叶" << "0 / 3" << "待确认");
        filter();
        table->selectRow(table->rowCount() - 1);
        notify(table, "已添加示例任务");
    });
    QObject::connect(info, &QPushButton::clicked, table, [=]()
    {
        notify(table, status->text());
    });
    QObject::connect(remove, &QPushButton::clicked, table, [=]()
    {
        if (confirm(table, "移除任务", "从预览列表中移除所选任务？", QMessageBox::Cancel, Button::Danger))
        {
            table->removeRow(table->currentRow());
            filter();
            notify(table, "已移除示例任务");
        }
    });
    QObject::connect(retry, &QPushButton::clicked, table, [=]()
    {
        table->item(table->currentRow(), 3)->setText("等待下载");
        update();
        notify(table, "示例任务已重新排队");
    });
}

QCheckBox *addSettings(QVBoxLayout *page)
{
    page->setSpacing(9);
    auto *filter = new QLineEdit;
    setupSearch(*filter, "搜索下方设置");
    page->addWidget(filter);
    auto *group = new SettingsGroup("浏览与阅读");
    page->addWidget(group);
    auto *motion = new QCheckBox;
    motion->setChecked(true);
    group->add("界面动效", motion, "悬停、点击和开关过渡");
    auto *mode = new QComboBox;
    mode->addItems(QStringList() << "网格" << "瀑布流" << "画师");
    group->add("图库视图", mode);
    auto *width = new QSpinBox;
    width->setRange(96, 512);
    width->setSingleStep(8);
    width->setSuffix(" px");
    width->setValue(184);
    group->add("缩略图宽度", width);
    auto *empty = label("没有匹配的设置", Text::Muted);
    page->addWidget(empty);
    empty->hide();
    QObject::connect(filter, &QLineEdit::textChanged, group, [=](const QString &term)
    {
        empty->setVisible(!group->filter(term));
    });
    page->addStretch();
    return motion;
}
}

int main(int argc, char **argv)
{
#ifdef Q_OS_WIN
    // Qt 的离屏插件不会自动枚举 Windows 字体，预览进程单独指定系统字体目录。
    if (!qEnvironmentVariableIsSet("QT_QPA_FONTDIR"))
    {
        qputenv("QT_QPA_FONTDIR", qgetenv("WINDIR") + "/Fonts");
    }
#endif
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    QCommandLineParser args;
    args.addHelpOption();
    args.addOption(QCommandLineOption("dark", "使用深色主题"));
    args.addOption(QCommandLineOption("snapshot", "保存整页预览后退出", "png"));
    args.addOption(QCommandLineOption("width", "预览宽度", "px", "960"));
    args.addOption(QCommandLineOption("scale", "界面缩放百分比", "percent", "100"));
    args.process(app);

    QScrollArea window;
    window.setWindowTitle("PixivCollector · 组件预览");
    window.setWidgetResizable(true);
    auto *sheet = new QWidget;
    auto *page = new QVBoxLayout(sheet);
    page->setContentsMargins(24, 24, 24, 24);
    page->setSpacing(16);
    auto *header = new Style::ToolRow;
    page->addWidget(header);
    auto *mark = Style::label("");
    mark->setPixmap(Style::picture(":/icons/mark.svg", 44));
    window.setWindowIcon(QIcon(mark->pixmap()));
    header->leading->addWidget(mark);
    auto *title = new QVBoxLayout;
    title->setSpacing(2);
    title->addWidget(Style::label("PixivCollector", Style::Text::Title));
    title->addWidget(Style::label("桌面组件预览   /   示例数据", Style::Text::Note));
    header->leading->addLayout(title);
    header->leading->addStretch();
    auto *theme = new Style::Segments(QStringList() << "浅色" << "深色");
    theme->setAccessibleName("主题");
    theme->setCurrentIndex(args.isSet("dark") ? 1 : 0);
    auto *density = new QComboBox;
    density->setAccessibleName("界面密度");
    density->addItem("紧凑", "compact");
    density->addItem("标准", "standard");
    density->addItem("宽松", "relaxed");
    density->setCurrentIndex(1);
    auto *scale = new QComboBox;
    scale->setAccessibleName("界面缩放");
    for (int i = 80; i <= 150; i += 10)
    {
        scale->addItem(QString::number(i) + "%", i);
    }
    scale->setCurrentIndex(scale->findData(args.value("scale").toInt()));
    if (scale->currentIndex() < 0)
    {
        return 2;
    }
    auto *accent = new Style::AccentButton;
    auto *reset = Style::button("重置配色", QString(), Style::Button::Link);
    QObject::connect(reset, &QPushButton::clicked, accent, [accent]()
    {
        accent->setColor(QColor());
    });
    auto *preferences = new Style::ToolRow;
    preferences->leading->addWidget(theme);
    preferences->leading->addWidget(density);
    preferences->leading->addWidget(scale);
    preferences->trailing->addWidget(accent);
    preferences->trailing->addWidget(reset);
    header->trailing->addWidget(preferences);
    addControls(page);
    auto *columns = new Samples(364);
    page->addWidget(columns);
    addText(columns->cell());
    auto *motion = addSettings(columns->cell());
    addIcons(page);
    addExamples(page);
    page->addStretch();
    window.setWidget(sheet);
    const auto refresh = [=]()
    {
        Style::applyTheme(theme->currentIndex() == 1, density->currentData().toString(), scale->currentData().toInt(),
            QString(), accent->color(), motion->isChecked());
        auto *table = sheet->findChild<QTableWidget *>();
        table->ensurePolished();
        table->horizontalHeader()->ensurePolished();
        const int height = table->fontMetrics().height() + 16;
        table->verticalHeader()->setDefaultSectionSize(height);
        table->setFixedHeight(height * 3 + table->horizontalHeader()->sizeHint().height() + 2 * table->frameWidth());
    };
    QObject::connect(accent, &Style::AccentButton::colorChanged, sheet, refresh);
    QObject::connect(motion, &QCheckBox::toggled, sheet, refresh);
    QObject::connect(theme, &Style::Segments::currentIndexChanged, sheet, refresh);
    QObject::connect(density, &QComboBox::currentIndexChanged, sheet, refresh);
    QObject::connect(scale, &QComboBox::currentIndexChanged, sheet, refresh);
    refresh();
    window.resize(qBound(360, args.value("width").toInt(), 2400), 770);
    if (args.isSet("snapshot"))
    {
        window.setAttribute(Qt::WA_DontShowOnScreen);
    }
    else
    {
        sheet->findChild<QLineEdit *>("taskSearch")->setFocus();
    }
    window.show();
    if (args.isSet("snapshot"))
    {
        // 截取整个内容控件，保留滚动区下方的例子。
        for (int pass = 0; pass < 6; ++pass)
        {
            app.processEvents();
        }
        return sheet->grab().save(args.value("snapshot"), "PNG") ? 0 : 1;
    }
    return app.exec();
}
