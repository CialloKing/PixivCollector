#pragma once

#include "core/Settings.h"

class QLabel;
class QPushButton;
class QWidget;
struct Location;

namespace Style
{
void locate(QWidget *parent, const Location &file);
QLabel *label(const QString &text, const QString &role = QString());
QPushButton *button(const QString &name, const QString &icon, const QString &role, bool enabled = true);
void apply(QWidget *window, const Appearance &appearance);
}
