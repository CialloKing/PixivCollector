#include "components/Views.h"
#include "Keys.h"
#include "Style.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QHeaderView>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace
{
struct Binding
{
    const char *name;
    const char *shortcut;
    bool reader = false;
};

constexpr Binding defaults[] =
{
    {"打开作品", "Return"}, {"快速预览", "Space"}, {"搜索", "Ctrl+F"}, {"设置", "Ctrl+,"},
    {"刷新", "Ctrl+R"}, {"全选", "Ctrl+A"}, {"复制文件", "Ctrl+C"}, {"复制链接", "Ctrl+Shift+C"},
    {"切换本地星标", "Ctrl+D"}, {"重命名", "F2"}, {"撤销", "Ctrl+Z"}, {"清除评分", "0"},
    {"1 星", "1"}, {"2 星", "2"}, {"3 星", "3"}, {"4 星", "4"}, {"5 星", "5"},
    {"返回", "Esc", true}, {"全屏", "F11", true}, {"上一页", "Left", true},
    {"下一页", "Right", true}, {"上一件", "PgUp", true}, {"下一件", "PgDown", true},
    {"随机", "R", true}, {"放映", "Space", true}, {"原尺寸", "1", true}, {"适应窗口", "0", true}
};

QKeySequence key(const Binding &binding, const QJsonObject &bindings)
{
    // 保留旧版为本地标记自定义的按键。
    const auto fallback = QString(binding.name) == "切换本地星标"
        ? bindings.value("切换收藏").toString(binding.shortcut) : QString(binding.shortcut);
    auto sequence = QKeySequence::fromString(bindings.value(binding.name).toString(fallback));
    if (sequence == QKeySequence(Qt::Key_Enter))
    {
        return QKeySequence(Qt::Key_Return);
    }
    return sequence;
}

class Handler final : public QObject
{
public:
    Handler(QWidget *owner, const QJsonObject &bindings, bool reading, std::function<void(QString)> invoke)
        : QObject(owner), owner_(owner), bindings_(bindings), reading_(reading), invoke_(std::move(invoke))
    {
        qApp->installEventFilter(this);
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() != QEvent::KeyPress || QApplication::activePopupWidget())
        {
            return false;
        }
        auto *widget = qobject_cast<QWidget *>(object);
        const auto editing = [](QWidget *target)
        {
            return qobject_cast<QLineEdit *>(target) || qobject_cast<QPlainTextEdit *>(target)
                || qobject_cast<QKeySequenceEdit *>(target);
        };
        // 模态窗口刚关闭时焦点可能尚未恢复，按键接收者仍应优先处理输入。
        if (!widget || widget->window() != owner_ || editing(widget) || editing(QApplication::focusWidget()))
        {
            return false;
        }
        auto *pressed = static_cast<QKeyEvent *>(event);
        const int code = pressed->key() == Qt::Key_Enter ? Qt::Key_Return : pressed->key();
        const QKeySequence sequence(QKeyCombination(pressed->modifiers() & ~Qt::KeypadModifier, Qt::Key(code)));
        for (const auto &binding : defaults)
        {
            if (binding.reader == reading_ && key(binding, bindings_) == sequence)
            {
                if (!pressed->isAutoRepeat() || reading_)
                {
                    invoke_(binding.name);
                }
                return true;
            }
        }
        return false;
    }

private:
    QWidget *owner_;
    const QJsonObject &bindings_;
    bool reading_;
    std::function<void(QString)> invoke_;
};
}

void Keys::install(QWidget *owner, const QJsonObject &bindings, bool reading, std::function<void(QString)> invoke)
{
    new Handler(owner, bindings, reading, std::move(invoke));
}

QString Keys::conflict(const QJsonObject &bindings)
{
    QMap<QString, QString> seen;
    for (const auto &binding : defaults)
    {
        const auto value = key(binding, bindings).toString();
        if (value.isEmpty())
        {
            return QString("请为“%1”设置按键").arg(binding.name);
        }
        const QString id = (binding.reader ? "阅读" : "图库") + value;
        if (seen.contains(id))
        {
            return QString("%1 同时分配给了“%2”和“%3”").arg(value, seen.value(id), binding.name);
        }
        seen.insert(id, binding.name);
    }
    return QString();
}

void Keys::edit(QWidget *parent, QJsonObject &bindings)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("快捷键");
    dialog.resize(480, 560);
    auto *layout = new QVBoxLayout(&dialog);
    auto *table = new QTableWidget(int(std::size(defaults)), 2);
    Style::setupTable(*table);
    table->setHorizontalHeaderLabels(QStringList() << "操作" << "按键");
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(table);
    QList<QKeySequenceEdit *> editors;
    for (const auto &binding : defaults)
    {
        const int i = int(editors.size());
        auto *editor = new QKeySequenceEdit(key(binding, bindings));
        editor->setMaximumSequenceLength(1);
        table->setItem(i, 0, new QTableWidgetItem(QString(binding.reader ? "阅读 · " : "图库 · ") + binding.name));
        table->setCellWidget(i, 1, editor);
        table->setRowHeight(i, editor->sizeHint().height() + 4);
        editors << editor;
    }
    auto *status = Style::label("同一作用域内的按键不能重复。", Style::Text::Note);
    layout->addWidget(status);
    auto *row = new QHBoxLayout;
    auto *reset = new QPushButton("恢复默认");
    auto *apply = new QPushButton("确定");
    row->addWidget(reset);
    row->addStretch();
    row->addWidget(apply);
    layout->addLayout(row);
    QObject::connect(reset, &QPushButton::clicked, &dialog, [&]()
    {
        for (int i = 0; i < editors.size(); ++i)
        {
            editors[i]->setKeySequence(QKeySequence(defaults[i].shortcut));
        }
    });
    QObject::connect(apply, &QPushButton::clicked, &dialog, [&]()
    {
        QJsonObject result;
        for (int i = 0; i < editors.size(); ++i)
        {
            result.insert(defaults[i].name, editors[i]->keySequence().toString());
        }
        auto error = conflict(result);
        if (error.isEmpty())
        {
            bindings = result;
            dialog.accept();
        }
        else
        {
            status->setText(error);
        }
    });
    dialog.exec();
}
