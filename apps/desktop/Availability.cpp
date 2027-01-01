#include "Review.h"
#include "PixivClient.h"
#include "Style.h"
#include "library/Availability.h"

#include <QComboBox>
#include <QDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace
{
QString timeText(qint64 value)
{
    return value ? QDateTime::fromMSecsSinceEpoch(value).toString("yyyy-MM-dd HH:mm:ss") : "—";
}
}

void Review::availability(QWidget *parent, Library &library, PixivClient &client, qint64 selected)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("失效作品 · 可用性检查");
    dialog.resize(990, 600);
    auto &db = library.database();
    auto *layout = new QVBoxLayout(&dialog);
    auto *filters = new QHBoxLayout;
    layout->addLayout(filters);
    auto *accounts = new QComboBox;
    for (const auto &a : library.accounts().list())
    {
        accounts->addItem(a.label(), a.uid);
        if (a.selected)
        {
            accounts->setCurrentIndex(accounts->count() - 1);
        }
    }
    auto *state = new QComboBox;
    state->addItems(QStringList() << "全部状态" << "尚未检查" << "正常" << "疑似删除" << "已删除"
        << "访问受限" << "画师不可用" << "登录失效" << "网络异常");
    auto *search = new QLineEdit;
    Style::setupSearch(*search, "按 PID 或证据筛选");
    filters->addWidget(accounts);
    filters->addWidget(state);
    filters->addWidget(search, 1);
    auto *list = new QTreeWidget;
    list->setRootIsDecorated(false);
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    list->setHeaderLabels(QStringList() << "PID" << "检查结果" << "检查时间" << "最后可用" << "证据");
    list->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    layout->addWidget(list, 1);
    auto *history = new QPlainTextEdit;
    history->setReadOnly(true);
    history->setMaximumHeight(105);
    history->setPlaceholderText("选择作品查看该账号的检查历史。检查不会移除文件或收藏。");
    layout->addWidget(history);
    const auto uid = [&]()
    {
        return accounts->currentData().toString();
    };
    const auto showHistory = [&]()
    {
        auto *row = list->currentItem();
        QStringList lines;
        if (row)
        {
            selected = row->data(0, Qt::UserRole).toLongLong();
            Query events(db, "SELECT checked,state,evidence FROM availability WHERE uid=? AND work_id=? ORDER BY id DESC",
                uid(), selected);
            while (events.next())
            {
                lines << timeText(events.number()) + "    " + events.text(1) + "    " + events.text(2);
            }
        }
        history->setPlainText(lines.join('\n'));
    };
    const auto filter = [&]()
    {
        for (int i = 0; i < list->topLevelItemCount(); ++i)
        {
            auto *row = list->topLevelItem(i);
            row->setHidden((state->currentIndex() && row->text(1) != state->currentText())
                || !(row->text(0) + " " + row->text(4)).contains(search->text().trimmed(), Qt::CaseInsensitive));
        }
    };
    const auto refresh = [&]()
    {
        list->clear();
        for (const auto &check : latestChecks(db, uid()))
        {
            auto *row = new QTreeWidgetItem(list, QStringList() << check.pid << check.state
                << timeText(check.checked) << timeText(check.lastGood) << check.evidence);
            row->setData(0, Qt::UserRole, check.work);
            if (selected == check.work)
            {
                list->setCurrentItem(row);
            }
        }
        filter();
    };
    QObject::connect(list, &QTreeWidget::currentItemChanged, &dialog, showHistory);
    QObject::connect(accounts, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(state, &QComboBox::currentIndexChanged, &dialog, filter);
    QObject::connect(search, &QLineEdit::textChanged, &dialog, filter);
    refresh();

    auto *actions = new QHBoxLayout;
    layout->addLayout(actions);
    auto *note = Style::label(uid().isEmpty() ? "请先添加 Pixiv 账号" : "可多选作品，按顺序核查", Style::Text::Note);
    actions->addWidget(note, 1);
    QStringList queue;
    QTimer timer;
    timer.setSingleShot(true);
    const auto next = [&]()
    {
        note->setText("检查 PID " + queue.first() + QString(" · 剩余 %1").arg(queue.size()));
        client.inspect(uid(), queue.takeFirst());
    };
    QObject::connect(&timer, &QTimer::timeout, &dialog, next);
    const auto collect = [&]()
    {
        QStringList ids;
        for (auto *row : list->selectedItems())
        {
            if (!row->isHidden())
            {
                ids << row->text(0);
            }
        }
        if (ids.isEmpty())
        {
            throw std::invalid_argument("请选择需要检查的作品。");
        }
        return ids;
    };
    auto *start = Style::action(actions, "检查 / 重试所选", [&]()
    {
        queue = collect();
        accounts->setEnabled(false);
        timer.start(0);
    });
    start->setEnabled(!uid().isEmpty());
    QObject::connect(start, &QPushButton::clicked, &dialog, [&]()
    {
        start->setEnabled(accounts->isEnabled() && !uid().isEmpty());
    });
    QObject::connect(&client, &PixivClient::inspected, &dialog,
        [&](const Request &request, const QJsonObject &data, int status)
    {
        try
        {
            recordCheck(db, request.session.uid, request.pid, status, data);
            if (status != 429 && status != 401 && !queue.isEmpty())
            {
                timer.start(1100);
                return;
            }
            note->setText("最后检查 PID " + request.pid + (queue.isEmpty() ? "" : " · 已停止后续请求"));
            refresh();
        }
        catch (const std::exception &e)
        {
            note->setText(QString::fromUtf8(e.what()));
        }
        accounts->setEnabled(true);
        start->setEnabled(true);
    });
    Style::action(actions, "查找第三方备份", [&]()
    {
        backups(&dialog, library, collect());
    });
    Style::action(actions, "关闭", [&]()
    {
        dialog.reject();
    });
    dialog.exec();
    client.stopInspection();
}
