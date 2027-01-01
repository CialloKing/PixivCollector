#include "MainWindow.h"
#include "GalleryView.h"
#include "Inspector.h"
#include "Style.h"
#include "library/Search.h"

#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace
{
QString condition(const QString &field, const QString &value)
{
    Rule rule;
    rule.field = field;
    rule.value = value;
    return Search::expression(QList<Rule>() << rule);
}

const QStringList modes =
{
    "瀑布流", "等高排列", "方形网格", "详细列表", "时间轴", "画师分组"
};

const QStringList orders =
{
    "最近添加", "最早添加", "评分从高到低", "标题"
};
}

void MainWindow::chooseScope(const QString &scope, const QString &expression)
{
    scope_ = scope;
    findChild<QPushButton *>(scope)->setChecked(true);
    query_->setText(expression);
    refreshGallery();
}

void MainWindow::refreshGallery(qint64 select)
{
    try
    {
        const auto text = query_->text().trimmed();
        const Search search(text);
        auto &db = library_.database();
        Query version(db, "PRAGMA data_version");
        version.next();
        const auto revision = version.number();
        version.next();
        QList<qint64> offline;
        for (const auto &root : library_.roots())
        {
            if (!root.online)
            {
                offline.append(root.id);
            }
        }
        // data_version 只反映其他连接的提交，本连接的整理操作另看 total_changes。
        if (changes_ != sqlite3_total_changes64(db.handle()) || dataVersion_ != revision || offline_ != offline)
        {
            catalog_ = library_.gallery();
            pidIndex_.clear();
            for (qsizetype i = 0; i < catalog_.cards.size(); ++i)
            {
                const auto &pid = catalog_.cards.at(i).pid;
                if (!pid.isEmpty())
                {
                    pidIndex_.insert(pid, i);
                }
            }
            changes_ = sqlite3_total_changes64(db.handle());
            dataVersion_ = revision;
            offline_ = offline;
        }
        const bool empty = catalog_.cards.isEmpty() && scope_ == "all" && text.isEmpty();
        Gallery result;
        result.shared = catalog_.shared;
        const auto include = [&](const Card &card)
        {
            if (card.marks.hidden == (scope_ == "hidden") && (scope_ != "heart" || card.marks.favorite)
                && (scope_ != "pending" || card.pending) && search.matches(card))
            {
                result.cards.append(card);
            }
        };
        const auto pid = search.exactPid();
        if (text.isEmpty() && scope_ == "all" && order_ == 0
            && std::none_of(catalog_.cards.cbegin(), catalog_.cards.cend(), [](const Card &card)
            {
                return card.marks.hidden;
            }))
        {
            result = catalog_;
        }
        else if (!pid.isEmpty())
        {
            const auto found = pidIndex_.constFind(pid);
            if (found != pidIndex_.cend())
            {
                include(catalog_.cards.at(*found));
            }
        }
        else
        {
            for (const auto &card : std::as_const(catalog_.cards))
            {
                include(card);
            }
        }
        result.recount();
        const auto less = [&](const Card &a, const Card &b)
        {
            if ((a.pid == text) != (b.pid == text) && !text.isEmpty())
            {
                return a.pid == text;
            }
            if (order_ == 2 && a.marks.rating != b.marks.rating)
            {
                return a.marks.rating > b.marks.rating;
            }
            if (order_ == 3 && a.name() != b.name())
            {
                return a.name() < b.name();
            }
            const auto left = std::tie(a.added, a.id);
            const auto right = std::tie(b.added, b.id);
            return order_ == 1 ? left < right : left > right;
        };
        // 默认顺序已由数据库保证，普通关键词仅需把同号作品提到最前。
        if (order_ != 0)
        {
            std::sort(result.cards.begin(), result.cards.end(), less);
        }
        else if (pidIndex_.contains(text))
        {
            const auto match = std::find_if(result.cards.cbegin(), result.cards.cend(), [&](const Card &card)
            {
                return card.pid == text;
            });
            if (match != result.cards.cend())
            {
                result.cards.move(match - result.cards.cbegin(), 0);
            }
        }
        hint_->hide();
        const auto count = result.cards.size();
        title_->setText(findChild<QPushButton *>(scope_)->text());
        stats_->setText(QString("%1 件作品    ·    %2 个文件    ·    %3")
            .arg(count).arg(result.files).arg(QLocale().formattedDataSize(result.bytes)));
        stack_->setCurrentIndex(count ? 1 : empty ? 0 : 2);
        gallery_->setCards(std::move(result.cards), select, mode_);
    }
    catch (const std::exception &e)
    {
        hint_->setText(QString::fromUtf8(e.what()));
        hint_->show();
    }
}

void MainWindow::buildTools(QHBoxLayout *row)
{
    tools_ = new QWidget;
    auto *tools = new QHBoxLayout(tools_);
    tools->setContentsMargins(0, 0, 0, 0);
    auto *order = Style::button("排序", "sort", "flat");
    auto *sort = new QMenu(order);
    order->setMenu(sort);
    auto *view = Style::button("视图", "grid", "flat");
    auto *layouts = new QMenu(view);
    view->setMenu(layouts);
    const auto choices = [this](QMenu *menu, const QStringList &names, int &selected)
    {
        for (int i = 0; i < names.size(); ++i)
        {
            auto *action = menu->addAction(names[i]);
            action->setCheckable(true);
            connect(menu, &QMenu::aboutToShow, action, [action, &selected, i]()
            {
                action->setChecked(i == selected);
            });
            connect(action, &QAction::triggered, this, [this, &selected, i]()
            {
                selected = i;
                refreshGallery(gallery_->selected());
            });
        }
    };
    choices(sort, orders, order_);
    choices(layouts, modes, mode_);
    tools->addWidget(order);
    tools->addWidget(view);
    row->addWidget(tools_);
    auto *filters = Style::button("筛选", "filter", "icon");
    auto *menu = new QMenu(filters);
    menu->addAction("编辑条件…", this, &MainWindow::editRules);
    menu->addAction("智能分类…", this, &MainWindow::showCollections);
    menu->addAction("清除条件", this, [this]()
    {
        chooseScope("all");
    });
    menu->addSeparator();
    sort->setTitle("排序");
    layouts->setTitle("视图");
    menu->addMenu(sort);
    menu->addMenu(layouts);
    filters->setMenu(menu);
    row->addWidget(filters);
}

void MainWindow::editRules()
{
    QDialog dialog(this);
    dialog.setWindowTitle("筛选作品");
    dialog.resize(570, 500);
    auto *column = new QVBoxLayout(&dialog);
    auto *input = new QLineEdit(query_->text());
    input->setPlaceholderText("例如 (tag:海 OR tag:湖) -tag:人物 rating:>=4");
    column->addWidget(input);
    auto *table = new QTableWidget(0, 2);
    table->setHorizontalHeaderLabels(QStringList() << "条件或逻辑" << "值");
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    column->addWidget(table);
    auto *status = Style::label("相邻条件表示同时满足。数字可填 >=4，日期可填 2025..2026。", "note");
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    column->addWidget(status);
    const auto insert = [&](int row, const Rule &rule)
    {
        table->insertRow(row);
        auto *box = new QComboBox;
        const QStringList operators =
        {
            "AND", "OR", "NOT", "(", ")"
        };
        for (const auto &op : operators)
        {
            box->addItem(op, op);
        }
        const auto &fields = Search::fields();
        for (auto i = fields.cbegin(); i != fields.cend(); ++i)
        {
            box->addItem(i.value(), i.key());
        }
        auto *value = new QLineEdit(rule.value);
        const auto update = [box, value]()
        {
            value->setEnabled(Search::fields().contains(box->currentData().toString()));
        };
        connect(box, &QComboBox::currentIndexChanged, &dialog, update);
        box->setCurrentIndex(box->findData(rule.field.isEmpty() ? "text" : rule.field));
        update();
        table->setCellWidget(row, 0, box);
        table->setCellWidget(row, 1, value);
        table->setRowHeight(row, box->sizeHint().height() + 4);
    };
    const auto parse = [&]()
    {
        try
        {
            const Search search(input->text());
            table->setRowCount(0);
            for (const auto &rule : search.rules())
            {
                insert(table->rowCount(), rule);
            }
            if (!table->rowCount())
            {
                insert(0, Rule());
            }
            input->setModified(false);
            return true;
        }
        catch (const std::exception &e)
        {
            // 解析失败时不能把上次载入的表格当成当前输入提交。
            input->setModified(true);
            status->setText(QString::fromUtf8(e.what()));
            return false;
        }
    };
    parse();
    auto *row = new QHBoxLayout;
    auto *convert = new QPushButton("从文本载入");
    auto *add = new QPushButton("添加行");
    auto *remove = new QPushButton("删除行");
    auto *apply = Style::button("应用筛选", "", "primary");
    row->addWidget(convert);
    row->addWidget(add);
    row->addWidget(remove);
    row->addStretch();
    row->addWidget(apply);
    column->addLayout(row);
    connect(convert, &QPushButton::clicked, &dialog, parse);
    connect(add, &QPushButton::clicked, &dialog, [&]()
    {
        int at = table->currentRow() < 0 ? table->rowCount() : table->currentRow() + 1;
        insert(at, Rule());
        table->setCurrentCell(at, 0);
    });
    connect(remove, &QPushButton::clicked, &dialog, [table]()
    {
        table->removeRow(table->currentRow());
    });
    connect(apply, &QPushButton::clicked, &dialog, [&]()
    {
        try
        {
            QList<Rule> rules;
            for (int i = 0; i < table->rowCount(); ++i)
            {
                Rule rule;
                rule.field = qobject_cast<QComboBox *>(table->cellWidget(i, 0))->currentData().toString();
                rule.value = qobject_cast<QLineEdit *>(table->cellWidget(i, 1))->text();
                rules << rule;
            }
            if (rules.size() == 1 && rules.first().field == "text" && rules.first().value.isEmpty())
            {
                rules.clear();
            }
            const auto expression = input->isModified() ? input->text() : Search::expression(rules);
            const Search check(expression);
            query_->setText(expression);
            dialog.accept();
            refreshGallery();
        }
        catch (const std::exception &e)
        {
            status->setText(QString::fromUtf8(e.what()));
        }
    });
    dialog.exec();
}

void MainWindow::showCollections()
{
    QDialog dialog(this);
    dialog.setWindowTitle("智能分类");
    dialog.resize(490, 400);
    auto *layout = new QVBoxLayout(&dialog);
    auto *list = new QListWidget;
    auto *name = new QLineEdit;
    auto *expression = new QLineEdit(query_->text());
    name->setPlaceholderText("分类名称");
    expression->setPlaceholderText("动态查询，例如 tag:猫 rating:>=4");
    auto *row = new QHBoxLayout;
    auto *save = new QPushButton("保存条件");
    auto *remove = new QPushButton("删除分类");
    auto *open = Style::button("查看结果", "", "primary");
    row->addWidget(save);
    row->addWidget(remove);
    row->addStretch();
    row->addWidget(open);
    layout->addWidget(list);
    layout->addWidget(name);
    layout->addWidget(expression);
    layout->addLayout(row);
    auto saved = library_.collections();
    list->addItems(saved.keys());
    connect(list, &QListWidget::currentTextChanged, &dialog, [&](const QString &key)
    {
        name->setText(key);
        expression->setText(saved.value(key));
    });
    connect(save, &QPushButton::clicked, &dialog, [&]()
    {
        try
        {
            const auto key = name->text().trimmed();
            if (saved.contains(key) && saved.value(key) != expression->text()
                && QMessageBox::question(&dialog, "更新分类", "替换已保存的查询条件？") != QMessageBox::Yes)
            {
                return;
            }
            library_.saveCollection(key, expression->text());
            saved = library_.collections();
            list->clear();
            list->addItems(saved.keys());
            list->setCurrentRow(int(saved.keys().indexOf(key)));
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(&dialog, "无法保存", QString::fromUtf8(e.what()));
        }
    });
    connect(remove, &QPushButton::clicked, &dialog, [&]()
    {
        if (list->currentItem() && QMessageBox::question(&dialog, "删除智能分类", "只删除当前分类条件，保留全部作品。") == QMessageBox::Yes)
        {
            try
            {
                const auto key = list->currentItem()->text();
                library_.removeCollection(key);
                saved.remove(key);
                delete list->takeItem(list->currentRow());
            }
            catch (const std::exception &e)
            {
                QMessageBox::warning(&dialog, "无法删除", QString::fromUtf8(e.what()));
            }
        }
    });
    connect(open, &QPushButton::clicked, &dialog, &QDialog::accept);
    connect(list, &QListWidget::itemDoubleClicked, &dialog, &QDialog::accept);
    if (dialog.exec() == QDialog::Accepted)
    {
        chooseScope("all", expression->text());
    }
}

void MainWindow::browseCategory()
{
    QSet<QString> categories;
    const auto gallery = library_.gallery();
    for (const auto &card : gallery.cards)
    {
        for (const auto &path : card.marks.categories)
        {
            QString current;
            for (const auto &segment : path.split('/'))
            {
                current += (current.isEmpty() ? QString() : "/") + segment;
                categories.insert(current);
            }
        }
    }
    if (categories.isEmpty())
    {
        QMessageBox::information(this, "分类", "先选中作品，通过「整理」添加分类。用 / 分隔多级分类。");
        return;
    }
    auto names = categories.values();
    names.sort();
    const auto name = QInputDialog::getItem(this, "分类", "选择分类（包含子分类）", names, 0, false);
    if (!name.isEmpty())
    {
        chooseScope("all", condition("category", name));
    }
}

void MainWindow::showTags()
{
    QDialog dialog(this);
    dialog.setWindowTitle("原始标签与本地词典");
    dialog.resize(510, 460);
    auto *column = new QVBoxLayout(&dialog);
    auto *list = new QListWidget;
    column->addWidget(list);
    QMap<QString, int> counts;
    const auto gallery = library_.gallery();
    for (const auto &card : gallery.cards)
    {
        for (const auto &tag : card.tags)
        {
            ++counts[tag];
        }
    }
    const auto dictionary = library_.dictionary();
    for (const auto &tag : dictionary.keys())
    {
        if (!counts.contains(tag))
        {
            counts.insert(tag, 0);
        }
    }
    for (auto it = counts.cbegin(); it != counts.cend(); ++it)
    {
        auto *item = new QListWidgetItem(it.key() + "    " + dictionary.value(it.key()).translation
            + QString("    ·    %1 件").arg(it.value()), list);
        item->setData(Qt::UserRole, it.key());
    }
    auto *form = new QFormLayout;
    auto *original = new QLineEdit;
    auto *translation = new QLineEdit;
    auto *aliases = new QLineEdit;
    aliases->setPlaceholderText("以逗号分隔，保留原标签");
    form->addRow("原始标签", original);
    form->addRow("本地翻译", translation);
    form->addRow("合并别名", aliases);
    column->addLayout(form);
    auto *actions = new QHBoxLayout;
    auto *find = new QPushButton("查找此标签");
    auto *save = new QPushButton("保存词条");
    actions->addWidget(find);
    actions->addWidget(save);
    column->addLayout(actions);
    connect(list, &QListWidget::currentItemChanged, &dialog, [&](QListWidgetItem *item)
    {
        if (item)
        {
            original->setText(item->data(Qt::UserRole).toString());
        }
    });
    connect(original, &QLineEdit::textChanged, &dialog, [&](const QString &name)
    {
        auto entry = dictionary.value(name);
        translation->setText(entry.translation);
        aliases->setText(entry.aliases.join(", "));
    });
    connect(save, &QPushButton::clicked, &dialog, [&]()
    {
        try
        {
            TagEntry entry;
            entry.translation = translation->text();
            entry.aliases = aliases->text().replace("，", ",").split(',', Qt::SkipEmptyParts);
            library_.defineTag(original->text(), entry);
            dialog.accept();
            refreshGallery(gallery_->selected());
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(&dialog, "无法保存词条", QString::fromUtf8(e.what()));
        }
    });
    connect(find, &QPushButton::clicked, &dialog, [&]()
    {
        if (!original->text().isEmpty())
        {
            dialog.accept();
            chooseScope("all", condition("tag", original->text()));
        }
    });
    dialog.exec();
}
