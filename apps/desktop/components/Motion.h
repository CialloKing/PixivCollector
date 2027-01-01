#pragma once

#include <QEvent>

class QCheckBox;

namespace Style::Motion
{
bool enabled();
void configure(bool allowMotion);
void handleEvent(QObject *object, QEvent::Type type);
void setupSwitch(QCheckBox &check);
}
