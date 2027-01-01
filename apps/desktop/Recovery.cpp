#include "ArchiveDialog.h"
#include "Style.h"
#include "archive/Backup.h"
#include "archive/Relocate.h"

#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace
{
QString newDatabase(QWidget *parent)
{
    return QFileDialog::getSaveFileName(parent, "选择全新的数据库文件", "recovered.db", "图库 (*.db)",
        nullptr, QFileDialog::DontConfirmOverwrite);
}
}

void ArchiveDialog::transfer(RootAction action)
{
    const auto source = roots_.at(list_->currentRow());
    const auto folder = QFileDialog::getExistingDirectory(this, "选择独立目标目录");
    if (folder.isEmpty())
    {
        return;
    }
    Root target;
    target.path = library_.validateRoot(folder);
    target.identity = directoryIdentity(target.path);
    QString prompt = "复制并核对已登记原图、版本和作品档案。图库仍使用原目录。同盘备份无法防止整盘损坏。";
    if (action == RootAction::Move)
    {
        prompt = "复制并校验后切换图库引用，再永久移除已复核的旧文件。请先另存备份。";
    }
    else if (action == RootAction::Remap)
    {
        prompt = "按相对路径和摘要核对目标副本，全部通过后切换图库引用，保留旧文件。";
    }
    if (QMessageBox::question(this, "确认目录操作",
        prompt + "\n\n" + source.path + "\n→ " + target.path, QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
        != QMessageBox::Yes)
    {
        return;
    }
    start(source.id, "核对归档文件", [db = library_.databasePath(), source, target, action](ScanControl &control)
    {
        return transferRoot(db, source, target, action, control);
    });
}

QWidget *ArchiveDialog::backupPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->addWidget(Style::label("数据库快照", Style::Text::Heading));
    auto *path = Style::label("每日快照目录  " + QDir::toNativeSeparators(backupFolder(library_)), Style::Text::Note);
    path->setTextFormat(Qt::PlainText);
    path->setWordWrap(true);
    layout->addWidget(path);
    layout->addWidget(Style::label("快照不含原图或浏览器登录数据。请在「图库目录」另行备份原图。", Style::Text::Muted));
    auto *snapshots = new QHBoxLayout;
    layout->addLayout(snapshots);
    Style::action(snapshots, "立即备份", [this]()
    {
        const auto target = QFileDialog::getSaveFileName(this, "另存新快照", "snapshot.db", "图库 (*.db)",
            nullptr, QFileDialog::DontConfirmOverwrite);
        if (!target.isEmpty())
        {
            start(0, "备份数据库", [source = library_.databasePath(), target](ScanControl &)
            {
                Database db(source, false, true);
                return "快照已核实 · " + saveSnapshot(db, target);
            });
        }
    });
    Style::action(snapshots, "从快照恢复到新库", [this]()
    {
        const auto source = QFileDialog::getOpenFileName(this, "选择快照", backupFolder(library_), "图库 (*.db)");
        if (source.isEmpty())
        {
            return;
        }
        const auto target = newDatabase(this);
        if (!target.isEmpty())
        {
            start(0, "核对快照", [source, target](ScanControl &)
            {
                return restoreSnapshot(source, target) + "\n已恢复到 " + target + "。切换后请重新登录并核对暂停的任务。";
            });
        }
    });
    Style::action(snapshots, "从原图和 JSON 重建", [this]()
    {
        QStringList roots;
        do
        {
            const auto path = QFileDialog::getExistingDirectory(this, "选择原图目录");
            if (path.isEmpty())
            {
                return;
            }
            roots << path;
        }
        while (QMessageBox::question(this, "重建范围", roots.join('\n') + "\n\n继续添加其他目录？",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes);
        const auto target = newDatabase(this);
        if (!target.isEmpty())
        {
            start(0, "重建图库", [target, roots](ScanControl &control)
            {
                return rebuildLibrary(target, roots, control) + "\n已重建到 " + target;
            });
        }
    });
    snapshots->addStretch();
    layout->addWidget(Style::label("恢复和重建只创建新库。核对后在「图库目录 → 存储与缓存」选择新库并重启。", Style::Text::Note));
    layout->addSpacing(12);
    layout->addWidget(Style::label("个人整理与规则", Style::Text::Heading));
    layout->addWidget(Style::label("包含收藏、分类、评分、标签、排除规则、筛选与画师订阅。已有整理记录跳过。", Style::Text::Muted));
    auto *personal = new QHBoxLayout;
    layout->addLayout(personal);
    Style::action(personal, "导出个人数据", [this]()
    {
        const auto target = QFileDialog::getSaveFileName(this, "另存个人数据", "personal.json", "JSON (*.json)",
            nullptr, QFileDialog::DontConfirmOverwrite);
        if (!target.isEmpty())
        {
            exportPersonal(library_, target);
            report("个人数据已导出到 " + target);
        }
    });
    Style::action(personal, "导入个人数据", [this]()
    {
        const auto source = QFileDialog::getOpenFileName(this, "选择个人数据", QString(), "JSON (*.json)");
        if (!source.isEmpty() && QMessageBox::question(this, "导入前将创建快照",
            "同名词典、智能分类与筛选会更新。新增订阅默认暂停。确认导入？",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes)
        {
            report(importPersonal(library_, source));
            emit indexChanged();
        }
    });
    personal->addStretch();
    layout->addStretch();
    return page;
}

void ArchiveDialog::storage(Settings &settings)
{
    QDialog dialog(this);
    dialog.setWindowTitle("存储与缓存");
    dialog.resize(660, 340);
    auto *form = new QFormLayout(&dialog);
    form->addRow(Style::label("支持便携根目录相对路径。更改路径不会搬移文件，保存后请完全退出并重启。", Style::Text::Note));
    auto *current = Style::label("当前缩略图目录  " + QDir::toNativeSeparators(library_.thumbnailPath()), Style::Text::Note);
    current->setTextFormat(Qt::PlainText);
    current->setWordWrap(true);
    form->addRow(current);
    const auto field = [&](const QString &label, const QString &section, const QString &key, const QString &fallback)
    {
        auto *row = new QHBoxLayout;
        auto *input = new QLineEdit(settings.values().value(section).toObject().value(key).toString());
        input->setObjectName(key);
        input->setPlaceholderText(fallback);
        row->addWidget(input);
        Style::action(row, "选择", [&, input, key]()
        {
            const auto path = key == "database" ? QFileDialog::getOpenFileName(&dialog, "选择图库", QString(), "图库 (*.db)")
                                                : QFileDialog::getExistingDirectory(&dialog, "选择目录");
            if (!path.isEmpty())
            {
                input->setText(path);
            }
        });
        form->addRow(label, row);
        return input;
    };
    auto *database = field("数据库", "library", "database", "data/library.db");
    auto *backup = field("每日快照", "library", "backups", "数据库旁的 backups");
    auto *thumbs = field("缩略图", "cache", "thumbnails", "数据库旁的 .thumbnails");
    auto *scratch = field("动图临时目录", "cache", "temporary", "导出目录");
    auto *limit = new QSpinBox;
    limit->setRange(1, INT_MAX);
    limit->setSuffix(" MiB");
    limit->setValue(settings.values().value("cache").toObject().value("limitMiB").toInt(1024));
    form->addRow("缩略图上限", limit);
    auto *buttons = new QHBoxLayout;
    form->addRow(buttons);
    Style::action(buttons, "清理并重建当前缩略图", [this, &dialog]()
    {
        if (QMessageBox::question(&dialog, "重建缩略图", "离线目录的缩略图需要等磁盘重新连接后才能生成。继续？",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes)
        {
            emit rebuildCache();
        }
    });
    buttons->addStretch();
    Style::action(buttons, "取消", [&dialog]()
    {
        dialog.reject();
    });
    Style::action(buttons, "保存", [&]()
    {
        QJsonObject library, cache, changes;
        const auto path = database->text().trimmed();
        library.insert("database", path.isEmpty() ? "data/library.db" : path);
        library.insert("backups", backup->text().trimmed());
        cache.insert("thumbnails", thumbs->text().trimmed());
        cache.insert("temporary", scratch->text().trimmed());
        cache.insert("limitMiB", limit->value());
        changes.insert("cache", cache);
        changes.insert("library", library);
        if (library.value("database") != settings.values().value("library").toObject().value("database").toString("data/library.db")
            && QMessageBox::question(&dialog, "下次启动切换图库", "当前数据库保留。目标不存在时会创建空库。确认切换？",
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        {
            return;
        }
        const auto error = settings.configure(changes);
        if (!error.isEmpty())
        {
            throw std::runtime_error(error.toStdString());
        }
        report("存储设置已保存，请完全退出并重启。");
        dialog.accept();
    });
    dialog.exec();
}
