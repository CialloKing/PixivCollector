#include "DownloadForms.h"
#include "filter/Rules.h"
#include "Style.h"

#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QTreeWidget>

namespace DownloadForms
{
namespace
{
void append(QTreeWidgetItem *parent, const QJsonObject &node)
{
    auto *item = new QTreeWidgetItem(parent);
    auto condition = node;
    const auto children = condition.take("children").toArray();
    const auto field = condition.value("field").toString();
    item->setData(0, Qt::UserRole, condition);
    item->setText(0, field.isEmpty() ? condition.value("op").toString()
        : Rules::fields().value(field) + "  " + condition.value("op").toString() + "  " + condition.value("value").toString());
    for (const auto &child : children)
    {
        append(item, child.toObject());
    }
    item->setExpanded(true);
    item->treeWidget()->setCurrentItem(item);
}

QJsonObject read(QTreeWidgetItem *item)
{
    auto condition = item->data(0, Qt::UserRole).toJsonObject();
    if (item->childCount())
    {
        QJsonArray children;
        for (int i = 0; i < item->childCount(); ++i)
        {
            children.append(read(item->child(i)));
        }
        condition.insert("children", children);
    }
    return condition;
}

struct ProxyFields
{
    QComboBox *mode = new QComboBox;
    QLineEdit *host = new QLineEdit;
    QSpinBox *port = new QSpinBox;
    QLineEdit *user = new QLineEdit;
    QLineEdit *password = new QLineEdit;

    void add(QFormLayout *form, const QString &title, const QNetworkProxy &proxy, bool source)
    {
        auto *row = new QHBoxLayout;
        mode->addItem(source ? "继承全局" : "系统代理", int(QNetworkProxy::DefaultProxy));
        mode->addItem("直连", int(QNetworkProxy::NoProxy));
        mode->addItem("HTTP", int(QNetworkProxy::HttpProxy));
        mode->addItem("SOCKS5", int(QNetworkProxy::Socks5Proxy));
        mode->setCurrentIndex(qMax(0, mode->findData(int(proxy.type()))));
        host->setPlaceholderText("服务器");
        host->setText(proxy.hostName());
        port->setRange(1, 65535);
        port->setValue(proxy.port() ? proxy.port() : 1080);
        user->setPlaceholderText("用户名");
        user->setText(proxy.user());
        password->setEchoMode(QLineEdit::Password);
        password->setPlaceholderText("密码");
        password->setText(proxy.password());
        // 端口控件的建议宽度会挤掉地址和认证提示，按当前字号给文本框留足空间。
        for (auto *field : {host, user, password})
        {
            field->setMinimumWidth(field->fontMetrics().horizontalAdvance(field->placeholderText()) + 36);
        }
        row->addWidget(mode);
        row->addWidget(host, 2);
        row->addWidget(port);
        row->addWidget(user, 1);
        row->addWidget(password, 1);
        form->addRow(title, row);
    }

    QNetworkProxy value() const
    {
        const auto type = QNetworkProxy::ProxyType(mode->currentData().toInt());
        if (mode->currentIndex() < 2)
        {
            return QNetworkProxy(type);
        }
        if (host->text().trimmed().isEmpty() || host->text().contains('@') || host->text().contains('/'))
        {
            throw std::invalid_argument("请填写代理服务器主机名或 IP，认证信息单独填写。");
        }
        return QNetworkProxy(type, host->text().trimmed(), quint16(port->value()), user->text(), password->text());
    }
};
}

QJsonObject filters(QWidget *parent, Tasks &tasks, const QJsonObject &initial)
{
    QDialog dialog(parent);
    dialog.setObjectName("downloadFilters");
    dialog.setWindowTitle("下载筛选");
    dialog.resize(690, 470);
    auto *column = new QVBoxLayout(&dialog);
    auto *top = new QHBoxLayout;
    column->addLayout(top);
    QComboBox presets;
    presets.setEditable(true);
    presets.lineEdit()->setPlaceholderText("输入预设名称");
    auto saved = decode(tasks.setting("filters"));
    presets.addItems(saved.keys());
    top->addWidget(&presets, 1);
    QComboBox mode;
    mode.addItems(Rules::modes());
    QTreeWidget tree;
    tree.setHeaderLabel("选中分组后添加条件。未设置时保留全部作品");
    column->addWidget(&tree, 1);
    auto *root = tree.invisibleRootItem();
    const auto load = [&](const QJsonObject &preset)
    {
        Rules::validate(preset);
        tree.clear();
        mode.setCurrentText(preset.value("mode").toString("任一页"));
        if (!preset.isEmpty())
        {
            append(root, preset.value("rule").toObject());
        }
    };
    const auto current = [&]()
    {
        QJsonObject result;
        if (root->childCount())
        {
            result.insert("schemaVersion", 1);
            result.insert("mode", mode.currentText());
            result.insert("rule", read(root->child(0)));
            Rules::validate(result);
        }
        return result;
    };
    load(initial);
    action(top, "载入", [&]()
    {
        load(saved.value(presets.currentText()).toObject());
    });
    action(top, "保存副本", [&]()
    {
        const auto name = presets.currentText().trimmed();
        if (name.isEmpty() || saved.contains(name))
        {
            throw std::invalid_argument("请填写新的预设名称。");
        }
        saved.insert(name, current());
        tasks.save("filters", encode(saved));
        presets.addItem(name);
    });
    action(top, "导入", [&]()
    {
        QFile file(QFileDialog::getOpenFileName(&dialog, "导入预设", QString(), "JSON (*.json)"));
        if (!file.fileName().isEmpty())
        {
            if (!file.open(QIODevice::ReadOnly) || file.size() > 256 * 1024)
            {
                throw std::runtime_error("文件不可读或超过 256 KiB。");
            }
            const auto obj = decode(QString::fromUtf8(file.readAll()));
            if (obj.isEmpty())
            {
                throw std::invalid_argument("预设 JSON 无效。");
            }
            load(obj);
        }
    });
    action(top, "导出", [&]()
    {
        const auto data = encode(current()).toUtf8();
        QSaveFile file(QFileDialog::getSaveFileName(&dialog, "导出预设", QString(), "JSON (*.json)"));
        if (!file.fileName().isEmpty()
            && (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()))
        {
            throw std::runtime_error("预设保存失败。");
        }
    });
    const auto add = [&](const QJsonObject &node)
    {
        auto *item = tree.currentItem();
        if (item && item->data(0, Qt::UserRole).toJsonObject().contains("field"))
        {
            item = item->parent();
        }
        if (!item && root->childCount())
        {
            throw std::invalid_argument("请先建立 AND、OR 或 NOT 分组，再添加多个条件。");
        }
        append(item ? item : root, node);
    };
    auto *groups = new QHBoxLayout;
    column->addLayout(groups);
    groups->addWidget(&mode);
    groups->addStretch();
    const QStringList operators =
    {
        "AND", "OR", "NOT"
    };
    for (const auto &op : operators)
    {
        action(groups, "+ " + op, [&, op]()
        {
            QJsonObject node;
            node.insert("op", op);
            add(node);
        });
    }
    action(groups, "移除", [&]()
    {
        delete tree.currentItem();
    });
    action(groups, "清空", [&]()
    {
        tree.clear();
    });
    auto *condition = new QHBoxLayout;
    column->addLayout(condition);
    QComboBox field, op;
    for (auto it = Rules::fields().begin(); it != Rules::fields().end(); ++it)
    {
        field.addItem(it.value(), it.key());
    }
    op.addItems(Rules::operators());
    QLineEdit value;
    value.setPlaceholderText("数值、日期、文字或英文逗号分隔的词");
    condition->addWidget(&field);
    condition->addWidget(&op);
    condition->addWidget(&value, 1);
    action(condition, "添加条件", [&]()
    {
        QJsonObject node;
        node.insert("field", field.currentData().toString());
        node.insert("op", op.currentText());
        node.insert("value", value.text());
        add(node);
    });
    auto *bottom = new QHBoxLayout;
    column->addLayout(bottom);
    bottom->addWidget(Style::label("AI 用 true / false / unknown。缺失数值保留为待判断。", Style::Text::Note));
    bottom->addStretch();
    auto result = initial;
    action(bottom, "应用", [&]()
    {
        result = current();
        dialog.accept();
    });
    dialog.exec();
    return result;
}

void configureWorkSpeed(QDoubleSpinBox &field, double value)
{
    field.setDecimals(1);
    field.setRange(0.1, 12);
    field.setSingleStep(0.5);
    field.setValue(value);
    field.setSuffix(" 件 / 分钟");
}

void network(QWidget *parent, Engine &engine, const Run &run)
{
    QDialog dialog(parent);
    dialog.setObjectName("downloadNetwork");
    dialog.setWindowTitle("下载与网络");
    auto *form = new QFormLayout(&dialog);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    const auto number = [&](const QString &label, int value, int minimum, int maximum)
    {
        auto *field = new QSpinBox;
        field->setRange(minimum, maximum);
        field->setValue(value);
        form->addRow(label, field);
        return field;
    };
    auto &tasks = engine.tasks;
    QDoubleSpinBox speed;
    speed.setObjectName("downloadSpeed");
    configureWorkSpeed(speed, tasks.downloadSpeed());
    auto *pace = new QHBoxLayout;
    auto *estimate = Style::label("", Style::Text::Note);
    estimate->setObjectName("downloadInterval");
    pace->addWidget(&speed);
    pace->addWidget(estimate, 1);
    form->addRow("作品下载频率", pace);
    form->addRow(Style::label("所有账号合计，读取详情和下载原图分别计时。多页只算一件，复用原图不占下载名额。", Style::Text::Note));
    auto *parallel = number("并行任务", tasks.networkValue("parallelTasks", 2), 1, 8);
    auto *files = number("并行原图", tasks.networkValue("parallelFiles", 1), 1, 12);
    auto *interval = number("资料请求间隔（秒）", tasks.networkValue("requestInterval", 3), 1, 3600);
    auto *fileInterval = number("原图启动间隔（秒）", tasks.networkValue("fileInterval", 5), 1, 3600);
    const auto recalculate = [&]()
    {
        const auto seconds = qMax(workInterval(speed.value()) / 1000.0, double(fileInterval->value()));
        estimate->setText(QString("新作品至少间隔 %1 秒").arg(seconds, 0, 'f', 1));
    };
    QObject::connect(&speed, &QDoubleSpinBox::valueChanged, &dialog, recalculate);
    QObject::connect(fileInterval, &QSpinBox::valueChanged, &dialog, recalculate);
    recalculate();
    auto *global = number("总带宽上限（KiB/s）", tasks.networkValue("rate", 0), 0, 1000000);
    global->setObjectName("downloadBandwidth");
    global->setSpecialValueText("不限速");
    auto *rate = number("所选任务带宽上限（KiB/s）", run.rate, 0, 1000000);
    rate->setSpecialValueText("跟随全局");
    form->addRow(Style::label("带宽填 0 取消对应上限。调整带宽不会改变作品下载频率。", Style::Text::Note));
    auto *priority = number("所选优先级（0 低，2 高）", run.priority, 0, 2);
    rate->setEnabled(run.id != 0);
    priority->setEnabled(run.id != 0);
    ProxyFields general, pixiv;
    general.add(form, "全局代理", engine.globalProxy, false);
    pixiv.add(form, "Pixiv 原图", engine.pixivProxy, true);
    form->addRow(Style::label("代理认证仅本次运行有效。登录和站点列表使用 WebView2 的系统网络。", Style::Text::Note));
    auto *buttons = new QHBoxLayout;
    form->addRow(buttons);
    buttons->addStretch();
    action(buttons, "应用", [&]()
    {
        engine.updateNetwork(general.value(), pixiv.value());
        tasks.save("downloadSpeed", QString::number(speed.value()));
        tasks.save("parallelTasks", QString::number(parallel->value()));
        tasks.save("parallelFiles", QString::number(files->value()));
        tasks.save("rate", QString::number(global->value()));
        tasks.save("requestInterval", QString::number(interval->value()));
        tasks.save("fileInterval", QString::number(fileInterval->value()));
        tasks.tune(run.id, priority->value(), rate->value());
        dialog.accept();
    }, Style::Button::Primary);
    dialog.exec();
}
}
