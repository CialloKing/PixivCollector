#pragma once

#include "Library.h"

bool recycleFile(const Location &file);
bool discardVerifiedCopy(const Location &source, const Location &target);
QString replaceWithLink(const Location &file, const Location &keep);
