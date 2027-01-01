#pragma once

#include "Widgets.h"

#include <QMessageBox>

namespace Style
{
bool confirm(QWidget *parent, const QString &title, const QString &message,
    QMessageBox::StandardButton dismiss = QMessageBox::No, Button accept = Button::Primary);
void notify(QWidget *window, const QString &message);
}
