#include "components/Feedback.h"
#include "components/Views.h"
#include "MainWindow.h"
#include "library/BatchDownloader.h"
#include "ArchiveDialog.h"
#include "GalleryView.h"
#include "Style.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <atomic>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QTableWidget>
#include <QUrl>
#include <QtConcurrentRun>

namespace
{
QStringList split(QString text)
{
    auto parts = text.replace("，", ",").split(',', Qt::SkipEmptyParts);
    for (auto &part : parts)
    {
        part = part.trimmed();
    }
    parts.removeAll(QString());
    parts.removeDuplicates();
    return parts;
}

QString summary(const Marks &marks)
{
    QStringList labels;
    if (marks.favorite)
    {
        labels << "本地星标";
    }
    if (marks.hidden)
    {
        labels << "隐藏";
    }
    if (marks.rating)
    {
        labels << QString("%1 星").arg(marks.rating);
    }
    if (!marks.tags.isEmpty())
    {
        labels << "标签 " + marks.tags.join("、");
    }
    if (!marks.categories.isEmpty())
    {
        labels << "分类 " + marks.categories.join("、");
    }
    if (!marks.color.isEmpty())
    {
        labels << marks.color;
    }
    if (!marks.note.isEmpty())
    {
        labels << "备注 " + marks.note;
    }
    return labels.isEmpty() ? QString("无标记") : labels.join(" · ");
}

bool editMarks(QWidget *parent, QList<Change> &changes)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("编辑本地整理");
    dialog.resize(500, 400);
    auto *form = new QFormLayout(&dialog);
    form->setContentsMargins(20, 20, 20, 20);
    form->addRow(Style::label(QString("已选 %1 件作品").arg(changes.size()), Style::Text::Heading));
    const bool single = changes.size() == 1;
    const auto initial = changes.first().original;
    const auto choice = [&](const QString &title, const QStringList &items, int selected)
    {
        auto *box = new QComboBox;
        box->addItem("不更改");
        box->addItems(items);
        box->setCurrentIndex(single ? selected + 1 : 0);
        form->addRow(title, box);
        return box;
    };
    auto *favorite = choice("本地星标", QStringList() << "未标星" << "已标星", initial.favorite);
    auto *hidden = choice("可见性", QStringList() << "正常显示" << "隐藏", initial.hidden);
    auto *rating = choice("评分", QStringList() << "清除评分" << "1 星" << "2 星" << "3 星" << "4 星" << "5 星", initial.rating);
    const QStringList colors =
    {
        "", "#E85656", "#EB9E38", "#2EA66A", "#3478F6", "#9363D6"
    };
    auto *color = choice("颜色", QStringList() << "无颜色" << "红" << "橙" << "绿" << "蓝" << "紫",
        int(colors.indexOf(initial.color)));
    const auto fields = [&](const QString &label, const QStringList &values, const QString &example)
    {
        auto *row = new QHBoxLayout;
        auto *box = new QComboBox;
        box->addItems(QStringList() << "添加" << "移除" << "替换");
        auto *input = new QLineEdit;
        input->setPlaceholderText(example);
        if (single)
        {
            input->setText(values.join(", "));
            box->setCurrentIndex(2);
        }
        row->addWidget(box);
        row->addWidget(input, 1);
        form->addRow(label, row);
        return std::make_pair(box, input);
    };
    auto tags = fields("自定义标签", initial.tags, "用逗号分隔");
    auto categories = fields("分类", initial.categories, "风景/海边, 壁纸");
    auto *notes = new QCheckBox("更新备注");
    auto *note = new QLineEdit;
    if (single)
    {
        note->setText(initial.note);
        notes->setChecked(true);
    }
    QObject::connect(note, &QLineEdit::textEdited, &dialog, [notes]()
    {
        notes->setChecked(true);
    });
    form->addRow(notes, note);
    auto *confirm = Style::button("预览更改", "", Style::Button::Primary);
    form->addRow(confirm);
    QObject::connect(confirm, &QPushButton::clicked, &dialog, &QDialog::accept);
    if (dialog.exec() != QDialog::Accepted)
    {
        return false;
    }
    const auto merge = [](QStringList &values, const auto &field)
    {
        auto additions = split(field.second->text());
        const auto mode = field.first->currentIndex();
        if (mode == 2)
        {
            values = additions;
        }
        else if (mode == 1)
        {
            for (const auto &value : additions)
            {
                values.removeAll(value);
            }
        }
        else
        {
            values += additions;
            values.removeDuplicates();
        }
    };
    for (auto &change : changes)
    {
        auto &marks = change.updated;
        if (favorite->currentIndex())
        {
            marks.favorite = favorite->currentIndex() == 2;
        }
        if (hidden->currentIndex())
        {
            marks.hidden = hidden->currentIndex() == 2;
        }
        if (rating->currentIndex())
        {
            marks.rating = rating->currentIndex() - 1;
        }
        if (color->currentIndex())
        {
            marks.color = colors[color->currentIndex() - 1];
        }
        if (notes->isChecked())
        {
            marks.note = note->text();
        }
        merge(marks.tags, tags);
        merge(marks.categories, categories);
    }
    return true;
}

QString copySelection(Library &library, const QList<Card> &cards, const QString &action)
{
    QStringList text;
    QList<QUrl> files;
    int skipped = 0;
    for (const auto &work : cards)
    {
        if (action == "复制文件")
        {
            for (const auto &file : library.locations(work.id))
            {
                if (file.available())
                {
                    files << QUrl::fromLocalFile(file.path());
                }
                else
                {
                    ++skipped;
                }
            }
        }
        else if (!work.pid.isEmpty())
        {
            text << (action == "复制 PID" ? work.pid : work.link());
        }
        else
        {
            ++skipped;
        }
    }
    if (!files.isEmpty())
    {
        auto *data = new QMimeData;
        data->setUrls(files);
        QApplication::clipboard()->setMimeData(data);
    }
    else if (!text.isEmpty())
    {
        QApplication::clipboard()->setText(text.join('\n'));
    }
    return QString("已复制 %1 项 · 跳过 %2 项").arg(files.size() + text.size()).arg(skipped);
}
}

QPushButton *MainWindow::makeOrganize()
{
    auto *button = Style::button("整理", "", Style::Button::Outline);
    button->setObjectName("organize");
    auto *menu = new QMenu(button);
    button->setMenu(menu);
    const auto add = [this](QMenu *owner, const QString &action)
    {
        owner->addAction(action, this, [this, action]()
        {
            command(action);
        });
    };
    add(menu, "全选");
    add(menu, "编辑标记与分类");
    add(menu, "切换本地星标");
    menu->addAction("查看本地星标", this, [this]()
    {
        chooseScope("all", "favorite:true");
    });
    auto *stars = menu->addMenu("评分");
    for (int n = 1; n <= 5; ++n)
    {
        add(stars, QString("%1 星").arg(n));
    }
    add(stars, "清除评分");
    add(menu, "隐藏作品");
    add(menu, "恢复显示");
    menu->addSeparator();
    add(menu, "复制 PID");
    add(menu, "复制链接");
    add(menu, "复制文件");
    menu->addSeparator();
    add(menu, "重命名");
    add(menu, "移动到目录");
    add(menu, "复制到目录");
    add(menu, "导出 JSON 清单");
    add(menu, "导出 PixivBatchDownloader 抓取结果");
    menu->addSeparator();
    add(menu, "撤销");
    return button;
}

void MainWindow::organize(const QString &action)
{
    const auto cards = gallery_->selection();
    if (action != "撤销" && cards.isEmpty())
    {
        progress_->setText("请先选择作品");
        return;
    }
    if (action == "导出 PixivBatchDownloader 抓取结果")
    {
        const auto target = QFileDialog::getSaveFileName(this, action, "result.json", "JSON (*.json)",
            nullptr, QFileDialog::DontConfirmOverwrite);
        if (!target.isEmpty())
        {
            progress_->setText(BatchDownloader::exportResults(cards, target));
        }
        return;
    }
    if (action == "复制 PID" || action == "复制链接" || action == "复制文件")
    {
        const auto result = copySelection(library_, cards, action);
        Style::notify(this, result);
        if (!archive_->busy())
        {
            progress_->setText(result);
        }
        return;
    }
    if (archive_->busy())
    {
        QMessageBox::information(this, "正在扫描", "请先暂停目录扫描，再执行整理。");
        return;
    }
    if (action == "撤销")
    {
        if (undo_.isEmpty())
        {
            progress_->setText("没有可撤销的更改");
            return;
        }
        review(action, undo_);
        return;
    }
    if (action == "重命名" || action == "移动到目录" || action == "复制到目录" || action == "导出 JSON 清单")
    {
        const auto op = action == "重命名" ? Operation::Rename : action == "移动到目录" ? Operation::Move :
            action == "复制到目录" ? Operation::Copy : Operation::Export;
        const QString argument = op == Operation::Rename
            ? QInputDialog::getText(this, action, "新文件名（保留扩展名）\n可用 {name}、{pid}、{page} 和序号 {n}",
                QLineEdit::Normal, "{pid}_p{page}")
            : QFileDialog::getExistingDirectory(this, op == Operation::Move ? "选择已登记根目录或其子目录" : action);
        if (!argument.isEmpty())
        {
            review(action, library_.plan(cards, op, argument));
        }
        return;
    }
    QList<Change> plans;
    for (const auto &card : cards)
    {
        Change item;
        item.work = card.id;
        item.label = card.name();
        item.references = card.files;
        item.original = item.updated = card.marks;
        if (action == "切换本地星标")
        {
            item.updated.favorite = !card.marks.favorite;
        }
        else if (action == "隐藏作品" || action == "恢复显示")
        {
            item.updated.hidden = action == "隐藏作品";
        }
        else if (action.endsWith(" 星") || action == "清除评分")
        {
            item.updated.rating = action.left(1).toInt();
        }
        plans << item;
    }
    const bool edit = action == "编辑标记与分类";
    if (edit && !editMarks(this, plans))
    {
        return;
    }
    plans.removeIf([](const Change &item)
    {
        return item.original.encode() == item.updated.encode();
    });
    if (plans.isEmpty())
    {
        progress_->setText("标记没有变化");
    }
    else if (cards.size() == 1 && !edit)
    {
        undo_ = QList<Change>() << library_.apply(plans.first());
        refreshGallery(cards.first().id);
        progress_->setText(action + " · 可撤销");
    }
    else
    {
        review(action, plans);
    }
}

void MainWindow::review(const QString &action, const QList<Change> &plans)
{
    if (plans.isEmpty())
    {
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(action + " · 操作预览");
    dialog.resize(910, 530);
    auto *column = new QVBoxLayout(&dialog);
    const auto count = int(plans.size());
    const bool marking = plans.first().operation == Operation::Mark;
    const bool reversing = action == "撤销";
    auto *heading = Style::label(QString("已固定 %1 项 · %2").arg(count).arg(action), Style::Text::Heading);
    column->addWidget(heading);
    auto *table = new QTableWidget(count, 4);
    table->setObjectName("preview");
    table->setHorizontalHeaderLabels(QStringList() << (marking ? "作品 / 原标记" : "原路径")
        << (marking ? "新标记" : "目标路径") << (marking ? "文件" : "同内容路径") << "状态");
    Style::setupPreview(*table, QAbstractItemView::ExtendedSelection);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->setColumnWidth(3, 210);
    int skipped = 0;
    for (int i = 0; i < count; ++i)
    {
        const auto &item = plans[i];
        const auto cell = [table, i](int col, const QString &text)
        {
            auto *value = new QTableWidgetItem(text);
            value->setToolTip(text);
            table->setItem(i, col, value);
        };
        cell(0, marking ? item.label + " · " + summary(item.original) : item.label);
        cell(1, marking ? summary(item.updated) : QDir::toNativeSeparators(item.target.path()));
        cell(2, QString::number(item.references));
        cell(3, item.issue.isEmpty() ? "待确认" : "跳过 · " + item.issue);
        skipped += !item.issue.isEmpty();
    }
    table->resizeRowsToContents();
    column->addWidget(table);
    auto *note = Style::label(QString("将执行 %1 项，跳过 %2 项。不会覆盖已有文件。").arg(count - skipped).arg(skipped), Style::Text::Note);
    column->addWidget(note);
    auto *buttons = new QHBoxLayout;
    auto *cancel = new QPushButton("取消");
    auto *confirm = Style::button("确认执行", "", Style::Button::Primary);
    confirm->setObjectName("applyChanges");
    confirm->setEnabled(skipped < count);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(confirm);
    column->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(confirm, &QPushButton::clicked, &dialog, &QDialog::accept);
    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }

    // 保持预览快照不变，按单项提交。关闭执行窗口只停止后续项目。
    dialog.setWindowTitle(action + " · 执行结果");
    confirm->hide();
    cancel->setText("停止后续项");
    QList<Change> undo;
    int done = 0;
    int failed = 0;
    int index = 0;
    QFutureWatcher<void> job;
    std::atomic_bool stop = false;
    connect(&job, &QFutureWatcher<void>::finished, &dialog, [&]()
    {
        cancel->setText("关闭");
    });
    note->setText(QString("正在执行 %1 项，跳过 %2 项。").arg(count - skipped).arg(skipped));
    job.setFuture(QtConcurrent::run([&]()
    {
        for (; index < count && !stop; ++index)
        {
            const auto &plan = plans[index];
            if (!plan.issue.isEmpty())
            {
                continue;
            }
            QString result;
            try
            {
                const auto reverse = library_.apply(plan);
                if (!reversing && plan.undoable())
                {
                    undo.prepend(reverse);
                }
                result = "成功";
                ++done;
            }
            catch (const std::exception &error)
            {
                result = "失败 · " + QString::fromUtf8(error.what());
                ++failed;
            }
            QMetaObject::invokeMethod(&dialog, [table, note, row = index, result, ok = done, bad = failed, skipped]()
            {
                table->item(row, 3)->setText(result);
                table->item(row, 3)->setToolTip(result);
                note->setText(QString("成功 %1 项 · 跳过 %2 项 · 失败 %3 项").arg(ok).arg(skipped).arg(bad));
            });
        }
    }));
    dialog.exec();
    stop = true;
    job.waitForFinished();
    if (reversing)
    {
        undo_ = plans.mid(index);
    }
    else if (!undo.isEmpty())
    {
        undo_ = undo;
    }
    refreshGallery(gallery_->selected());
    progress_->setText(QString("成功 %1 · 跳过 %2 · 失败 %3 · 未执行 %4")
        .arg(done).arg(skipped).arg(failed).arg(count - skipped - done - failed));
}
