#include "Feedback.h"
#include "Motion.h"

#include <QApplication>
#include <QGraphicsOpacityEffect>
#include <QPropertyAnimation>
#include <QTimer>

namespace
{
class Notice final : public QLabel
{
public:
    explicit Notice(QWidget *host) : QLabel(host)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setProperty("role", "notice");
        setTextFormat(Qt::PlainText);
        setAlignment(Qt::AlignCenter);
        setWordWrap(true);
        setGraphicsEffect(opacity_);
        fade_.setDuration(160);
        fade_.setStartValue(1.0);
        fade_.setEndValue(0.0);
        connect(&fade_, &QPropertyAnimation::finished, this, &QWidget::hide);
        timer_.setSingleShot(true);
        connect(&timer_, &QTimer::timeout, this, [this]()
        {
            if (Style::Motion::enabled() && QApplication::isEffectEnabled(Qt::UI_FadeTooltip))
            {
                fade_.start();
            }
            else
            {
                hide();
            }
        });
        host->installEventFilter(this);
    }

    void display(const QString &message)
    {
        fade_.stop();
        opacity_->setOpacity(1.0);
        setText(message);
        show();
        raise();
        position();
        timer_.start(2200);
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (object == parentWidget() && event->type() == QEvent::Resize && isVisible())
        {
            position();
        }
        return QLabel::eventFilter(object, event);
    }

private:
    void position()
    {
        auto *host = parentWidget();
        setMaximumWidth(qMax(1, host->width() - 32));
        adjustSize();
        move((host->width() - width()) / 2, qMax(0, host->height() - height() - 48));
    }

    QTimer timer_;
    QGraphicsOpacityEffect *opacity_ = new QGraphicsOpacityEffect(this);
    QPropertyAnimation fade_
    {
        opacity_, "opacity"
    };
};
}

namespace Style
{
bool confirm(QWidget *parent, const QString &title, const QString &message,
    QMessageBox::StandardButton dismiss, Button accept)
{
    // 路径、文件名按原文呈现。回车和 Esc 均不得意外同意操作。
    dismiss = dismiss == QMessageBox::Cancel ? QMessageBox::Cancel : QMessageBox::No;
    QMessageBox box(parent);
    box.setOption(QMessageBox::Option::DontUseNativeDialog);
    box.setWindowTitle(title);
    box.setIcon(accept == Button::Danger ? QMessageBox::Warning : QMessageBox::Question);
    box.setTextFormat(Qt::PlainText);
    box.setText(message);
    box.setStandardButtons(QMessageBox::Yes | dismiss);
    box.setDefaultButton(dismiss);
    box.setEscapeButton(dismiss);
    setRole(*static_cast<QPushButton *>(box.button(QMessageBox::Yes)), accept);
    return box.exec() == QMessageBox::Yes;
}

void notify(QWidget *window, const QString &message)
{
    // 连续操作复用同一个提示和计时器，避免上一条提示提前关闭新消息。
    auto *host = window->window();
    auto *notice = host->findChild<QLabel *>("componentNotice", Qt::FindDirectChildrenOnly);
    auto *current = dynamic_cast<Notice *>(notice);
    if (!current)
    {
        current = new Notice(host);
        current->setObjectName("componentNotice");
    }
    current->display(message);
}
}
