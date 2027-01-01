#pragma once

#include "library/Copies.h"

class QWidget;
class PixivClient;

namespace Review
{
QString describe(const Reference &ref);
void availability(QWidget *parent, Library &library, PixivClient &client, qint64 selected);
void backups(QWidget *parent, Library &library, const QStringList &ids);
void similar(QWidget *parent, Library &library);
bool confirm(QWidget *parent, Database &db, const CopyPlan &plan);
}
