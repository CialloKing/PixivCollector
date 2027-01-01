#include "Widgets.h"
#include "Theme.h"

#include <QApplication>
#include <QColorDialog>
#include <QEvent>
#include <QLayout>
#include <QPainter>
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
AccentButton::AccentButton()
{
    setAccessibleName("强调色");
    setAutoDefault(false);
    updateSwatch();
    connect(this, &QPushButton::clicked, this, [this]()
    {
        const auto initial = color_.isValid() ? color_ : qApp->palette().highlight().color();
        const auto choice = QColorDialog::getColor(initial, this, "选择强调色");
        if (choice.isValid())
        {
            setColor(choice);
        }
    });
}

QColor AccentButton::color() const
{
    return color_;
}

void AccentButton::setColor(const QColor &color)
{
    if (color_ != color)
    {
        color_ = color;
        updateSwatch();
        emit colorChanged();
    }
}

void AccentButton::changeEvent(QEvent *event)
{
    QPushButton::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && !color_.isValid())
    {
        updateSwatch();
    }
}

void AccentButton::updateSwatch()
{
    // 默认色随主题改变，自定义色保留选择时的原始 RGB 值。
    QPixmap swatch(48, 48);
    swatch.setDevicePixelRatio(3);
    swatch.fill(Qt::transparent);
    QPainter painter(&swatch);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(color_.isValid() ? color_ : qApp->palette().highlight().color());
    painter.setPen(qApp->palette().mid().color());
    painter.drawEllipse(QRectF(1, 1, 14, 14));
    painter.end();
    setIcon(QIcon(swatch));
    setText(color_.isValid() ? color_.name().toUpper() : "默认配色");
}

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
