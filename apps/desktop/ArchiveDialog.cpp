#include "components/Layouts.h"
#include "ArchiveDialog.h"
#include "Style.h"
#include "archive/Relocate.h"
#include "library/Recognition.h"

#include <QCheckBox>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>
#include <QTabWidget>
#include <QtConcurrentRun>

namespace
{
QString stateName(const Root &root)
{
    if (!root.online)
    {
        return "离线或目录身份不符";
    }
    if (root.state == "ready")
    {
        return "已索引";
    }
    if (root.state == "paused")
    {
        return "已暂停";
    }
    if (root.state == "scanning")
    {
        return "扫描中";
    }
    return root.state == "new" ? "尚未扫描" : "需要核实";
}

bool confirmImport(QWidget *parent, const QString &path, QString &rule, bool &makeDefault)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("添加已有目录");
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(12);
    layout->addWidget(Style::label("原地索引", Style::Text::Heading));
    auto *scope = Style::label(QDir::toNativeSeparators(path));
    scope->setTextFormat(Qt::PlainText);
    scope->setWordWrap(true);
    layout->addWidget(scope);
    layout->addWidget(Style::label("包含子目录，跳过链接。不会移动、重命名或改写已有文件。", Style::Text::Muted));
    auto *pattern = new QLineEdit;
    pattern->setObjectName("importPattern");
    pattern->setPlaceholderText("可选命名规则，如 {title}-{pid}-{page}.{ext}");
    layout->addWidget(pattern);
    auto *archive = new QCheckBox("设为默认归档位置");
    archive->setChecked(makeDefault);
    layout->addWidget(archive);
    auto *info = Style::label("留空可自动识别常见文件名、内嵌信息和已知摘要。扫描会读取同目录的 JSON 资料和 TXT 简介。", Style::Text::Note);
    info->setWordWrap(true);
    layout->addWidget(info);
    auto *row = new QHBoxLayout;
    auto *preview = new QPushButton("预览规则");
    auto *cancel = new QPushButton("取消");
    auto *start = Style::button("确认并扫描", "", Style::Button::Primary);
    row->addWidget(preview);
    row->addStretch();
    row->addWidget(cancel);
    row->addWidget(start);
    layout->addLayout(row);
    ScanControl control;
    QFutureWatcher<ScanResult> watcher;
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    const auto validate = [&]()
    {
        try
        {
            rule = QDir::fromNativeSeparators(pattern->text().trimmed());
            compilePattern(rule);
            return true;
        }
        catch (const std::exception &e)
        {
            info->setText(QString::fromUtf8(e.what()));
            return false;
        }
    };
    QObject::connect(preview, &QPushButton::clicked, &dialog, [&]()
    {
        if (!validate())
        {
            return;
        }
        if (rule.isEmpty())
        {
            info->setText("请先输入要预览的自定义规则。");
            return;
        }
        info->setText("正在检查文件名…");
        pattern->setEnabled(false);
        preview->setEnabled(false);
        start->setEnabled(false);
        control.processed = 0;
        watcher.setFuture(QtConcurrent::run([&control, path, rule]()
        {
            return previewPattern(path, rule, control);
        }));
    });
    QObject::connect(&watcher, &QFutureWatcher<ScanResult>::finished, &dialog, [&]()
    {
        const auto result = watcher.result();
        pattern->setEnabled(true);
        preview->setEnabled(true);
        start->setEnabled(true);
        info->setText(QString("%1 个图片文件名 · 命中 %2 · 与内置规则冲突 %3 · 枚举异常 %4")
            .arg(control.processed.load()).arg(result.hits).arg(result.conflicts).arg(result.failures));
    });
    QObject::connect(start, &QPushButton::clicked, &dialog, [&]()
    {
        if (validate())
        {
            makeDefault = archive->isChecked();
            dialog.accept();
        }
    });
    const bool accepted = dialog.exec() == QDialog::Accepted;
    control.pause = true;
    if (watcher.isRunning())
    {
        watcher.waitForFinished();
    }
    return accepted;
}
}

ArchiveDialog::ArchiveDialog(Library &library, QWidget *parent, Settings *settings)
    : QDialog(parent), library_(library)
{
    setWindowTitle("归档管理");
    resize(800, 540);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(22, 20, 22, 20);
    layout->setSpacing(12);
    tabs_ = new QTabWidget;
    layout->addWidget(tabs_, 1);
    auto *page = new QWidget;
    auto *folders = new QVBoxLayout(page);
    tabs_->addTab(page, "图库目录");
    tabs_->addTab(inspectionPage(), "完整性巡检");
    tabs_->addTab(backupPage(), "备份与恢复");
    auto *header = new QHBoxLayout;
    header->addWidget(Style::label("图库目录", Style::Text::Heading));
    header->addStretch();
    add_ = Style::button("添加已有目录", "add", Style::Button::Primary);
    header->addWidget(add_);
    folders->addLayout(header);
    list_ = new QListWidget;
    list_->setObjectName("roots");
    list_->setSpacing(3);
    list_->setWordWrap(true);
    list_->setResizeMode(QListView::Adjust);
    folders->addWidget(list_, 1);
    auto *actions = new Style::ToolRow;
    scan_ = new QPushButton("增量扫描");
    scan_->setObjectName("scan");
    full_ = new QPushButton("全量复查");
    default_ = new QPushButton("设为默认归档");
    locate_ = new QPushButton("重新定位");
    pause_ = new QPushButton("暂停");
    actions->leading->addWidget(scan_);
    actions->leading->addWidget(full_);
    layout->addWidget(pause_, 0, Qt::AlignRight);
    actions->leading->addStretch();
    actions->trailing->addWidget(default_);
    actions->trailing->addWidget(locate_);
    folders->addWidget(actions);
    transfers_ = new QWidget;
    auto *transferRow = new QHBoxLayout(transfers_);
    transferRow->setContentsMargins(0, 0, 0, 0);
    folders->addWidget(transfers_);
    transferRow->addWidget(Style::label("所选目录", Style::Text::Muted));
    Style::action(transferRow, "备份原图", [this]()
    {
        transfer(RootAction::Backup);
    });
    Style::action(transferRow, "映射到副本", [this]()
    {
        transfer(RootAction::Remap);
    });
    Style::action(transferRow, "迁移并移除旧件", [this]()
    {
        transfer(RootAction::Move);
    });
    transferRow->addStretch();
    if (settings)
    {
        Style::action(header, "存储与缓存", [this, settings]()
        {
            storage(*settings);
        })->setObjectName("storage");
    }
    message_ = Style::label("扫描不改写原图。关闭此面板后可继续浏览图库。", Style::Text::Note);
    if (library_.daily.isValid())
    {
        auto *backup = new QFutureWatcher<QString>(this);
        connect(backup, &QFutureWatcher<QString>::finished, this, [this, backup]()
        {
            library_.backupWarning = backup->result();
            if (!library_.backupWarning.isEmpty())
            {
                report(library_.backupWarning);
            }
            backup->deleteLater();
        });
        backup->setFuture(library_.daily);
    }
    else if (!library_.backupWarning.isEmpty())
    {
        message_->setText(library_.backupWarning);
    }
    message_->setWordWrap(true);
    message_->setTextFormat(Qt::PlainText);
    layout->addWidget(message_);
    connect(add_, &QPushButton::clicked, this, [this]()
    {
        add(false);
    });
    connect(list_, &QListWidget::currentRowChanged, this, &ArchiveDialog::updateActions);
    connect(scan_, &QPushButton::clicked, this, [this]()
    {
        run(roots_[list_->currentRow()].id, false);
    });
    connect(full_, &QPushButton::clicked, this, [this]()
    {
        run(roots_[list_->currentRow()].id, true);
    });
    connect(default_, &QPushButton::clicked, this, [this]()
    {
        changeRoot(false);
    });
    connect(locate_, &QPushButton::clicked, this, [this]()
    {
        changeRoot(true);
    });
    connect(pause_, &QPushButton::clicked, this, &ArchiveDialog::pause);
    inspectionClock_.setSingleShot(true);
    inspectionClock_.setTimerType(Qt::PreciseTimer);
    connect(&inspectionClock_, &QTimer::timeout, this, &ArchiveDialog::scheduledCheck);
    inspectionClock_.start(3000);
    connect(&timer_, &QTimer::timeout, this, [this]()
    {
        report(QString("%1 · 已处理 %2 项 · 跳过 %3 项").arg(control_.pause ? "正在暂停" : operation_)
            .arg(control_.processed.load()).arg(control_.skipped.load()));
    });
    connect(&watcher_, &QFutureWatcher<QString>::finished, this, [this]()
    {
        timer_.stop();
        const auto id = active_;
        active_ = 0;
        library_.maintenance = nullptr;
        refresh(id);
        report(watcher_.result());
        emit indexChanged();
    });
}

ArchiveDialog::~ArchiveDialog()
{
    control_.pause = true;
    watcher_.waitForFinished();
    if (library_.maintenance == &control_)
    {
        library_.maintenance = nullptr;
    }
}

bool ArchiveDialog::busy() const
{
    return library_.maintenance != nullptr;
}

void ArchiveDialog::externalJob(bool running)
{
    refresh(active_);
    report(running ? "正在执行命令行维护任务…" : "命令行维护任务已结束，请查看结果。");
}

void ArchiveDialog::manage()
{
    refresh(active_);
    if (!busy())
    {
        emit indexChanged();
    }
    show();
    raise();
    activateWindow();
}

void ArchiveDialog::refresh(qint64 select)
{
    list_->clear();
    try
    {
        history();
        roots_ = library_.roots();
        int current = 0;
        for (const auto &root : std::as_const(roots_))
        {
            QStringList labels;
            labels << stateName(root);
            if (root.writable)
            {
                labels << "默认归档";
            }
            if (root.freeBytes >= 0)
            {
                labels << "可用 " + QLocale().formattedDataSize(root.freeBytes);
            }
            if (!root.pattern.isEmpty())
            {
                labels << root.pattern;
            }
            QString text = QDir::toNativeSeparators(root.path) + '\n' + labels.join("    ·    ");
            if (!root.message.isEmpty() && root.online && root.state != "scanning")
            {
                text += '\n' + root.message;
            }
            if (root.id == select)
            {
                current = list_->count();
            }
            list_->addItem(text);
            list_->item(list_->count() - 1)->setToolTip(text);
        }
        list_->setCurrentRow(current);
    }
    catch (const std::exception &e)
    {
        report(QString::fromUtf8(e.what()));
    }
    updateActions();
}

void ArchiveDialog::updateActions()
{
    const int row = list_->currentRow();
    const bool selected = !busy() && row >= 0 && row < roots_.size();
    add_->setEnabled(!busy());
    scan_->setText(selected && roots_[row].state == "paused" ? "继续扫描" : "增量扫描");
    transfers_->setEnabled(selected);
    tabs_->widget(2)->setEnabled(!busy());
    scan_->setEnabled(selected);
    full_->setEnabled(selected);
    default_->setEnabled(selected && roots_[row].online && !roots_[row].writable);
    locate_->setEnabled(selected);
    pause_->setVisible(busy());
    pause_->setEnabled(busy() && !library_.maintenance->pause);
    inspectionActions_->setEnabled(!busy());
}

void ArchiveDialog::add(bool makeDefault)
{
    if (busy())
    {
        manage();
        return;
    }
    const auto path = QFileDialog::getExistingDirectory(isVisible() ? this : parentWidget(), "选择图片目录");
    QString pattern;
    if (path.isEmpty() || !confirmImport(isVisible() ? this : parentWidget(), path, pattern, makeDefault))
    {
        return;
    }
    try
    {
        const auto id = library_.addRoot(path, pattern);
        if (makeDefault)
        {
            library_.setDefault(id);
        }
        run(id, false);
    }
    catch (const std::exception &e)
    {
        manage();
        QMessageBox::warning(this, "请检查图库目录", QString::fromUtf8(e.what()));
    }
}

void ArchiveDialog::changeRoot(bool locate)
{
    const auto id = roots_[list_->currentRow()].id;
    try
    {
        if (locate)
        {
            const auto path = QFileDialog::getExistingDirectory(this, "重新定位同一卷上的原目录");
            if (path.isEmpty())
            {
                return;
            }
            library_.relocate(id, path);
            run(id, false);
        }
        else
        {
            library_.setDefault(id);
            refresh(id);
        }
    }
    catch (const std::exception &e)
    {
        QMessageBox::warning(this, "未更改目录", QString::fromUtf8(e.what()));
    }
}

void ArchiveDialog::run(qint64 id, bool full)
{
    start(id, "扫描", [path = library_.databasePath(), id, full](ScanControl &control)
    {
        return scanRoot(path, id, full, control).message;
    });
}

void ArchiveDialog::start(qint64 id, const QString &name, std::function<QString(ScanControl &)> job)
{
    if (busy())
    {
        report("已有维护任务，请稍后再试。");
        return;
    }
    active_ = id;
    operation_ = name;
    control_.processed = 0;
    control_.skipped = 0;
    control_.pause = false;
    library_.maintenance = &control_;
    refresh(id);
    report("正在" + name + "…");
    timer_.start(250);
    watcher_.setFuture(QtConcurrent::run([this, job = std::move(job)]()
    {
        try
        {
            return job(control_);
        }
        catch (const std::exception &e)
        {
            return QString("操作中断 · ") + QString::fromUtf8(e.what());
        }
    }));
}

void ArchiveDialog::pause()
{
    if (busy())
    {
        library_.maintenance->pause = true;
    }
    pause_->setEnabled(false);
}

void ArchiveDialog::report(const QString &message)
{
    message_->setText(message);
    emit progress(message, busy());
}
