#include "Style.h"
#include "components/Theme.h"

#include <QApplication>
#include <QLabel>
#include <QStyleHints>

void Style::apply(QWidget *window, const Appearance &appearance)
{
    const bool dark = appearance.theme == "dark" || (appearance.theme == "system"
        && QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark);
    applyTheme(dark, appearance.density, appearance.scale, ":/themes/desktop.qss",
        QColor(appearance.accent), appearance.animations);
    const auto px = [&](int size)
    {
        return qRound(size * appearance.scale / 100.0);
    };
    const auto mark = picture(":/icons/mark.svg", px(32));
    window->setWindowIcon(QIcon(mark));
    window->findChild<QLabel *>("mark")->setPixmap(mark);
    window->findChild<QLabel *>("empty")->setPixmap(picture(":/icons/empty.svg", px(174)));
}
