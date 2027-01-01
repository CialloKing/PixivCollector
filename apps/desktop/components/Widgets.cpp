#include "Widgets.h"
#include "Theme.h"

#include <QLayout>
#include <QMessageBox>
#include <QMetaEnum>
#include <QStyle>

namespace
{
template<typename Role>
void assignRole(QWidget &widget, Role role)
{
    // objectName 留给快捷键和功能定位，已显示的控件改角色时需重新匹配 QSS。
    const auto key = QMetaEnum::fromType<Role>().valueToKey(static_cast<int>(role));
    widget.setProperty("role", QString::fromLatin1(key).toLower());
    if (widget.testAttribute(Qt::WA_WState_Polished))
    {
        widget.style()->unpolish(&widget);
        widget.style()->polish(&widget);
        widget.updateGeometry();
        widget.update();
    }
}
}

namespace Style
{
void setRole(QLabel &label, Text role)
{
    assignRole(label, role);
}

void setRole(QPushButton &button, Button role)
{
    assignRole(button, role);
    refreshIcon(button);
}

QLabel *label(const QString &text, Text role)
{
    auto *result = new QLabel;
    // 作品名、画师名和路径可能含有看起来像 HTML 的文字。
    result->setTextFormat(Qt::PlainText);
    result->setText(text);
    setRole(*result, role);
    return result;
}

QPushButton *button(const QString &name, const QString &icon, Button role)
{
    auto *result = new QPushButton(role == Button::Icon ? QString() : name);
    if (!icon.isEmpty())
    {
        result->setProperty("glyph", icon);
        result->setToolTip(name);
    }
    result->setAccessibleName(name);
    setRole(*result, role);
    return result;
}

QPushButton *action(QLayout *row, const QString &name, const std::function<void()> &callback, Button role)
{
    auto *button = Style::button(name, QString(), role);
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

}
