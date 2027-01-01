#pragma once

#include "components/Widgets.h"
#include "core/Settings.h"

struct Location;

namespace Style
{
void locate(QWidget *parent, const Location &file);
void apply(QWidget *window, const Appearance &appearance);
}
