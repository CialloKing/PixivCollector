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
#include <QTableWidget>

namespace
{
using namespace Style;

void addExamples(QVBoxLayout *page)
{
    auto *metrics = new QHBoxLayout;
    page->addLayout(metrics);
    metric(metrics, "图库作品", "1,284");
    metric(metrics, "关注画师", "86");
    metric(metrics, "归档空间", "12.6 GiB");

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
    tools->trailing->addWidget(add);
    tools->trailing->addWidget(retry);
    tools->trailing->addWidget(remove);
    tools->trailing->addWidget(info);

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

void addSettings(QVBoxLayout *page)
{
    auto *filter = new QLineEdit;
    setupSearch(*filter, "筛选设置，例如「瀑布流」");
    page->addWidget(filter);
    auto *group = new SettingsGroup("浏览与阅读");
    page->addWidget(group);
    auto *mode = new QComboBox;
    mode->addItems(QStringList() << "网格" << "瀑布流" << "画师");
    group->add("图库视图", mode);
    group->add("阅读模式", new Segments(QStringList() << "单页" << "双页" << "连续滚动"));
    auto *remember = new QCheckBox("继续上次阅读");
    remember->setChecked(true);
    group->add("打开作品", remember, "再次打开作品时，回到上次浏览的页面。");
    auto *empty = label("没有匹配的设置", Text::Muted);
    page->addWidget(empty);
    empty->hide();
    QObject::connect(filter, &QLineEdit::textChanged, group, [=](const QString &term)
    {
        empty->setVisible(!group->filter(term));
    });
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
    args.addOption(QCommandLineOption("width", "预览宽度", "px", "920"));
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
    header->trailing->addWidget(theme);
    header->trailing->addWidget(density);
    header->trailing->addWidget(scale);
    addExamples(page);
    addSettings(page);
    page->addStretch();
    window.setWidget(sheet);
    const auto refresh = [=]()
    {
        Style::applyTheme(theme->currentIndex() == 1, density->currentData().toString(), scale->currentData().toInt());
        auto *table = sheet->findChild<QTableWidget *>();
        table->ensurePolished();
        table->horizontalHeader()->ensurePolished();
        const int height = table->fontMetrics().height() + 16;
        table->verticalHeader()->setDefaultSectionSize(height);
        table->setFixedHeight(height * 3 + table->horizontalHeader()->sizeHint().height() + 2 * table->frameWidth());
    };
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
        app.processEvents();
        app.processEvents();
        return sheet->grab().save(args.value("snapshot"), "PNG") ? 0 : 1;
    }
    return app.exec();
}
