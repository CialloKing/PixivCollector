#pragma once

#include "core/Settings.h"
#include <functional>

class QLabel;
class QLayout;
class QPushButton;
class QWidget;
struct Location;

namespace Style
{
QPushButton *action(QLayout *row, const QString &name, const std::function<void()> &callback);
void locate(QWidget *parent, const Location &file);
QLabel *label(const QString &text, const QString &role = QString());
QPushButton *button(const QString &name, const QString &icon, const QString &role, bool enabled = true);
void apply(QWidget *window, const Appearance &appearance);
}
