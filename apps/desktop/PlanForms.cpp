#include "DownloadForms.h"
#include "Timing.h"
#include "download/Input.h"
#include "library/Recognition.h"
#include "Style.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>

namespace DownloadForms
{
QFormLayout *scrollForm(QDialog &dialog, QVBoxLayout *column, const QSize &size)
{
    // 大字号或小屏幕下让表单单独滚动，保留底部操作区。
    dialog.resize(size.boundedTo(dialog.screen()->availableSize() - QSize(32, 72)));
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *body = new QWidget;
    auto *form = new QFormLayout(body);
    form->setContentsMargins(0, 0, 8, 0);
    scroll->setWidget(body);
    column->addWidget(scroll, 1);
    return form;
}

QLineEdit *reviewField(QFormLayout *form, const QJsonObject &options)
{
    auto *days = new QLineEdit(options.value("reviewDays").toString(defaultReview));
    days->setObjectName("reviewDays");
    days->setPlaceholderText("留空关闭热度重评");
    days->setToolTip("仅因收藏、点赞或浏览量不足而排除时，在投稿后指定天数重评。达标后直接下载。");
    form->addRow("热度重评日（留空关闭）", days);
    return days;
}

namespace
{
class BookmarkFields final : public QWidget
{
public:
    BookmarkFields(Library &library, const QJsonObject &saved)
    {
        auto *column = new QVBoxLayout(this);
        column->setContentsMargins(0, 0, 0, 0);
        auto *row = new QHBoxLayout;
        column->addLayout(row);
        enabled.setObjectName("autoBookmark");
        enabled.setText("收藏并下载");
        enabled.setChecked(!saved.isEmpty());
        account.setObjectName("bookmarkAccount");
        account.setAccessibleName("收藏账号");
        account.setToolTip("只用这个账号在 Pixiv 上收藏新作，下载仍按原分工执行。");
        account.setPlaceholderText("选择收藏账号");
        account.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        account.setMinimumContentsLength(10);
        for (const auto &item : library.accounts().list())
        {
            const bool live = library.accounts().active(library.accounts().session(item.uid));
            account.addItem(item.label() + (live ? "" : " · 等待登录"), item.uid);
        }
        // 远端写入必须显式选择账号，不跟随绑定账号或下载分工的变化。
        account.setCurrentIndex(account.findData(saved.value("uid").toString()));
        visibility.setObjectName("bookmarkVisibility");
        visibility.addItem("非公开", true);
        visibility.addItem("公开", false);
        visibility.setCurrentIndex(saved.value("private").toBool(true) ? 0 : 1);
        row->addWidget(&enabled);
        row->addWidget(&account, 1);
        row->addWidget(&visibility);
        auto *hint = Style::label("", Style::Text::Note);
        hint->setWordWrap(true);
        column->addWidget(hint);
        const auto update = [this, hint, saved]()
        {
            account.setEnabled(enabled.isChecked());
            visibility.setEnabled(enabled.isChecked());
            if (!saved.isEmpty() && (!enabled.isChecked() || saved.value("uid") != account.currentData().toString()
                || saved.value("private") != visibility.currentData().toBool()))
            {
                hint->setText("保存后取消尚未提交的收藏。已有收藏保持不变，新设置只适用于之后的投稿。");
            }
            else
            {
                hint->setText("仅在 Pixiv 收藏开启后投稿且选入下载的新作。已有收藏保持不变。");
            }
            hint->setVisible(enabled.isChecked() || !saved.isEmpty());
        };
        connect(&enabled, &QCheckBox::toggled, this, update);
        connect(&account, &QComboBox::currentIndexChanged, this, update);
        connect(&visibility, &QComboBox::currentIndexChanged, this, update);
        update();
    }

    QJsonObject choice() const
    {
        QJsonObject result;
        if (enabled.isChecked())
        {
            const auto uid = account.currentData().toString();
            if (!validPid(uid))
            {
                throw std::invalid_argument("请指定在 Pixiv 上收藏新作的账号。");
            }
            result.insert("uid", uid);
            result.insert("private", visibility.currentData().toBool());
        }
        return result;
    }

private:
    QCheckBox enabled;
    QComboBox account, visibility;
};

QHBoxLayout *footer(QDialog &dialog, QVBoxLayout *column)
{
    column->addStretch();
    auto *buttons = new QHBoxLayout;
    column->addLayout(buttons);
    buttons->addStretch();
    action(buttons, "取消", [&dialog]()
    {
        dialog.reject();
    });
    return buttons;
}
}

void schedule(QWidget *parent, Library &library, Tasks &tasks, Plan plan, qint64 id)
{
    QDialog dialog(parent);
    dialog.setObjectName("schedule");
    dialog.setWindowTitle(id ? "编辑计划" : "设为自动任务");
    auto *column = new QVBoxLayout(&dialog);
    auto *form = scrollForm(dialog, column, QSize(660, plan.artist.isEmpty() ? 470 : 620));
    auto *summary = Style::label("", Style::Text::Heading);
    summary->setTextFormat(Qt::PlainText);
    summary->setText(QString("%1 · %2 · 账号 %3").arg(plan.source.entry,
        plan.source.options.value("mode") == "仅建档" ? "仅建档" : "直接下载", plan.source.uid));
    form->addRow(summary);
    QLineEdit folder(plan.folder), note(plan.note);
    BookmarkFields *bookmark = nullptr;
    if (!plan.artist.isEmpty())
    {
        form->addRow("分组", &folder);
        form->addRow("备注", &note);
        if (plan.source.options.value("mode") != "仅建档")
        {
            bookmark = new BookmarkFields(library, plan.source.options.value("autoBookmark").toObject());
            form->addRow("新作处理", bookmark);
        }
    }
    AnimationFields animation(plan.source.options);
    const bool download = plan.source.options.value("mode") != "仅建档";
    if (download)
    {
        form->addRow("动图下载", &animation);
    }
    Timing timing(form, plan.schedule, plan.monthly);
    form->addRow(Style::label("沿用原范围与规则。错过多个时点只执行一次。", Style::Text::Note));
    action(footer(dialog, column), "保存计划", [&]()
    {
        timing.apply(plan);
        if (download)
        {
            animation.apply(plan.source.options);
        }
        if (id)
        {
            tasks.revise(id, plan.schedule, plan.monthly, folder.text().trimmed(), note.text().trimmed(),
                bookmark ? bookmark->choice() : QJsonObject(), plan.source.options);
        }
        else
        {
            tasks.automate(plan);
        }
        dialog.accept();
    }, Style::Button::Primary);
    dialog.exec();
}

void monitor(QWidget *parent, Library &library, Tasks &tasks)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("监控公开收藏");
    auto *column = new QVBoxLayout(&dialog);
    auto *form = scrollForm(dialog, column, QSize(680, 680));
    QComboBox account, root;
    for (const auto &item : library.accounts().list())
    {
        account.addItem(item.label(), item.uid);
        if (item.selected)
        {
            account.setCurrentIndex(account.count() - 1);
        }
    }
    QLineEdit owner;
    owner.setPlaceholderText("大号 UID 或 https://www.pixiv.net/users/123/bookmarks/artworks");
    form->addRow("收藏页所属账号", &owner);
    form->addRow("执行账号（小号）", &account);
    for (const auto &item : library.roots())
    {
        root.addItem(item.path + (item.online ? "" : " · 离线"), item.id);
        if (item.writable)
        {
            root.setCurrentIndex(root.count() - 1);
        }
    }
    root.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    root.setPlaceholderText("请先添加归档目录");
    form->addRow("归档目录", &root);
    OutputFields output(form, root, tasks);
    Plan plan;
    plan.schedule.trigger = "间隔";
    plan.schedule.expression = "30";
    Timing timing(form, plan.schedule, false);
    auto *note = Style::label("首次只登记全部公开收藏，完成后由执行账号下载新增作品。\n大号无需登录。非公开收藏不可见，取消收藏不会删除本地文件。", Style::Text::Note);
    note->setWordWrap(true);
    form->addRow(note);
    action(footer(dialog, column), "开始监控", [&]()
    {
        const auto text = owner.text().trimmed();
        const QUrl url(text, QUrl::StrictMode);
        static const QRegularExpression page("^/(?:[a-zA-Z-]+/)?users/([0-9]+)(?:/bookmarks/artworks)?/?$");
        auto uid = text;
        if (url.isValid() && url.scheme() == "https" && (url.host() == "www.pixiv.net" || url.host() == "pixiv.net"))
        {
            uid = page.match(url.path()).captured(1);
        }
        auto &run = plan.source;
        run.uid = account.currentData().toString();
        if (!validPid(uid) || !validPid(run.uid) || uid == run.uid)
        {
            throw std::invalid_argument("请填写有效的收藏页 UID，并选择不同的执行账号。");
        }
        timing.apply(plan);
        run.entry = "收藏";
        run.root = root.currentData().toLongLong();
        run.options.insert("owner", uid);
        output.apply(run.options);
        if (confirmNaming(&dialog, library, tasks, run.root, run.options))
        {
            tasks.automate(plan);
            dialog.accept();
        }
    }, Style::Button::Primary);
    dialog.exec();
}

void subscribe(QWidget *parent, Library &library, Tasks &tasks, const QString &uid, const QStringList &artists)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("订阅画师");
    dialog.setObjectName("subscribe");
    auto *column = new QVBoxLayout(&dialog);
    auto *form = scrollForm(dialog, column, QSize(730, 780));
    QComboBox account, root, scope;
    for (const auto &item : library.accounts().list())
    {
        account.addItem(item.label(), item.uid);
        if (uid.isEmpty() ? item.selected : uid == item.uid)
        {
            account.setCurrentIndex(account.count() - 1);
        }
    }
    account.setPlaceholderText("请先从主窗口添加账号");
    WorkerField workers(library, account, QJsonObject());
    auto *accounts = new QHBoxLayout;
    accounts->addWidget(&account, 1);
    accounts->addWidget(&workers);
    form->addRow("绑定账号", accounts);
    QPlainTextEdit input(artists.join('\n'));
    input.setObjectName("artistIds");
    input.setPlaceholderText("画师 UID 或主页，每行一位。也可从下载管理的关注任务勾选导入。");
    input.setMaximumHeight(80);
    form->addRow("画师", &input);
    QLineEdit folder, note;
    form->addRow("分组", &folder);
    form->addRow("备注", &note);
    auto *range = new QHBoxLayout;
    scope.addItems(QStringList() << "全部历史" << "仅未来" << "最新 N 件" << "日期范围" << "仅建档");
    scope.setObjectName("history");
    QSpinBox count;
    count.setRange(1, 1000000);
    count.setValue(30);
    QDateEdit begin(QDate::currentDate().addMonths(-1)), end(QDate::currentDate());
    begin.setCalendarPopup(true);
    end.setCalendarPopup(true);
    begin.setDisplayFormat("yyyy-MM-dd");
    end.setDisplayFormat("yyyy-MM-dd");
    range->addWidget(&scope);
    range->addWidget(&count);
    range->addWidget(&begin);
    range->addWidget(&end);
    form->addRow("首次范围", range);
    BookmarkFields bookmark(library, QJsonObject());
    form->addRow("新作处理", &bookmark);
    for (const auto &item : library.roots())
    {
        root.addItem(item.path + (item.online ? "" : " · 离线"), item.id);
        if (item.writable)
        {
            root.setCurrentIndex(root.count() - 1);
        }
    }
    root.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    root.setPlaceholderText("请先添加归档目录");
    form->addRow("归档目录", &root);
    Plan plan;
    auto &options = plan.source.options;
    OutputFields output(form, root, tasks);
    auto *days = reviewField(form, options);
    plan.schedule.trigger = "每日";
    Timing timing(form, plan.schedule, true);
    auto *estimate = Style::label("", Style::Text::Note);
    estimate->setWordWrap(true);
    form->addRow(estimate);
    const auto update = [&]()
    {
        const auto size = parseInput(input.toPlainText(), true).pages.size();
        const auto history = scope.currentText();
        const bool catalog = history == "仅建档";
        count.setVisible(history == "最新 N 件");
        begin.setVisible(history == "日期范围");
        end.setVisible(history == "日期范围");
        form->setRowVisible(&bookmark, !catalog);
        form->setRowVisible(&root, !catalog);
        output.enable(!catalog);
        form->setRowVisible(days, !catalog);
        const auto scale = history == "最新 N 件" ? QString("首次最多 %1 件").arg(size * count.value())
            : history == "仅未来" ? QString("不补历史，按投稿时间核对") : QString("作品数待核对");
        estimate->setText(QString("%1 位画师 · %2 · %3\n已有订阅将跳过。取消线上关注不影响这里的订阅。")
            .arg(size).arg(scale, catalog ? "仅记录资料，原图 0 页 / 0 B" : "直接下载，页数和容量未知"));
    };
    bool chosen = false;
    const auto defaults = [&]()
    {
        if (!chosen)
        {
            scope.setCurrentText(artists.isEmpty() && parseInput(input.toPlainText(), true).pages.size() <= 1
                ? "全部历史" : "仅未来");
        }
        update();
    };
    QObject::connect(&scope, &QComboBox::activated, &dialog, [&]()
    {
        chosen = true;
    });
    QObject::connect(&input, &QPlainTextEdit::textChanged, &dialog, defaults);
    QObject::connect(&count, &QSpinBox::valueChanged, &dialog, update);
    QObject::connect(&scope, &QComboBox::currentIndexChanged, &dialog, update);
    defaults();
    auto *buttons = footer(dialog, column);
    auto *filter = new QPushButton("添加筛选");
    buttons->insertWidget(0, filter);
    QObject::connect(filter, &QPushButton::clicked, &dialog, [&]()
    {
        const auto preset = filters(&dialog, tasks, options.value("filter").toObject());
        options.insert("filter", preset);
        filter->setText(preset.isEmpty() ? "添加筛选" : "编辑筛选");
    });
    auto *save = action(buttons, "订阅并执行", [&]()
    {
        const auto parsed = parseInput(input.toPlainText(), true);
        if (parsed.pages.isEmpty() || !parsed.messages.isEmpty())
        {
            throw std::invalid_argument(("请核对画师列表。\n" + parsed.messages.mid(0, 8).join('\n')).toStdString());
        }
        timing.apply(plan);
        const auto history = scope.currentText();
        if (history == "日期范围" && begin.date() > end.date())
        {
            throw std::invalid_argument("起始日期应早于或等于截止日期。");
        }
        plan.source.uid = account.currentData().toString();
        plan.source.root = root.currentData().toLongLong();
        plan.folder = folder.text().trimmed();
        plan.note = note.text().trimmed();
        options.insert("history", history);
        options.insert("latest", count.value());
        options.insert("mode", history == "仅建档" ? "仅建档" : "直接下载");
        options.remove("autoBookmark");
        if (history != "仅建档")
        {
            options.insert("autoBookmark", bookmark.choice());
        }
        options.insert("reviewDays", history != "仅建档" ? days->text().trimmed() : QString(""));
        if (history == "日期范围")
        {
            options.insert("begin", begin.date().toString(Qt::ISODate));
            options.insert("end", end.date().toString(Qt::ISODate));
        }
        output.apply(options);
        workers.apply(options);
        if (history != "仅建档" && !confirmNaming(&dialog, library, tasks, plan.source.root, options))
        {
            return;
        }
        const auto added = tasks.subscribe(plan, parsed.pages.keys());
        if (added < parsed.pages.size())
        {
            QMessageBox::information(&dialog, "订阅结果", QString("新增 %1 位，跳过已有订阅 %2 位。")
                .arg(added).arg(parsed.pages.size() - added));
        }
        dialog.accept();
    });
    save->setObjectName("saveSubscription");
    save->setEnabled(account.count());
    Style::setRole(*save, Style::Button::Primary);
    dialog.exec();
}
}
