#pragma once

#include "Pixiv.h"

struct Request;

namespace PixivApp
{
struct Call
{
    QUrl url;
    QByteArray post;
};

Call call(const Request &request);
bool accessRejected(const QJsonObject &data);
QJsonObject response(const Request &request, const QJsonObject &data);
Pixiv::Batch list(const Request &request, const QJsonObject &data);
QJsonObject bookmark(const QJsonObject &work);
}
