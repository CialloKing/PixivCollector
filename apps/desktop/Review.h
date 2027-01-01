#pragma once

#include "library/Copies.h"

class QWidget;

namespace Review
{
QString describe(const Reference &ref);
bool confirm(QWidget *parent, Database &db, const CopyPlan &plan);
}
