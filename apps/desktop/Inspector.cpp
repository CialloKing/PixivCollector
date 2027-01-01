#include "Inspector.h"
#include "Style.h"

#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <qt_windows.h>
#include <shlobj.h>
#include <QPushButton>
#include <QVBoxLayout>

void Style::locate(QWidget *parent, const Location &file)
{
    if (file.available())
    {
        auto *item = ILCreateFromPathW(QDir::toNativeSeparators(file.path()).toStdWString().c_str());
        if (item)
        {
            const auto result = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
            ILFree(item);
            if (SUCCEEDED(result))
            {
                return;
            }
        }
    }
    QMessageBox::warning(parent, "无法定位", "文件已变化或不可用，请核实目录并重新扫描。");
}

Inspector::Inspector()
{
    auto *panel = new QFrame;
    panel->setProperty("role", "panel");
    setWidgetResizable(true);
    setWidget(panel);
    auto *column = new QVBoxLayout(panel);
    column->setContentsMargins(16, 22, 16, 18);
    column->setSpacing(12);
    column->addWidget(Style::label("作品详情", Style::Text::Heading));
    summary_ = Style::label("尚未选择作品", Style::Text::Muted);
    summary_->setTextFormat(Qt::PlainText);
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    summary_->setWordWrap(true);
    column->addWidget(summary_);
    form_ = new QWidget;
    auto *layout = new QVBoxLayout(form_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(9);
    layout->addWidget(Style::label("文件与识别依据", Style::Text::Section));
    pages_ = new QComboBox;
    pages_->setObjectName("locations");
    pages_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(pages_);
    details_ = new QPlainTextEdit;
    details_->setReadOnly(true);
    details_->setMinimumHeight(150);
    details_->setWordWrapMode(QTextOption::WrapAnywhere);
    layout->addWidget(details_, 1);
    locate_ = Style::button("定位文件", "folder", Style::Button::Outline);
    layout->addWidget(locate_);
    auto *manage = new QPushButton("管理文件与副本");
    manage->setObjectName("manageFile");
    layout->addWidget(manage);
    connect(manage, &QPushButton::clicked, this, [this]()
    {
        const auto &file = files_.at(pages_->currentIndex());
        emit this->manage(file.id, work_, file.page);
    });
    layout->addWidget(Style::label("确认当前文件的归属", Style::Text::Section));
    pidEdit_ = new QLineEdit;
    pidEdit_->setObjectName("pid");
    pidEdit_->setPlaceholderText("Pixiv 作品 PID");
    pidEdit_->setMaxLength(40);
    pageEdit_ = new QLineEdit;
    pageEdit_->setObjectName("page");
    pageEdit_->setPlaceholderText("页号从 0 开始，未知留空");
    pageEdit_->setValidator(new QIntValidator(0, INT_MAX, pageEdit_));
    layout->addWidget(pidEdit_);
    layout->addWidget(pageEdit_);
    apply_ = new QPushButton("确认归属");
    apply_->setObjectName("confirm");
    layout->addWidget(apply_);
    column->addWidget(form_, 1);
    form_->hide();
    column->addStretch(0);
    connect(pages_, &QComboBox::currentIndexChanged, this, &Inspector::select);
    connect(locate_, &QPushButton::clicked, this, [this]()
    {
        Style::locate(this, files_.at(pages_->currentIndex()));
    });
    connect(apply_, &QPushButton::clicked, this, [this]()
    {
        bool ok = false;
        int page = pageEdit_->text().toInt(&ok);
        if (!ok && !pageEdit_->text().isEmpty())
        {
            QMessageBox::warning(this, "页号无效", "请填写非负整数，未知页码留空。");
            return;
        }
        emit confirm(files_.at(pages_->currentIndex()).id, pidEdit_->text().trimmed(), ok ? page : -1);
    });
}

void Inspector::enableEditing(bool enabled)
{
    apply_->setEnabled(enabled);
}

void Inspector::display(const Card &card, const QList<Location> &files)
{
    pages_->clear();
    files_ = files;
    work_ = card.id;
    pid_ = card.pid;
    form_->setVisible(!files.isEmpty());
    if (!card.id)
    {
        summary_->setText("尚未选择作品");
        return;
    }
    QStringList summary;
    if (!card.title.isEmpty())
    {
        summary << card.title;
    }
    if (!card.artist.isEmpty())
    {
        summary << card.artist;
    }
    summary << (pid_.isEmpty() ? "待识别作品" : "PID " + pid_);
    summary << QString("已知 %1 页 · %2 个文件").arg(card.pages).arg(card.files);
    if (card.incomplete())
    {
        summary << QString("缺页 · 已收录 %1 / %2").arg(card.present).arg(card.total());
    }
    if (card.marks.favorite || card.marks.rating || card.marks.hidden)
    {
        summary << (card.marks.favorite ? QString("本地星标  ") : QString())
            + QString("★ %1").arg(card.marks.rating) + (card.marks.hidden ? "  已隐藏" : "");
    }
    QStringList info;
    const auto field = [&info](const QString &name, const QString &value)
    {
        if (!value.isEmpty())
        {
            info << name + " · " + value;
        }
    };
    field("原始标签", card.tags.join("、"));
    field("历史标签", card.pastTags.join("、"));
    field("翻译", card.translations.join("、"));
    field("别名", card.aliases.join("、"));
    field("自定义标签", card.marks.tags.join("、"));
    field("分类", card.marks.categories.join("、"));
    field("备注", card.marks.note);
    field("颜色", card.marks.color);
    field("点赞数", card.source.value("likes").toVariant().toString());
    field("收藏数", card.source.value("bookmarks").toVariant().toString());
    field("浏览量", card.source.value("views").toVariant().toString());
    field("评论数", card.source.value("commentCount").toVariant().toString());
    field("简介", card.source.value("description").toString());
    field("来源", card.link());
    field("版本", card.versions.join("\n"));
    for (const auto &origin : card.origins)
    {
        const auto time = QDateTime::fromMSecsSinceEpoch(origin.lastSeen).toString("yyyy-MM-dd HH:mm");
        info << "" << "Pixiv · " + origin.name + " (UID " + origin.uid + ")";
        field("最近取得", origin.entry + " · " + time);
        field("站点收藏", !origin.bookmarked ? "未知" : !*origin.bookmarked ? "未收藏"
            : origin.visibility == "hide" ? "已收藏（非公开）" : origin.visibility == "show" ? "已收藏（公开）" : "已收藏");
        field("关注画师", !origin.following ? "未知" : *origin.following ? "已关注" : "未关注");
    }
    info_ = info.join('\n');
    if (files.isEmpty())
    {
        summary << (card.versions.isEmpty() ? "仅建档" : "独立版本") << info_;
    }
    summary_->setText(summary.join('\n'));
    for (const auto &file : files)
    {
        const auto page = file.page < 0 ? "页号未知" : QString("p%1").arg(file.page);
        pages_->addItem(page + " · " + file.relative.section('/', -1));
    }
}

void Inspector::select(int row)
{
    if (row < 0)
    {
        return;
    }
    const auto &file = files_.at(row);
    pidEdit_->setText(pid_);
    pageEdit_->setText(file.page < 0 ? QString() : QString::number(file.page));
    QStringList lines;
    if (file.status != "ok")
    {
        lines << (file.status == "offline" ? "目录离线" : file.status == "missing" ? "文件缺失" : "文件未核实");
    }
    lines << QString("%1 × %2 · %3").arg(file.size.width()).arg(file.size.height())
        .arg(QLocale().formattedDataSize(file.bytes));
    lines << QDir::toNativeSeparators(file.path()) << "";
    lines << (file.evidence.isEmpty() ? "未找到识别线索" : file.evidence);
    if (!file.metadata.isEmpty())
    {
        lines << file.metadata;
    }
    if (!info_.isEmpty())
    {
        lines << "" << info_;
    }
    lines << "" << "SHA-256" << file.hash;
    details_->setPlainText(lines.join('\n'));
    locate_->setEnabled(file.status == "ok");
}
