#include "Views.h"

#include <QTableView>
#include <QTreeWidget>

namespace Style
{
void setupTable(QTableView &table)
{
    table.setAlternatingRowColors(true);
    table.setShowGrid(false);
}

void setupPreview(QTableView &table, QAbstractItemView::SelectionMode mode)
{
    setupTable(table);
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setSelectionMode(mode);
    table.setEditTriggers(QAbstractItemView::NoEditTriggers);
}

void setupRows(QTreeWidget &view, const QStringList &headers, QAbstractItemView::SelectionMode mode)
{
    view.setRootIsDecorated(false);
    view.setAlternatingRowColors(true);
    view.setSelectionMode(mode);
    view.setHeaderLabels(headers);
}
}
