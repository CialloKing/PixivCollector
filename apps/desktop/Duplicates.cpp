#include "MainWindow.h"
#include "ArchiveDialog.h"
#include "GalleryView.h"
#include "Review.h"
#include "Style.h"

#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace
{
void exclusions(QWidget *parent, Database &db)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("下载排除规则");
    dialog.resize(570, 400);
    auto *column = new QVBoxLayout(&dialog);
    column->addWidget(Style::label("所有账号共用。撤销后，下次新建或重跑任务时重新判断。", Style::Text::Note));
    QTreeWidget list;
    list.setObjectName("exclusions");
    list.setRootIsDecorated(false);
    list.setHeaderLabels(QStringList() << "范围" << "PID / 画师 UID" << "页号");
    list.setColumnWidth(1, 200);
    column->addWidget(&list);
    Query rules(db, "SELECT kind,value,page FROM exclusion ORDER BY kind,value,page");
    while (rules.next())
    {
        auto *item = new QTreeWidgetItem(&list, QStringList() << rules.text() << rules.text(1)
            << (rules.number(2) < 0 ? "全部" : rules.text(2)));
        item->setData(2, Qt::UserRole, rules.number(2));
    }
    auto *buttons = new QHBoxLayout;
    column->addLayout(buttons);
    Style::action(buttons, "撤销所选规则", [&]()
    {
        auto *item = list.currentItem();
        if (item && QMessageBox::question(&dialog, "撤销排除", "允许后续任务重新匹配所选范围？",
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
        {
            Query(db, "DELETE FROM exclusion WHERE kind=? AND value=? AND page=?",
                item->text(0), item->text(1), item->data(2, Qt::UserRole).toLongLong()).next();
            delete item;
        }
    });
    buttons->addStretch();
    Style::action(buttons, "关闭", [&]()
    {
        dialog.accept();
    });
    dialog.exec();
}

QString relation(const Copy &copy, const Reference &ref, bool linked)
{
    if (copy.file.status != "ok")
    {
        return copy.file.status == "trashed" ? "已回收" : "未核实";
    }
    if (!ref.active)
    {
        return "已移出";
    }
    if (copy.activeCount() > 1)
    {
        return "共享引用";
    }
    return linked ? "硬链接" : "已关联";
}
}

void MainWindow::showCopies(qint64 file, qint64 work, int page)
{
    if (archive_->busy())
    {
        QMessageBox::information(this, "正在扫描", "请先暂停扫描，再管理副本。");
        return;
    }
    try
    {
        auto &db = library_.database();
        QDialog dialog(this);
        dialog.setWindowTitle("重复图片与文件管理");
        dialog.setObjectName("duplicates");
        dialog.resize(980, 560);
        auto *column = new QVBoxLayout(&dialog);
        column->setContentsMargins(20, 16, 20, 16);
        column->setSpacing(12);
        auto *header = new QHBoxLayout;
        column->addLayout(header);
        header->addWidget(Style::label("完全相同的文件", Style::Text::Heading));
        header->addStretch();
        Style::action(header, "排除规则", [&]()
        {
            exclusions(&dialog, db);
        });
        auto *bar = new QHBoxLayout;
        column->addLayout(bar);
        QComboBox groups;
        groups.setObjectName("copyGroups");
        groups.setMinimumContentsLength(14);
        groups.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        bar->addWidget(&groups, 1);
        auto *summary = Style::label("", Style::Text::Muted);
        bar->addWidget(summary);
        auto *digest = Style::label("", Style::Text::Note);
        digest->setTextInteractionFlags(Qt::TextSelectableByMouse);
        digest->setWordWrap(true);
        column->addWidget(digest);
        QTreeWidget table;
        table.setObjectName("copyList");
        table.setRootIsDecorated(false);
        table.setHeaderLabels(QStringList() << "作品与页码" << "状态" << "来源" << "文件路径");
        table.setColumnWidth(0, 185);
        table.setColumnWidth(1, 112);
        table.setColumnWidth(2, 126);
        table.setTextElideMode(Qt::ElideMiddle);
        column->addWidget(&table, 1);
        auto *hint = Style::label("原有副本默认全部保留。选择一条关联后预览操作，统一引用不会清理磁盘文件。", Style::Text::Note);
        hint->setWordWrap(true);
        column->addWidget(hint);
        auto *row = new QHBoxLayout;
        column->addLayout(row);
        QComboBox actions, keep;
        actions.setObjectName("copyActions");
        keep.setObjectName("keepPath");
        keep.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        auto *caption = Style::label("保留路径", Style::Text::Muted);
        row->addWidget(&actions);
        row->addWidget(caption);
        row->addWidget(&keep, 1);
        row->addStretch();
        QList<Copy> group;
        const auto current = [&]()
        {
            return static_cast<CopyAction>(actions.currentData().toInt());
        };
        const auto selected = [&](int role)
        {
            return table.currentItem() ? table.currentItem()->data(0, role).toInt() : -1;
        };
        auto *locate = Style::action(row, "定位文件", [&]()
        {
            Style::locate(&dialog, group.at(selected(Qt::UserRole)).file);
        });
        auto *preview = Style::button("预览操作", "", Style::Button::Primary);
        preview->setObjectName("previewCopy");
        row->addWidget(preview);
        const auto update = [&]()
        {
            const bool pair = actions.count() && (current() == CopyAction::Unify || current() == CopyAction::Link);
            caption->setVisible(pair);
            keep.setVisible(pair);
            preview->setEnabled(actions.count() && (!pair || keep.count()));
            locate->setEnabled(table.currentItem());
        };
        connect(&actions, &QComboBox::currentIndexChanged, &dialog, update);
        connect(&table, &QTreeWidget::currentItemChanged, &dialog, [&]()
        {
            actions.clear();
            keep.clear();
            const int index = selected(Qt::UserRole);
            if (index >= 0)
            {
                const auto &copy = group.at(index);
                const auto &ref = copy.refs.at(selected(Qt::UserRole + 1));
                for (int i = 0; i < group.size(); ++i)
                {
                    const auto &other = group.at(i);
                    if (i != index && other.activeCount() && other.file.status == "ok")
                    {
                        keep.addItem(QDir::toNativeSeparators(other.file.path()), i);
                    }
                }
                const auto add = [&](CopyAction action)
                {
                    actions.addItem(actionName(action), int(action));
                };
                if (ref.active && keep.count())
                {
                    add(CopyAction::Unify);
                    add(CopyAction::Link);
                }
                if (copy.file.status == "ok")
                {
                    add(ref.active ? CopyAction::Remove : CopyAction::Restore);
                    if (ref.active || !copy.activeCount())
                    {
                        add(CopyAction::Trash);
                        if (!ref.pid.isEmpty() && ref.page >= 0)
                        {
                            add(CopyAction::Ignore);
                        }
                    }
                }
                if (ref.active && !ref.pid.isEmpty())
                {
                    add(CopyAction::BlockWork);
                }
                if (ref.active && !ref.artistId.isEmpty())
                {
                    add(CopyAction::BlockArtist);
                }
            }
            update();
        });
        const auto display = [&]()
        {
            table.clear();
            group = copies(db, groups.currentData().toLongLong());
            QTreeWidgetItem *focus = nullptr;
            QHash<QString, int> identities;
            QSet<qint64> available;
            for (const auto &copy : std::as_const(group))
            {
                if (copy.file.available())
                {
                    ++identities[copy.file.stamp];
                    available.insert(copy.file.id);
                }
            }
            for (int i = 0; i < group.size(); ++i)
            {
                const auto &copy = group.at(i);
                const auto path = QDir::toNativeSeparators(copy.file.path());
                for (int j = 0; j < copy.refs.size(); ++j)
                {
                    const auto &ref = copy.refs.at(j);
                    const auto state = copy.file.status == "ok" && !available.contains(copy.file.id)
                        ? "未核实" : relation(copy, ref, identities.value(copy.file.stamp) > 1);
                    auto *item = new QTreeWidgetItem(&table, QStringList() << Review::describe(ref) << state
                        << (ref.source.isEmpty() ? "本地导入" : ref.source) << path);
                    item->setData(0, Qt::UserRole, i);
                    item->setData(0, Qt::UserRole + 1, j);
                    item->setToolTip(3, path);
                    if (copy.file.id == file && ref.work == work && ref.page == page)
                    {
                        focus = item;
                    }
                }
            }
            const auto info = group.value(0).file;
            digest->setText(group.isEmpty() ? "还没有重复文件或已移出的关联。可从作品详情管理单个文件。"
                : "SHA-256   " + info.hash + "   ·   " + QLocale().formattedDataSize(info.bytes));
            summary->setText(QString("%1 条可用路径   ·   %2 个物理文件   ·   %3")
                .arg(available.size()).arg(identities.size()).arg(QLocale().formattedDataSize(info.bytes * identities.size())));
            table.setCurrentItem(focus ? focus : table.topLevelItem(0));
            update();
        };
        const auto reload = [&]()
        {
            QSignalBlocker blocker(&groups);
            auto content = groups.currentData().toLongLong();
            if (file)
            {
                Query row(db, "SELECT content_id FROM file_location WHERE id=?", file);
                if (row.next())
                {
                    content = row.number();
                }
            }
            groups.clear();
            auto ids = duplicateContents(db);
            if (file && !ids.contains(content))
            {
                ids.prepend(content);
            }
            for (const auto id : ids)
            {
                groups.addItem(QString("第 %1 / %2 组    ·    内容 #%3").arg(groups.count() + 1).arg(ids.size()).arg(id), id);
            }
            groups.setCurrentIndex(qMax(0, groups.findData(content)));
            display();
        };
        connect(&groups, &QComboBox::currentIndexChanged, &dialog, [&]()
        {
            file = 0;
            try
            {
                display();
            }
            catch (const std::exception &e)
            {
                QMessageBox::warning(&dialog, "读取失败", QString::fromUtf8(e.what()));
            }
        });
        connect(preview, &QPushButton::clicked, &dialog, [&]()
        {
            try
            {
                const auto plan = planCopy(group, current(), selected(Qt::UserRole), selected(Qt::UserRole + 1),
                    keep.isVisible() ? keep.currentData().toInt() : -1);
                if (Review::confirm(&dialog, db, plan))
                {
                    reload();
                    hint->setText(actionName(plan.action) + "已完成。");
                }
            }
            catch (const std::exception &e)
            {
                QMessageBox::warning(&dialog, "操作未完成", QString::fromUtf8(e.what()));
            }
        });
        Style::action(bar, "下一组", [&]()
        {
            if (groups.count())
            {
                groups.setCurrentIndex((groups.currentIndex() + 1) % groups.count());
            }
        });
        Style::action(bar, "刷新", reload);
        Style::action(header, "相似图片审核", [&]()
        {
            Review::similar(&dialog, library_);
            reload();
        })->setObjectName("similarReview");
        reload();
        dialog.exec();
    }
    catch (const std::exception &e)
    {
        QMessageBox::warning(this, "无法管理文件", QString::fromUtf8(e.what()));
    }
    refreshGallery(gallery_->selected());
}
