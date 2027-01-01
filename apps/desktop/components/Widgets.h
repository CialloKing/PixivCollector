#pragma once

#include <QLabel>
#include <QPushButton>
#include <functional>

class QLayout;
class QLineEdit;

namespace Style
{
Q_NAMESPACE

enum class Text
{
    Body, Title, Heading, CardTitle, Metric, SettingsHeading, Muted, Section, Group, Note, Count, Success, Danger
};
Q_ENUM_NS(Text)

enum class Button
{
    Outline, Primary, Flat, Link, Icon, Nav, Danger
};
Q_ENUM_NS(Button)

class AccentButton final : public QPushButton
{
    Q_OBJECT

public:
    AccentButton();
    QColor color() const;
    void setColor(const QColor &color);

signals:
    void colorChanged();

protected:
    void changeEvent(QEvent *event) override;

private:
    void updateSwatch();
    QColor color_;
};

void setRole(QLabel &label, Text role);
void setRole(QPushButton &button, Button role);
QLabel *label(const QString &text, Text role = Text::Body);
QPushButton *button(const QString &name, const QString &icon = QString(), Button role = Button::Outline);
QPushButton *action(QLayout *row, const QString &name, const std::function<void()> &callback,
    Button role = Button::Outline);
void setupSearch(QLineEdit &field, const QString &prompt);
}
