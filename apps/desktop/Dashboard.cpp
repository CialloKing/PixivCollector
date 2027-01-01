#include "components/Layouts.h"
#include "components/Views.h"
#include "MainWindow.h"
#include "ArchiveDialog.h"
#include "GalleryView.h"
#include "Style.h"
#include "library/Statistics.h"

#include <QComboBox>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRandomGenerator>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace
{
QString sizeText(qint64 bytes)
{
    return QLocale().formattedDataSize(bytes);
}

QTreeWidget *table(QVBoxLayout *layout, const QStringList &columns)
{
    auto *view = new QTreeWidget;
    Style::setupRows(*view, columns);
    view->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    layout->addWidget(view, 1);
    return view;
}
}

void MainWindow::dashboard()
{
    QDialog dialog(this);
    dialog.setObjectName("dashboard");
    dialog.setWindowTitle("首页 · 图库概览");
    dialog.resize(890, 560);
    auto *column = new QVBoxLayout(&dialog);
    auto *top = new QHBoxLayout;
    column->addLayout(top);
    auto *summary = Style::label("", Style::Text::Heading);
    summary->setObjectName("totals");
    top->addWidget(summary, 1);
    auto *tabs = new QTabWidget;
    column->addWidget(tabs, 1);
    const auto page = [tabs](const QString &title)
    {
        auto *widget = new QWidget;
        tabs->addTab(widget, title);
        return new QVBoxLayout(widget);
    };
    Statistics totals;
    qint64 selected = 0;
    QString action;
    auto *activity = page("最近活动");
    auto *lists = new QHBoxLayout;
    activity->addLayout(lists, 1);
    const auto recentList = [&](const QString &title)
    {
        auto *group = Style::card(lists, title);
        auto *list = new QListWidget;
        group->addWidget(list);
        connect(list, &QListWidget::itemActivated, &dialog, [&](QListWidgetItem *item)
        {
            selected = item->data(Qt::UserRole).toLongLong();
            dialog.accept();
        });
        return list;
    };
    auto *recent = recentList("最近添加");
    auto *visited = recentList("最近浏览");
    visited->setObjectName("recentVisits");
    auto *links = new QHBoxLayout;
    activity->addLayout(links);
    const auto link = [&](QHBoxLayout *row, const QString &text, const QString &name)
    {
        Style::action(row, text, [&, name]()
        {
            action = name;
            dialog.accept();
        });
    };
    link(links, "添加时间轴", "clock");
    auto *random = Style::action(links, "随机阅读", [&]()
    {
        selected = totals.readable.at(QRandomGenerator::global()->bounded(int(totals.readable.size()))).first;
        dialog.accept();
    });
    links->addStretch();
    auto *distribution = page("趋势与分布");
    auto *field = new QComboBox;
    field->addItems(QStringList() << "每日新增" << "每月新增" << "每年新增" << "画师" << "标签"
        << "文件格式" << "分辨率" << "宽高比" << "磁盘占用");
    distribution->addWidget(field);
    auto *ranking = table(distribution, QStringList() << "项目" << "数量" << "相对最高值");
    auto *space = Style::label("", Style::Text::Note);
    distribution->addWidget(space);
    const auto rank = [&]()
    {
        const Statistics::Counts *groups[] =
        {
            &totals.days, &totals.months, &totals.years, &totals.artists, &totals.tags,
            &totals.formats, &totals.sizes, &totals.ratios, &totals.volumes
        };
        const auto index = field->currentIndex();
        const auto &counts = *groups[index];
        auto keys = counts.keys();
        std::stable_sort(keys.begin(), keys.end(), [&](const QString &a, const QString &b)
        {
            return index < 3 ? a > b : counts.value(a) > counts.value(b);
        });
        ranking->clear();
        const auto highest = counts.isEmpty() ? 0 : *std::max_element(counts.begin(), counts.end());
        for (const auto &key : std::as_const(keys))
        {
            const auto n = counts.value(key);
            auto *row = new QTreeWidgetItem(ranking);
            row->setText(0, key);
            row->setText(1, index == 8 ? sizeText(n) : QString::number(n));
            row->setText(2, QString(highest ? qMax(1, qRound(32.0 * n / highest)) : 0, QChar(0x2588)));
            row->setForeground(2, dialog.palette().highlight());
        }
    };
    connect(field, &QComboBox::currentIndexChanged, &dialog, rank);

    auto *health = page("归档健康");
    auto *kind = new QComboBox;
    health->addWidget(kind);
    auto *issues = table(health, QStringList() << "状态" << "项目" << "依据");
    connect(kind, &QComboBox::currentIndexChanged, &dialog, [&]()
    {
        for (int i = 0; i < issues->topLevelItemCount(); ++i)
        {
            auto *row = issues->topLevelItem(i);
            row->setHidden(kind->currentIndex() > 0 && row->text(0) != kind->currentData().toString());
        }
    });
    auto *actions = new QHBoxLayout;
    health->addLayout(actions);
    link(actions, "巡检明细", "verify");
    link(actions, "待识别", "pending");
    link(actions, "失效作品", "alert");
    link(actions, "副本审核", "copies");
    actions->addStretch();
    auto *tasks = page("下载任务");
    auto *metrics = new QHBoxLayout;
    tasks->addLayout(metrics);
    auto *success = Style::metric(metrics, "页面成功率");
    auto *received = Style::metric(metrics, "已接收");
    auto *failed = Style::metric(metrics, "异常页数");
    auto *runs = table(tasks, QStringList() << "编号" << "入口" << "状态" << "已处理 / 总页数" << "成功" << "异常" << "接收流量");
    tasks->addWidget(Style::label("成功计入已归档与复用页，异常计入失败与档案待修复页。流量累计已结束的传输尝试。", Style::Text::Note));
    auto *manage = new QHBoxLayout;
    tasks->addLayout(manage);
    link(manage, "打开下载管理", "download");
    manage->addStretch();
    const auto refresh = [&]()
    {
        // 复用未筛选的全库卡片，浏览历史、健康状态和下载计数仍从数据库实时读取。
        totals = statistics(library_, index_.catalog());
        summary->setText(QString("%1 件作品    %2 页    %3 位画师    %4 个文件    %5")
            .arg(totals.works).arg(totals.pages).arg(totals.artists.size()).arg(totals.files).arg(sizeText(totals.bytes)));
        space->setText("独立重复副本占用 " + sizeText(totals.redundant) + "。按索引字节数统计，离线卷沿用上次记录。");
        const auto fill = [](QListWidget *list, const auto &entries)
        {
            list->clear();
            for (const auto &[id, name] : entries)
            {
                auto *item = new QListWidgetItem(name, list);
                item->setData(Qt::UserRole, id);
            }
        };
        fill(recent, totals.recent);
        fill(visited, totals.viewed);
        random->setEnabled(!totals.readable.isEmpty());
        rank();
        issues->clear();
        kind->clear();
        kind->addItem(QString("全部待核实 · %1").arg(totals.issues.size()));
        for (auto it = totals.health.begin(); it != totals.health.end(); ++it)
        {
            kind->addItem(it.key() + " · " + QString::number(it.value()), it.key());
        }
        for (const auto &issue : std::as_const(totals.issues))
        {
            auto *row = new QTreeWidgetItem(issues, QStringList() << issue.kind << issue.subject << issue.detail);
            row->setToolTip(2, issue.detail);
        }
        const auto total = totals.successful + totals.failed;
        const auto rate = total ? QString::number(100.0 * totals.successful / total, 'f', 1) + "%" : "暂无结果";
        success->setText(rate);
        received->setText(sizeText(totals.received));
        failed->setText(QString::number(totals.failed));
        runs->clear();
        Query query(library_.database(), R"(
            SELECT r.id,r.entry,CASE WHEN r.paused THEN '暂停' WHEN r.phase='done' THEN '已结束'
                WHEN r.phase='preview' THEN '待确认' WHEN r.phase='cancelled' THEN '已取消'
                WHEN r.phase='discover' THEN '发现中' ELSE '队列中' END,
                sum(p.state IN ('stored','reused','failed','repair','archived','skipped')),count(p.id),
                sum(p.state IN ('stored','reused')),sum(p.state IN ('failed','repair')),sum(p.received)
            FROM task_run r LEFT JOIN task_page p ON p.run=r.id GROUP BY r.id ORDER BY r.id DESC)");
        while (query.next())
        {
            new QTreeWidgetItem(runs, QStringList() << query.text() << query.text(1) << query.text(2)
                << QString("%1 / %2").arg(query.number(3)).arg(query.number(4))
                << QString::number(query.number(5)) << QString::number(query.number(6)) << sizeText(query.number(7)));
        }
        tabs->setTabText(2, QString("归档健康 · %1").arg(totals.issues.size()));
        tabs->setTabText(3, QString("下载任务 · %1").arg(runs->topLevelItemCount()));
    };
    Style::action(top, "重算统计", refresh)->setObjectName("recount");
    try
    {
        refresh();
        dialog.exec();
    }
    catch (const std::exception &e)
    {
        QMessageBox::warning(this, "无法读取统计", QString::fromUtf8(e.what()));
        return;
    }
    if (selected)
    {
        scope_ = "all";
        findChild<QPushButton *>("all")->setChecked(true);
        query_->clear();
        refreshGallery(selected);
        if (gallery_->selected() == selected)
        {
            openReader(false);
        }
    }
    else if (action == "verify")
    {
        archive_->showInspections();
    }
    else if (!action.isEmpty())
    {
        findChild<QPushButton *>(action)->click();
    }
}
