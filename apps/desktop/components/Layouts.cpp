#include "Layouts.h"
#include "Widgets.h"
#include "Motion.h"

#include <QAbstractSpinBox>
#include <QComboBox>
#include <QEvent>
#include <QCheckBox>
#include <QMouseEvent>

namespace Style
{
ToolRow::ToolRow() : row_(new QHBoxLayout(this))
{
    row_->setContentsMargins(0, 0, 0, 0);
    row_->setSizeConstraint(QLayout::SetNoConstraint);
    row_->addLayout(leading, 1);
    row_->addLayout(trailing);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

QSize ToolRow::sizeHint() const
{
    // 嵌套工具行即使暂时换行，也应向父布局报告恢复单行所需的宽度。
    const int width = leading->sizeHint().width() + trailing->sizeHint().width() + row_->spacing();
    return QSize(width, QWidget::sizeHint().height());
}

QSize ToolRow::minimumSizeHint() const
{
    return QSize(qMax(leading->minimumSize().width(), trailing->minimumSize().width()), sizeHint().height());
}

bool ToolRow::event(QEvent *event)
{
    if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)
    {
        // 按两组控件的实际宽度决定换行，缩放、文字变化和隐藏按钮也会影响结果。
        const int needed = sizeHint().width();
        const auto direction = width() < needed ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (row_->direction() != direction)
        {
            row_->setDirection(direction);
            updateGeometry();
        }
    }
    return QWidget::event(event);
}

Segments::Segments(const QStringList &choices)
{
    setProperty("role", "segments");
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(3, 3, 3, 3);
    row->setSpacing(2);
    for (const auto &choice : choices)
    {
        auto *option = button(choice, QString(), Button::Flat);
        option->setAutoDefault(false);
        option->setCheckable(true);
        group_.addButton(option, row->count());
        row->addWidget(option);
    }
    setCurrentIndex(0);
    connect(&group_, &QButtonGroup::idToggled, this, [this](int index, bool checked)
    {
        if (checked)
        {
            emit currentIndexChanged(index);
        }
    });
}

int Segments::currentIndex() const
{
    return group_.checkedId();
}

void Segments::setCurrentIndex(int index)
{
    if (auto *option = group_.button(index))
    {
        option->setChecked(true);
    }
}

namespace
{
QVBoxLayout *content(QFrame *frame, const QString &title, QWidget *action = nullptr)
{
    frame->setProperty("role", "card");
    auto *column = new QVBoxLayout(frame);
    column->setContentsMargins(18, 14, 18, 14);
    column->setSpacing(9);
    if (!title.isEmpty())
    {
        auto *header = new QHBoxLayout;
        header->addWidget(label(title, Text::CardTitle), 1);
        if (action)
        {
            header->addWidget(action);
        }
        column->addLayout(header);
    }
    return column;
}
}

QVBoxLayout *card(QBoxLayout *parent, const QString &title, QWidget *action)
{
    auto *frame = new QFrame;
    parent->addWidget(frame);
    return content(frame, title, action);
}

QLabel *metric(QBoxLayout *parent, const QString &name, const QString &value)
{
    auto *column = card(parent, QString());
    column->setContentsMargins(16, 12, 16, 12);
    column->setSpacing(4);
    column->addWidget(label(name, Text::Note));
    auto *number = label(value, Text::Metric);
    number->setAccessibleName(name);
    column->addWidget(number);
    return number;
}

namespace
{
// 开关与说明分列后，点击标题仍能切换原有的复选框。
class SettingLabel final : public QLabel
{
protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        auto *check = qobject_cast<QCheckBox *>(buddy());
        if (check && event->button() == Qt::LeftButton && rect().contains(event->position().toPoint()))
        {
            check->click();
            return;
        }
        QLabel::mouseReleaseEvent(event);
    }
};
}

SettingsGroup::SettingsGroup(const QString &title) : title_(title)
{
    setAccessibleName(title);
    auto *group = new QVBoxLayout(this);
    group->setContentsMargins(0, 0, 0, 0);
    group->setSpacing(9);
    group->addWidget(label(title, Text::SettingsHeading));
    rows_ = card(group, QString());
    rows_->setContentsMargins(18, 1, 18, 1);
    rows_->setSpacing(0);
}

void SettingsGroup::add(const QString &name, QWidget *field, const QString &description)
{
    auto *divider = new QFrame;
    divider->setProperty("role", "divider");
    divider->setFixedHeight(1);
    rows_->addWidget(divider);
    divider->setVisible(!entries_.isEmpty());
    auto *container = new QWidget;
    rows_->addWidget(container);
    auto *row = new QHBoxLayout(container);
    row->setContentsMargins(0, 11, 0, 11);
    row->setSpacing(16);
    auto *text = new QVBoxLayout;
    text->setSpacing(4);
    row->addLayout(text, 1);
    auto *caption = new SettingLabel;
    caption->setTextFormat(Qt::PlainText);
    caption->setText(name);
    caption->setBuddy(field);
    caption->setWordWrap(true);
    text->addWidget(caption);
    if (field->accessibleName().isEmpty())
    {
        field->setAccessibleName(name);
    }
    if (!description.isEmpty())
    {
        auto *note = label(description, Text::Note);
        note->setWordWrap(true);
        text->addWidget(note);
        field->setAccessibleDescription(description);
    }
    if (auto *check = qobject_cast<QCheckBox *>(field))
    {
        caption->setCursor(Qt::PointingHandCursor);
        if (!check->isTristate() && check->text().isEmpty())
        {
            Motion::setupSwitch(*check);
        }
    }
    else if (qobject_cast<QComboBox *>(field) || qobject_cast<QAbstractSpinBox *>(field))
    {
        field->setMinimumWidth(184);
        field->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    }
    row->addWidget(field);
    entries_.append(Row
    {
        container, divider, field, name + ' ' + description
    });
}

bool SettingsGroup::filter(const QString &term)
{
    // 只查标签、说明和下拉选项，不检索用户输入的路径或账号内容。
    const auto query = term.trimmed();
    const bool entire = title_.contains(query, Qt::CaseInsensitive);
    bool any = false;
    for (const auto &row : entries_)
    {
        const auto *combo = qobject_cast<QComboBox *>(row.field);
        const bool show = entire || row.keywords.contains(query, Qt::CaseInsensitive)
            || (combo && combo->findText(query, Qt::MatchContains) >= 0);
        row.divider->setVisible(show && any);
        row.container->setVisible(show);
        row.field->setVisible(show);
        any |= show;
    }
    setVisible(any);
    return any;
}
}
