// 控件绘制改编自 ATRIBOX 的 components/appearance.cpp，尺寸跟随本应用的缩放和密度。
#include "ControlStyle.h"
#include "Widgets.h"
#include "Motion.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFocusEvent>
#include <QPainter>
#include <QPointer>
#include <QProxyStyle>
#include <QStyledItemDelegate>
#include <QStyleOption>
#include <QToolButton>

namespace
{
qreal zoom = 1.0;
int rowHeight = 36;

int px(int size)
{
    return qRound(size * zoom);
}

// 展开列表时键盘高亮可以移动，勾选标记始终跟随已经提交的值。
class ChoiceDelegate final : public QStyledItemDelegate
{
public:
    explicit ChoiceDelegate(QComboBox *owner) : QStyledItemDelegate(owner), owner_(owner)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        return (QStyledItemDelegate::sizeHint(option, index) + QSize(px(32), px(8))).expandedTo(QSize(0, px(rowHeight - 2)));
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        auto item = option;
        const bool current = index.row() == owner_->currentIndex();
        const bool hover = item.state & (QStyle::State_Selected | QStyle::State_MouseOver);
        const auto accent = item.palette.color(QPalette::Accent);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (current || hover)
        {
            painter->setPen(Qt::NoPen);
            painter->setBrush(current ? item.palette.alternateBase() : item.palette.window());
            painter->drawRoundedRect(item.rect.adjusted(0, 1, 0, -1), 6, 6);
        }
        if (current)
        {
            item.palette.setColor(QPalette::Text, accent);
            painter->setPen(QPen(accent, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->translate(item.rect.right() - px(14), item.rect.center().y());
            painter->scale(zoom, zoom);
            painter->drawPolyline(QPolygon() << QPoint(-4, 0) << QPoint(-1, 3) << QPoint(4, -4));
        }
        painter->restore();
        item.state &= ~(QStyle::State_Selected | QStyle::State_MouseOver | QStyle::State_HasFocus);
        item.rect.adjust(px(6), 0, -px(24), 0);
        QStyledItemDelegate::paint(painter, item, index);
    }

private:
    QComboBox *owner_;
};

// 独立窗口和运行时创建的对话框都应得到相同的键盘焦点提示。
void updateFocus(QObject *watched, QEvent *event)
{
    const bool focusIn = event->type() == QEvent::FocusIn;
    // 点回已有焦点的按钮或点击空白处都不会触发新的 FocusIn。
    auto *button = qobject_cast<QPushButton *>(focusIn ? watched : QApplication::focusWidget());
    if (!button)
    {
        return;
    }
    const auto reason = focusIn ? static_cast<QFocusEvent *>(event)->reason() : Qt::MouseFocusReason;
    const bool keyboard =
        reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason || reason == Qt::ShortcutFocusReason;
    if (button->property("keyboardFocus").toBool() != keyboard)
    {
        button->setProperty("keyboardFocus", keyboard);
        button->style()->unpolish(button);
        button->style()->polish(button);
        button->update();
    }
}

// 用 Fusion 提供键盘、焦点和可访问性行为，只替换需要随主题绘制的指示器。
class ControlStyle final : public QProxyStyle
{
public:
    ControlStyle() : QProxyStyle("Fusion")
    {
        qApp->installEventFilter(this);
    }

    void polish(QWidget *widget) override
    {
        QProxyStyle::polish(widget);
        // 成员按钮和 Qt 生成的标准按钮也经过这里。保留控件显式指定的光标。
        if (!widget->testAttribute(Qt::WA_SetCursor) &&
            (qobject_cast<QPushButton *>(widget) || qobject_cast<QToolButton *>(widget)))
        {
            widget->setCursor(Qt::PointingHandCursor);
        }
        if (auto *combo = qobject_cast<QComboBox *>(widget))
        {
            combo->setAttribute(Qt::WA_Hover);
            if (!qobject_cast<QStyledItemDelegate *>(combo->itemDelegate()))
            {
                combo->setItemDelegate(new ChoiceDelegate(combo));
            }
        }
    }

    QSize sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size,
                           const QWidget *widget) const override
    {
        if (type == CT_ComboBox)
        {
            return QSize(size.width() + px(48), qMax(px(rowHeight - 2) + 2, size.height() + px(6)));
        }
        return QProxyStyle::sizeFromContents(type, option, size, widget);
    }

    QRect subControlRect(ComplexControl control, const QStyleOptionComplex *option, SubControl part,
                         const QWidget *widget) const override
    {
        if (control == CC_ComboBox && (part == SC_ComboBoxArrow || part == SC_ComboBoxEditField))
        {
            const auto rect = option->rect;
            const auto field = part == SC_ComboBoxArrow ? rect.adjusted(rect.width() - px(32), 0, 0, 0)
                                                        : rect.adjusted(px(12), 2, -px(32), -2);
            return visualRect(option->direction, rect, field);
        }
        return QProxyStyle::subControlRect(control, option, part, widget);
    }

    void drawComplexControl(ComplexControl control, const QStyleOptionComplex *option, QPainter *painter,
                            const QWidget *widget) const override
    {
        if (control != CC_ComboBox)
        {
            QProxyStyle::drawComplexControl(control, option, painter, widget);
            return;
        }
        // 编辑框、文字和箭头共用一条轮廓，避免鼠标跨过子控件时局部边框变色。
        const auto &palette = option->palette;
        const bool enabled = option->state & State_Enabled;
        const bool open = option->state & State_On;
        const bool focus = enabled && (open || option->state & State_HasFocus);
        const bool hover = enabled && (option->state & State_MouseOver);
        const auto accent = palette.color(QPalette::Accent);
        const auto muted = palette.placeholderText().color();
        const auto edge = focus ? accent : hover ? muted : palette.mid().color();
        const qreal width = focus ? 2 : 1;
        const auto rect = QRectF(option->rect).adjusted(width / 2, width / 2, -width / 2, -width / 2);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(QPen(edge, width));
        painter->setBrush(enabled ? palette.base() : palette.window());
        painter->drawRoundedRect(rect, 8, 8);
        painter->translate(QRectF(subControlRect(control, option, SC_ComboBoxArrow, widget)).center());
        painter->scale(zoom, zoom);
        if (open)
        {
            painter->rotate(180);
        }
        painter->setPen(QPen(focus ? accent : muted, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPolyline(QPolygon() << QPoint(-4, -2) << QPoint(0, 2) << QPoint(4, -2));
        painter->restore();
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        Style::Motion::handleEvent(object, event->type());
        if (event->type() == QEvent::FocusIn || event->type() == QEvent::MouseButtonPress)
        {
            updateFocus(object, event);
        }
        if (event->type() != QEvent::Show)
        {
            return false;
        }
        auto *box = qobject_cast<QDialogButtonBox *>(object);
        if (!box)
        {
            return false;
        }
        // 视觉层级与回车默认动作分离，危险确认仍可默认聚焦“取消”。
        bool assigned = false;
        for (auto *button : box->buttons())
        {
            auto *push = qobject_cast<QPushButton *>(button);
            if (!push)
            {
                continue;
            }
            const auto role = box->buttonRole(button);
            if (role == QDialogButtonBox::DestructiveRole)
            {
                Style::setRole(*push, Style::Button::Danger);
            }
            else if (!assigned && (role == QDialogButtonBox::AcceptRole ||
                                   role == QDialogButtonBox::YesRole || role == QDialogButtonBox::ApplyRole))
            {
                if (!button->property("role").isValid())
                {
                    Style::setRole(*push, Style::Button::Primary);
                }
                assigned = true;
            }
        }
        return false;
    }

    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
        QStyleHintReturn *data) const override
    {
        if (!Style::Motion::enabled() && (hint == SH_Widget_Animate || hint == SH_Widget_Animation_Duration))
        {
            return 0;
        }
        return QProxyStyle::styleHint(hint, option, widget, data);
    }

    int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override
    {
        if (metric == PM_IndicatorWidth || metric == PM_IndicatorHeight ||
            metric == PM_ExclusiveIndicatorWidth || metric == PM_ExclusiveIndicatorHeight)
        {
            if (widget && widget->property("settingSwitch").toBool())
            {
                return metric == PM_IndicatorWidth ? px(40) : px(22);
            }
            return px(18);
        }
        return QProxyStyle::pixelMetric(metric, option, widget);
    }

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget) const override
    {
        if (element != PE_IndicatorCheckBox && element != PE_IndicatorRadioButton)
        {
            QProxyStyle::drawPrimitive(element, option, painter, widget);
            return;
        }
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const auto &palette = option->palette;
        const bool checked = option->state & (State_On | State_NoChange);
        const auto accent = palette.color(QPalette::Accent);
        const auto muted = palette.color(QPalette::PlaceholderText);
        const auto edge = checked || option->state & (State_MouseOver | State_HasFocus) ? accent : muted;
        // 选中行会把文字改成强调色。标记要沿用主题为强调色底板配好的前景色。
        const auto mark = qApp->palette().highlightedText().color();
        const auto rect = QRectF(option->rect).adjusted(1, 1, -1, -1);
        if (!(option->state & State_Enabled))
        {
            painter->setOpacity(0.5);
        }
        painter->setPen(QPen(edge, 1.5));
        painter->setBrush(checked ? accent : palette.base().color());
        if (widget && widget->property("settingSwitch").toBool())
        {
            const auto position = widget->property("switchPosition");
            const qreal fraction = position.isValid() ? position.toReal() : checked ? 1.0 : 0.0;
            const auto radius = rect.height() / 2;
            painter->drawRoundedRect(rect, radius, radius);
            painter->setPen(Qt::NoPen);
            painter->setBrush(checked ? mark : muted);
            painter->drawEllipse(
                QPointF(rect.left() + radius + fraction * (rect.width() - rect.height()), rect.center().y()),
                radius - px(3), radius - px(3));
        }
        else if (element == PE_IndicatorRadioButton)
        {
            painter->drawEllipse(rect);
            if (checked)
            {
                painter->setPen(Qt::NoPen);
                painter->setBrush(mark);
                painter->drawEllipse(rect.center(), px(4), px(4));
            }
        }
        else
        {
            painter->drawRoundedRect(rect, 4, 4);
            if (checked)
            {
                painter->translate(rect.center());
                painter->scale(zoom, zoom);
                painter->setPen(QPen(mark, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                if (option->state & State_NoChange)
                {
                    painter->drawLine(-4, 0, 4, 0);
                }
                else
                {
                    painter->drawPolyline(QPolygon() << QPoint(-4, 0) << QPoint(-1, 3) << QPoint(4, -3));
                }
            }
        }
        painter->restore();
    }
};
}

void Style::configureControls(int scale, int height)
{
    zoom = scale / 100.0;
    rowHeight = height;
    // QSS 会包装底层风格，预览时保留同一个代理及其事件过滤器。
    static QPointer<ControlStyle> controls;
    if (!controls)
    {
        controls = new ControlStyle;
        qApp->setStyle(controls);
    }
}
