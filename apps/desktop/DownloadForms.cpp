#include "DownloadForms.h"
#include "filter/Rules.h"
#include "Style.h"

#include <QComboBox>
#include <QDialog>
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
QPushButton *action(QLayout *row, const QString &name, const std::function<void()> &callback)
{
    auto *button = new QPushButton(name);
    row->addWidget(button);
    QObject::connect(button, &QPushButton::clicked, button, [button, callback]()
    {
        try
        {
            callback();
        }
        catch (const std::exception &e)
        {
            QMessageBox::warning(button->window(), "操作未完成", QString::fromUtf8(e.what()));
        }
    });
    return button;
}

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
        row->addWidget(mode);
        row->addWidget(host);
        row->addWidget(port);
        row->addWidget(user);
        row->addWidget(password);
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
    bottom->addWidget(Style::label("AI 用 true / false / unknown。缺失数值保留为待判断。", "note"));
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

void network(QWidget *parent, Engine &engine, const Run &run)
{
    QDialog dialog(parent);
    dialog.setObjectName("downloadNetwork");
    dialog.setWindowTitle("下载与网络");
    auto *form = new QFormLayout(&dialog);
    const auto number = [&](const QString &label, int value, int minimum, int maximum)
    {
        auto *field = new QSpinBox;
        field->setRange(minimum, maximum);
        field->setValue(value);
        form->addRow(label, field);
        return field;
    };
    auto &tasks = engine.tasks;
    auto *parallel = number("并行任务", tasks.setting("parallelTasks").isEmpty() ? 2 : tasks.setting("parallelTasks").toInt(), 1, 8);
    auto *files = number("并行原图", tasks.setting("parallelFiles").isEmpty() ? 3 : tasks.setting("parallelFiles").toInt(), 1, 12);
    auto *global = number("总限速（KiB/s，0 不限）", tasks.setting("rate").toInt(), 0, 1000000);
    auto *rate = number("所选任务限速（KiB/s）", run.rate, 0, 1000000);
    auto *priority = number("所选优先级（0 低，2 高）", run.priority, 0, 2);
    rate->setEnabled(run.id != 0);
    priority->setEnabled(run.id != 0);
    ProxyFields general, pixiv;
    general.add(form, "全局代理", engine.globalProxy, false);
    pixiv.add(form, "Pixiv 原图", engine.pixivProxy, true);
    form->addRow(Style::label("代理认证仅本次运行有效。登录和站点列表使用 WebView2 的系统网络。", "note"));
    auto *buttons = new QHBoxLayout;
    form->addRow(buttons);
    buttons->addStretch();
    action(buttons, "应用", [&]()
    {
        engine.updateNetwork(general.value(), pixiv.value());
        tasks.save("parallelTasks", QString::number(parallel->value()));
        tasks.save("parallelFiles", QString::number(files->value()));
        tasks.save("rate", QString::number(global->value()));
        tasks.tune(run.id, priority->value(), rate->value());
        dialog.accept();
    });
    dialog.exec();
}
}
