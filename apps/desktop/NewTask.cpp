#include "components/Feedback.h"
#include "DownloadForms.h"
#include "download/Input.h"
#include "image/Convert.h"
#include "Style.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDialog>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>

namespace
{
QString textFor(const QJsonObject &input);

class InputBox final : public QPlainTextEdit
{
public:
    QString file;
    void load(const QString &path)
    {
        QFile source(path);
        const auto ext = QFileInfo(path).suffix().toLower();
        const int limit = ext == "json" ? 64 << 20 : 4 << 20;
        if ((ext != "csv" && ext != "txt" && ext != "json") || !source.open(QIODevice::ReadOnly) || source.size() > limit)
        {
            throw std::invalid_argument("请选择 UTF-8 TXT、CSV（最大 4 MiB）或作品 JSON（最大 64 MiB）。");
        }
        const auto bytes = source.read(limit + 1);
        if (bytes.size() > limit || source.error() != QFile::NoError)
        {
            throw std::invalid_argument("清单读取不完整或过大。");
        }
        if (!bytes.isValidUtf8())
        {
            throw std::invalid_argument("请使用 UTF-8 编码的清单。");
        }
        const auto text = QString::fromUtf8(bytes);
        if (ext == "json")
        {
            // 大文件只把有效的 PID 和页号放进编辑框，不渲染整份抓取资料。
            const auto parsed = parseInput(text);
            if (parsed.pages.isEmpty())
            {
                throw std::invalid_argument("未找到可导入的 PixivBatchDownloader 图像作品。");
            }
            if (!parsed.messages.isEmpty() && !Style::confirm(this, "检查抓取结果",
                parsed.messages.mid(0, 5).join('\n') + QString("\n跳过 %1 项，导入 %2 件作品？")
                    .arg(parsed.messages.size()).arg(parsed.pages.size())))
            {
                return;
            }
            setPlainText(textFor(parsed.pages));
        }
        else
        {
            setPlainText(text);
        }
        file = QFileInfo(path).canonicalFilePath();
    }

protected:
    bool canInsertFromMimeData(const QMimeData *mime) const override
    {
        return mime->hasUrls() || QPlainTextEdit::canInsertFromMimeData(mime);
    }

    void insertFromMimeData(const QMimeData *mime) override
    {
        const auto urls = mime->urls();
        if (urls.size() == 1 && urls.first().isLocalFile())
        {
            try
            {
                load(urls.first().toLocalFile());
            }
            catch (const std::exception &e)
            {
                QMessageBox::warning(this, "未读取清单", QString::fromUtf8(e.what()));
            }
            return;
        }
        QPlainTextEdit::insertFromMimeData(mime);
    }
};

QString textFor(const QJsonObject &input)
{
    QStringList lines;
    for (auto it = input.begin(); it != input.end(); ++it)
    {
        if (it.value().toArray().isEmpty())
        {
            lines << it.key();
        }
        for (const auto &page : it.value().toArray())
        {
            lines << it.key() + "," + QString::number(page.toInt());
        }
    }
    return lines.join('\n');
}

QString sampleName(const QString &pattern)
{
    auto work = decode(R"({"artistName":"画师","artistId":"99","pageCount":2,"id":"12345","title":"星空"})");
    const auto page = decode(R"({"page":0,"ext":"png"})");
    const auto today = QDate::currentDate().toString(Qt::ISODate);
    try
    {
        return targetName(pattern, work, page, today);
    }
    catch (const std::invalid_argument &)
    {
        work.insert("pageCount", 1);
        return targetName(pattern, work, page, today) + "（仅适用于单页）";
    }
}
}

bool DownloadForms::confirmNaming(QWidget *parent, Library &library, Tasks &tasks, qint64 root,
    const QJsonObject &options)
{
    const auto pattern = options.value("pattern").toString(legacyPattern);
    const auto key = tasks.namingKey(root, pattern);
    if (tasks.setting(key) == "1")
    {
        return true;
    }
    Query path(library.database(), "SELECT path FROM library_root WHERE id=?", root);
    path.next();
    const auto base = path.text();
    path.next();
    const auto message = QString("归档目录\n%1\n\n命名模板\n%2\n\n作品示例\n%3\n\n确认在此目录按以上规则保存？")
        .arg(base, pattern, QDir(base).filePath(sampleName(pattern)));
    if (!Style::confirm(parent, "确认目录结构与命名规则", message))
    {
        return false;
    }
    tasks.save(key, "1");
    tasks.save("pattern/" + QString::number(root), pattern);
    return true;
}

DownloadForms::WorkerField::WorkerField(Library &library, QComboBox &primary, const QJsonObject &last)
    : primary_(primary)
{
    setObjectName("workers");
    setPopupMode(QToolButton::InstantPopup);
    setMenu(new QMenu(this));
    setToolTip("列表由绑定账号读取，勾选的账号参与作品详情和原图分工。每个 PID 固定使用一个账号，所有账号共用作品频率和带宽上限。");
    for (const auto &account : library.accounts().list())
    {
        const bool live = library.accounts().active(library.accounts().session(account.uid));
        auto *item = menu()->addAction(account.label() + (live ? "" : " · 等待登录"));
        item->setData(account.uid);
        item->setCheckable(true);
        item->setChecked(last.value("workers").toArray().contains(account.uid));
    }
    const auto update = [this]()
    {
        int count = 1;
        for (auto *item : menu()->actions())
        {
            item->setEnabled(item->data() != primary_.currentData());
            count += item->isEnabled() && item->isChecked();
        }
        setText(count > 1 ? QString("%1 个账号分工").arg(count) : "添加分工账号");
    };
    QObject::connect(menu(), &QMenu::triggered, this, update);
    QObject::connect(&primary, &QComboBox::currentIndexChanged, this, update);
    update();
}

void DownloadForms::WorkerField::apply(QJsonObject &options) const
{
    QJsonArray workers;
    for (auto *item : menu()->actions())
    {
        if (isEnabled() && item->isChecked() && item->data() != primary_.currentData())
        {
            workers.append(item->data().toString());
        }
    }
    if (!workers.isEmpty())
    {
        options.insert("workers", workers);
    }
    else
    {
        options.remove("workers");
    }
}

DownloadForms::AnimationFields::AnimationFields(const QJsonObject &options)
    : embed("将帧时间表 animation.json 写入 ZIP")
{
    auto *column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    embed.setObjectName("embedTimeline");
    embed.setChecked(options.value("embedTimeline").toBool(true));
    embed.setToolTip("新下载的 ZIP 包含原帧、毫秒延时和作品信息。关闭后原样保存 ZIP。独立帧表始终保留。");
    column->addWidget(&embed);
    auto *row = new QHBoxLayout;
    row->addWidget(Style::label("同时转换", Style::Text::Note));
    const auto selected = options.value("ugoiraFormats").toArray();
    for (const auto &type : Ugoira::conversionFormats())
    {
        const auto name = type == "gif" ? QString("GIF（最高画质）") : type == "webp" ? QString("WebP")
            : type == "webm" ? QString("WebM") : type.toUpper();
        auto *field = new QCheckBox(name);
        field->setObjectName("ugoira_" + type);
        field->setProperty("format", type);
        field->setChecked(selected.contains(type));
        field->setToolTip(type == "gif" ? "保留原分辨率，逐帧生成最多 256 色的调色板并使用 Sierra 抖动。"
            : "可多选。成品与 ZIP 同名，保留原包，不覆盖同名文件。");
        formats << field;
        row->addWidget(field);
    }
    row->addStretch();
    column->addLayout(row);
}

void DownloadForms::AnimationFields::apply(QJsonObject &options) const
{
    QJsonArray selected;
    for (const auto *field : formats)
    {
        if (field->isChecked())
        {
            selected.append(field->property("format").toString());
        }
    }
    options.insert("embedTimeline", embed.isChecked());
    options.insert("ugoiraFormats", selected);
}

DownloadForms::OutputFields::OutputFields(QFormLayout *form, QComboBox &root, Tasks &tasks, const QJsonObject &last)
    : json("元数据 JSON"), txt("简介 TXT"), animation(last)
{
    pattern.setObjectName("downloadPattern");
    pattern.setToolTip("支持 {user}、{user_id}、{id_num}、{title}、{p_num}、{id} 等。用 / 建立目录，自动补扩展名。");
    form->addRow("命名模板", &pattern);
    auto *sample = Style::label("", Style::Text::Note);
    sample->setTextFormat(Qt::PlainText);
    sample->setWordWrap(true);
    form->addRow("路径示例", sample);
    QObject::connect(&pattern, &QLineEdit::textChanged, sample, [sample](const QString &value)
    {
        try
        {
            sample->setText(sampleName(value));
        }
        catch (const std::exception &e)
        {
            sample->setText(QString::fromUtf8(e.what()));
        }
    });
    if (last.contains("pattern"))
    {
        pattern.setText(last.value("pattern").toString());
    }
    else
    {
        const auto load = [this, &tasks, &root]()
        {
            const auto saved = tasks.setting("pattern/" + root.currentData().toString());
            pattern.setText(saved.isEmpty() ? defaultPattern : saved);
        };
        QObject::connect(&root, &QComboBox::currentIndexChanged, &pattern, load);
        load();
    }
    auto *row = new QHBoxLayout;
    json.setChecked(last.value("sidecar").toBool(true));
    txt.setChecked(last.value("description").toBool());
    row->addWidget(&json);
    row->addWidget(&txt);
    row->addWidget(Style::label("作品资料始终入库", Style::Text::Note));
    row->addStretch();
    form->addRow("另存文件", row);
    form->addRow("动图下载", &animation);
}

void DownloadForms::OutputFields::enable(bool enabled)
{
    pattern.setEnabled(enabled);
    json.setEnabled(enabled);
    txt.setEnabled(enabled);
    animation.setEnabled(enabled);
}

void DownloadForms::OutputFields::apply(QJsonObject &options) const
{
    if (pattern.isEnabled())
    {
        sampleName(pattern.text().trimmed());
    }
    options.insert("pattern", pattern.text().trimmed());
    options.insert("sidecar", json.isChecked());
    options.insert("description", txt.isChecked());
    animation.apply(options);
}

qint64 DownloadForms::create(QWidget *parent, Library &library, Tasks &tasks, Run previous)
{
    QDialog dialog(parent);
    dialog.setObjectName("newTask");
    dialog.setWindowTitle(previous.id ? "重新执行 · 新运行" : "新建 Pixiv 任务");
    auto *column = new QVBoxLayout(&dialog);
    auto *form = scrollForm(dialog, column, QSize(730, 680));
    QComboBox account, entry, root, mode, order, kind, visibility;
    for (const auto &item : library.accounts().list())
    {
        const bool active = library.accounts().active(library.accounts().session(item.uid));
        account.addItem(item.label() + (active ? " · 已验证" : " · 等待登录"), item.uid);
        if (previous.uid.isEmpty() ? item.selected : item.uid == previous.uid)
        {
            account.setCurrentIndex(account.count() - 1);
        }
    }
    const auto &last = previous.options;
    if (!account.count())
    {
        account.setPlaceholderText("请先从主窗口添加账号");
    }
    entry.addItems(QStringList() << "作品" << "画师" << "搜索" << "排行" << "收藏" << "关注" << "关注新作");
    entry.setCurrentText(previous.entry == "清单" ? "作品" : previous.entry);
    WorkerField workers(library, account, last);
    auto *accounts = new QHBoxLayout;
    accounts->addWidget(&account, 1);
    accounts->addWidget(&workers);
    form->addRow("绑定账号", accounts);
    auto *source = new QHBoxLayout;
    source->addWidget(&entry, 1);
    form->addRow("入口", source);
    InputBox input;
    input.setObjectName("taskInput");
    input.setMaximumHeight(100);
    input.setPlainText(last.contains("input") ? textFor(last.value("input").toObject()) : last.value("query").toString());
    QObject::connect(&input, &InputBox::textChanged, &dialog, [&]()
    {
        input.file.clear();
    });
    auto *file = action(source, "打开清单", [&]()
    {
        const auto name = QFileDialog::getOpenFileName(&dialog, "读取清单", QString(), "清单 (*.txt *.csv *.json)");
        if (!name.isEmpty())
        {
            input.load(name);
        }
    });
    form->addRow("编号或条件", &input);
    QSpinBox first, limit;
    first.setRange(1, 1000000);
    first.setValue(last.value("first").toInt(1));
    first.setPrefix("从第 ");
    first.setSuffix(" 名");
    limit.setRange(0, 1000000);
    limit.setValue(last.value("limit").toInt());
    limit.setSpecialValueText("全部可用");
    QLineEdit begin, end, date;
    begin.setPlaceholderText("起始 YYYY-MM-DD");
    end.setPlaceholderText("截止 YYYY-MM-DD");
    date.setPlaceholderText("榜单日期 YYYY-MM-DD");
    begin.setText(last.value("begin").toString());
    end.setText(last.value("end").toString());
    date.setText(last.value("date").toString(QDate::currentDate().addDays(-2).toString(Qt::ISODate)));
    visibility.addItem("公开", "show");
    visibility.addItem("非公开", "hide");
    visibility.setCurrentIndex(qMax(0, visibility.findData(last.value("visibility").toString())));
    order.addItem("最新", "date_d");
    order.addItem("最早", "date");
    order.addItem("热门（需权限）", "popular_d");
    order.setCurrentIndex(qMax(0, order.findData(last.value("sort").toString())));
    auto *range = new QHBoxLayout;
    range->addWidget(&first);
    range->addWidget(&limit);
    range->addWidget(&begin);
    range->addWidget(&end);
    range->addWidget(&date);
    form->addRow("选取范围", range);
    source->addWidget(&kind);
    source->addWidget(&order);
    source->addWidget(&visibility);
    auto *hint = Style::label("", Style::Text::Note);
    hint->setWordWrap(true);
    form->addRow(hint);
    const auto update = [&]()
    {
        const auto name = entry.currentText();
        const bool rank = name == "排行";
        const bool search = name == "搜索";
        const bool artist = name == "画师";
        const bool list = name == "收藏" || name == "关注";
        workers.setEnabled(!list && name != "关注新作");
        file->setVisible(name == "作品");
        form->setRowVisible(&input, !rank && name != "关注新作");
        input.setPlaceholderText(artist ? "画师 UID 或主页，每行一位" : search ? "输入标签表达式"
            : list ? "标签（可留空）" : "每行一个作品 ID 或链接，可拖入 TXT、CSV 或 PixivBatchDownloader JSON。指定页示例  12345,0");
        kind.setVisible(search || rank);
        kind.clear();
        if (rank)
        {
            kind.addItems(QStringList() << "daily" << "weekly" << "monthly" << "rookie" << "original");
        }
        else
        {
            kind.addItems(QStringList() << "artworks" << "illustrations" << "manga");
        }
        kind.setCurrentText(last.value("type").toString());
        order.setVisible(search);
        visibility.setVisible(list);
        form->labelForField(range)->setVisible(name != "作品" && name != "关注");
        first.setVisible(rank);
        date.setVisible(rank);
        begin.setVisible(artist || search);
        end.setVisible(artist || search);
        limit.setVisible(name != "作品" && name != "关注");
        limit.setPrefix(rank ? "至 " : "前 ");
        limit.setSuffix(rank ? " 名" : " 件");
        hint->setText(name == "关注" ? "仅列出可见画师。在下载管理勾选后，另建画师任务补历史。"
            : name == "关注新作" ? "按动态页向后读取，不能代表画师全部历史。"
            : "手动任务默认预览。数量、大小与可见范围将在站点返回后核对。");
        mode.setEnabled(name != "关注");
        root.setEnabled(name != "关注" && mode.currentText() != "仅建档");
    };
    mode.addItems(QStringList() << "预览" << "直接下载" << "仅建档");
    mode.setCurrentText(last.value("mode").toString());
    mode.setObjectName("taskMode");
    for (const auto &item : library.roots())
    {
        root.addItem(item.path + (item.online ? "" : " · 离线"), item.id);
        if (previous.root ? item.id == previous.root : item.writable)
        {
            root.setCurrentIndex(root.count() - 1);
        }
    }
    root.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    root.setPlaceholderText("请先添加归档目录");
    form->addRow("执行方式", &mode);
    form->addRow("归档目录", &root);
    OutputFields output(form, root, tasks, last);
    auto *actions = new QHBoxLayout;
    auto preset = last.value("filter").toObject();
    QPushButton *filter = action(actions, preset.isEmpty() ? "添加筛选" : "编辑筛选", [&]()
    {
        preset = filters(&dialog, tasks, preset);
        filter->setText(preset.isEmpty() ? "添加筛选" : "编辑筛选");
    });
    actions->addStretch();
    form->addRow(actions);
    auto *days = reviewField(form, last);
    column->addStretch();
    auto *bottom = new QHBoxLayout;
    column->addLayout(bottom);
    bottom->addStretch();
    action(bottom, "取消", [&]()
    {
        dialog.reject();
    });
    qint64 created = 0;
    auto *submit = action(bottom, "创建任务", [&]()
    {
        const auto uid = account.currentData().toString();
        const auto name = entry.currentText();
        const auto text = input.toPlainText().trimmed();
        QJsonObject options;
        options.insert("mode", mode.currentText());
        output.apply(options);
        workers.apply(options);
        options.insert("filter", preset);
        options.insert("reviewDays", days->text().trimmed());
        if (name == "作品" || name == "画师")
        {
            const bool artists = name == "画师";
            const auto parsed = parseInput(input.toPlainText(), artists);
            if (parsed.pages.isEmpty())
            {
                throw std::invalid_argument(("未识别有效编号。\n" + parsed.messages.mid(0, 12).join('\n')).toStdString());
            }
            if (!parsed.messages.isEmpty())
            {
                QMessageBox review(QMessageBox::Question, "检查清单",
                    parsed.messages.mid(0, 8).join('\n') + QString("\n共 %1 条提示，继续处理 %2 个有效编号？")
                        .arg(parsed.messages.size()).arg(parsed.pages.size()), QMessageBox::Yes | QMessageBox::No, &dialog);
                review.setDetailedText(parsed.messages.join('\n'));
                if (review.exec() != QMessageBox::Yes)
                {
                    return;
                }
            }
            if (!artists)
            {
                options.insert("input", parsed.pages);
                if (!input.file.isEmpty())
                {
                    options.insert("file", input.file);
                }
            }
        }
        if (name == "画师" || name == "搜索")
        {
            if ((!begin.text().isEmpty() && !QDate::fromString(begin.text(), Qt::ISODate).isValid())
                || (!end.text().isEmpty() && !QDate::fromString(end.text(), Qt::ISODate).isValid())
                || (!end.text().isEmpty() && begin.text() > end.text()))
            {
                throw std::invalid_argument("请检查起止日期。");
            }
            options.insert("begin", begin.text());
            options.insert("end", end.text());
        }
        if (name == "排行")
        {
            if (!QDate::fromString(date.text(), Qt::ISODate).isValid() || (limit.value() && first.value() > limit.value()))
            {
                throw std::invalid_argument("请检查榜单日期与名次范围。");
            }
            options.insert("date", date.text());
            options.insert("first", first.value());
        }
        if (name == "排行" || name == "搜索")
        {
            options.insert("type", kind.currentText());
            options.insert("sort", order.currentData().toString());
        }
        if (name == "关注" || name == "收藏")
        {
            options.insert("visibility", visibility.currentData().toString());
        }
        if (name == "搜索" || name == "收藏" || name == "关注")
        {
            options.insert("query", text);
        }
        if (limit.isVisible())
        {
            options.insert("limit", limit.value());
        }
        if (name != "关注" && mode.currentText() == "直接下载"
            && !confirmNaming(&dialog, library, tasks, root.currentData().toLongLong(), options))
        {
            return;
        }
        const auto submitOne = [&](const QString &source)
        {
            options.remove("previous");
            const auto scope = [](QJsonObject obj)
            {
                const QStringList general =
                {
                    "mode","pattern","file","today","sidecar","description","priority","rate","previous","reviewDays",
                    "embedTimeline","ugoiraFormats"
                };
                for (const auto &key : general)
                {
                    obj.remove(key);
                }
                return obj;
            };
            if (previous.id && uid == previous.uid && source == previous.entry && scope(options) == scope(last))
            {
                options.insert("previous", previous.id);
            }
            created = tasks.create(source, uid, root.currentData().toLongLong(), options);
        };
        if (name == "画师")
        {
            for (const auto &artist : parseInput(text, true).pages.keys())
            {
                options.insert("query", artist);
                submitOne(name);
            }
        }
        else
        {
            submitOne(name == "作品" && (!input.file.isEmpty() || previous.entry == "清单") ? "清单" : name);
        }
        dialog.accept();
    });
    submit->setObjectName("submitTask");
    Style::setRole(*submit, Style::Button::Primary);
    submit->setDefault(true);
    submit->setEnabled(account.count() > 0);
    QObject::connect(&entry, &QComboBox::currentIndexChanged, &dialog, update);
    const auto updateOutput = [&]()
    {
        root.setEnabled(entry.currentText() != "关注" && mode.currentText() != "仅建档");
        output.enable(root.isEnabled());
    };
    QObject::connect(&mode, &QComboBox::currentIndexChanged, &dialog, updateOutput);
    QObject::connect(&entry, &QComboBox::currentIndexChanged, &dialog, updateOutput);
    update();
    updateOutput();
    dialog.exec();
    return created;
}
