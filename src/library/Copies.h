#pragma once

#include "Content.h"
#include "Recycle.h"

enum class CopyAction
{
    Unify, Link, Remove, Trash, Ignore, Restore, BlockWork, BlockArtist
};

struct CopyPlan
{
    QList<Copy> group;
    CopyAction action = CopyAction::Remove;
    int index = -1;
    int reference = 0;
    int keep = -1;
    std::optional<Copy> preserve;
    bool physical = false;
    bool last = false;

    const Copy &item() const
    {
        return group.at(index);
    }
    const Reference &ref() const
    {
        return item().refs.at(reference);
    }
};

QString actionName(CopyAction action);
CopyPlan planCopy(const QList<Copy> &group, CopyAction action, int index, int reference, int keep = -1);
void applyCopy(Database &db, const CopyPlan &plan, bool confirmedLast = false,
               bool (*recycle)(const Location &) = recycleFile);
