#pragma once

#include <QPixmap>

class QPushButton;

namespace Style
{
void applyTheme(bool dark, const QString &density, int scale, const QString &pageSheet = QString(),
    const QColor &accentColor = QColor(), bool animations = true);
QPixmap picture(const QString &resource, int width);
void refreshIcon(QPushButton &button);
}
