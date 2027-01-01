// 基于 ATRIBOX 的 components/motion.cpp，过渡只绘制控件本身。
#include "Motion.h"

#include <QApplication>
#include <QCheckBox>
#include <QPainter>
#include <QPushButton>
#include <QTabBar>
#include <QToolButton>
#include <QVariantAnimation>
#include <functional>

namespace Style::Motion
{
namespace
{
constexpr auto animationName = "uiMotion";
bool motionEnabled = true;

void animate(QWidget &owner, int milliseconds, double from, double to, std::function<void(double)> render)
{
    // 同一控件连续触发时，用当前值重新起步，不排队回放过时的动画。
    if (auto *previous = owner.findChild<QVariantAnimation *>(animationName, Qt::FindDirectChildrenOnly))
    {
        previous->setObjectName(QString());
        previous->stop();
    }
    if (!motionEnabled || !owner.isVisible() || from == to)
    {
        render(to);
        return;
    }
    render(from);
    auto *animation = new QVariantAnimation(&owner);
    animation->setObjectName(animationName);
    animation->setDuration(milliseconds);
    animation->setStartValue(from);
    animation->setEndValue(to);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(animation, &QVariantAnimation::valueChanged, &owner,
                     [render = std::move(render)](const QVariant &value)
                     {
                         render(value.toDouble());
                     });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
}

class Overlay final : public QWidget
{
public:
    explicit Overlay(QWidget &target) : QWidget(&target)
    {
        setObjectName("motionOverlay");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
    }

    void fade(int duration, double target)
    {
        setGeometry(parentWidget()->rect());
        show();
        raise();
        animate(*this, duration, opacity_, target,
                [this](double value)
                {
                    opacity_ = value;
                    if (value > 0)
                    {
                        update();
                    }
                    else
                    {
                        hide();
                    }
                });
    }

private:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setOpacity(opacity_);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(parentWidget()->palette().buttonText());
        painter.drawRoundedRect(rect(), 7, 7);
    }

    double opacity_ = 0;
};

void feedback(QWidget &widget, bool hover, bool pressed)
{
    auto *layer =
        static_cast<Overlay *>(widget.findChild<QWidget *>("motionOverlay", Qt::FindDirectChildrenOnly));
    if (!widget.isEnabled() || !widget.isVisible() || (!layer && !hover && !pressed))
    {
        if (layer)
        {
            layer->hide();
        }
        return;
    }
    if (!layer)
    {
        layer = new Overlay(widget);
    }
    layer->fade(pressed ? 70 : 100, pressed ? 0.20 : hover ? 0.09 : 0.0);
}

QRect markerRect(const QTabBar &bar)
{
    const auto tab = bar.tabRect(bar.currentIndex());
    return QRect(tab.left(), tab.bottom() - 2, tab.width(), 3);
}

void watchTabs(QTabBar &bar)
{
    auto *mark = new QWidget(&bar);
    mark->setObjectName("tabIndicator");
    mark->setAttribute(Qt::WA_TransparentForMouseEvents);
    mark->setGeometry(markerRect(bar));
    mark->show();
    QObject::connect(&bar, &QTabBar::currentChanged, mark,
                     [mark, &bar]
                     {
                         const auto start = mark->geometry();
                         const auto end = markerRect(bar);
                         animate(*mark, 160, 0, 1,
                                 [mark, start, end](double t)
                                 {
                                     mark->setGeometry(
                                         qRound(start.x() + t * (end.x() - start.x())), end.y(),
                                         qRound(start.width() + t * (end.width() - start.width())), 3);
                                 });
                     });
}

}

void handleEvent(QObject *object, QEvent::Type type)
{
    if (type == QEvent::Show || type == QEvent::Paint)
    {
        auto *tabs = qobject_cast<QTabBar *>(object);
        if (!tabs)
        {
            return;
        }
        auto *mark = tabs->findChild<QWidget *>("tabIndicator", Qt::FindDirectChildrenOnly);
        if (!mark && type == QEvent::Show)
        {
            watchTabs(*tabs);
        }
        else if (mark && !mark->findChild<QVariantAnimation *>(animationName))
        {
            // 调整缩放或横向滚动时，标签位置会改变，但不会触发 currentChanged。
            mark->setGeometry(markerRect(*tabs));
        }
    }
    else if (motionEnabled && (type == QEvent::Enter || type == QEvent::Leave || type == QEvent::MouseButtonPress ||
        type == QEvent::MouseButtonRelease || type == QEvent::EnabledChange))
    {
        if (qobject_cast<QPushButton *>(object) || qobject_cast<QToolButton *>(object))
        {
            auto &button = *static_cast<QAbstractButton *>(object);
            const bool hover = type == QEvent::Enter || (type != QEvent::Leave && button.underMouse());
            feedback(button, hover, type == QEvent::MouseButtonPress);
        }
    }
}

void setupSwitch(QCheckBox &check)
{
    check.setProperty("settingSwitch", true);
    check.setCursor(Qt::PointingHandCursor);
    QObject::connect(&check, &QCheckBox::toggled, &check, [&check](bool checked)
    {
        const auto current = check.property("switchPosition");
        animate(check, 150, current.isValid() ? current.toDouble() : !checked, checked, [&check](double position)
        {
            check.setProperty("switchPosition", position);
            check.update();
        });
    });
}

bool enabled()
{
    return motionEnabled;
}

void configure(bool allowMotion)
{
    motionEnabled = allowMotion;
    if (!motionEnabled)
    {
        // 关闭动效时让滑块和标签指示条直接到达终点。
        for (auto *widget : QApplication::allWidgets())
        {
            if (auto *animation =
                    widget->findChild<QVariantAnimation *>(animationName, Qt::FindDirectChildrenOnly))
            {
                animation->setCurrentTime(animation->duration());
            }
            if (widget->objectName() == "motionOverlay")
            {
                widget->hide();
            }
        }
    }
}
}
