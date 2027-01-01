#pragma once

#include "library/Media.h"
#include <QNetworkRequest>

namespace Booru
{
struct Candidate
{
    QString site;
    QString post;
    QString pid;
    int page = -1;
    QString evidence;
    QString source;
    QSize size;
    QUrl file;
};

struct Results
{
    QString status;
    QList<Candidate> items;
};

QNetworkRequest search(const QString &site, const QString &pid, const QString &user, const QString &key);
Results parse(const QString &site, const QString &pid, int status, const QByteArray &data);
QString accept(Library &library, const Candidate &candidate, int page, bool preferred, const QByteArray &bytes);
}
