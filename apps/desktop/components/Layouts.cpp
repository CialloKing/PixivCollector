#include "Layouts.h"
#include "Widgets.h"

#include <QComboBox>
#include <QEvent>
#include <QFormLayout>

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

QSize ToolRow::minimumSizeHint() const
{
    return QSize(qMax(leading->minimumSize().width(), trailing->minimumSize().width()), sizeHint().height());
}

bool ToolRow::event(QEvent *event)
{
    if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)
    {
        // 按两组控件的实际宽度决定换行，缩放、文字变化和隐藏按钮也会影响结果。
        const int needed = leading->sizeHint().width() + trailing->sizeHint().width() + row_->spacing();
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

SettingsGroup::SettingsGroup(const QString &title) : title_(title), rows_(new QFormLayout)
{
    rows_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    rows_->setRowWrapPolicy(QFormLayout::WrapLongRows);
    rows_->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    rows_->setHorizontalSpacing(24);
    rows_->setVerticalSpacing(10);
    content(this, title)->addLayout(rows_);
}

void SettingsGroup::add(const QString &name, QWidget *field, const QString &description)
{
    auto *caption = label(name);
    caption->setBuddy(field);
    if (field->accessibleName().isEmpty())
    {
        field->setAccessibleName(name);
    }
    if (description.isEmpty())
    {
        rows_->addRow(caption, field);
        return;
    }
    auto *column = new QVBoxLayout;
    column->setSpacing(4);
    column->addWidget(field);
    auto *note = label(description, Text::Note);
    note->setWordWrap(true);
    column->addWidget(note);
    rows_->addRow(caption, column);
}

bool SettingsGroup::filter(const QString &term)
{
    // 只查标签、说明和下拉选项，不检索用户输入的路径或账号内容。
    const auto query = term.trimmed();
    bool any = false;
    for (int i = 0; i < rows_->rowCount(); ++i)
    {
        auto *caption = static_cast<QLabel *>(rows_->itemAt(i, QFormLayout::LabelRole)->widget());
        const auto *combo = qobject_cast<QComboBox *>(caption->buddy());
        const auto *column = rows_->itemAt(i, QFormLayout::FieldRole)->layout();
        bool show = title_.contains(query, Qt::CaseInsensitive) || caption->text().contains(query, Qt::CaseInsensitive)
            || (combo && combo->findText(query, Qt::MatchContains) >= 0);
        if (column)
        {
            const auto *note = static_cast<QLabel *>(column->itemAt(1)->widget());
            show |= note->text().contains(query, Qt::CaseInsensitive);
        }
        rows_->setRowVisible(i, show);
        any |= show;
    }
    setVisible(any);
    return any;
}
}
