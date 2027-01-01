#pragma once

#include <QAbstractItemView>

class QTableView;
class QTreeWidget;

namespace Style
{
void setupTable(QTableView &table);
void setupPreview(QTableView &table, QAbstractItemView::SelectionMode mode = QAbstractItemView::SingleSelection);
void setupRows(QTreeWidget &view, const QStringList &headers,
    QAbstractItemView::SelectionMode mode = QAbstractItemView::SingleSelection);
}
