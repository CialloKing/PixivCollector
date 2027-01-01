#pragma once

#include <QImage>
#include <QJsonArray>
#include <atomic>

namespace Ugoira
{
struct Frame
{
    QString name;
    int delay = 0;
    QByteArray data;
};

struct Animation
{
    QList<Frame> frames;
    QSize size;
    int duration = 0;

    QImage image(int index) const;
    QByteArray pack(const QByteArray &metadata, const std::atomic_bool *stop) const;
};

QByteArray read(const QString &path, bool timeline = false);
QByteArray embeddedTimeline(const QByteArray &zip);
QJsonArray frames(const QByteArray &timeline);
Animation schedule(const QJsonArray &array);
Animation open(const QByteArray &zip, const QByteArray &timeline, const std::atomic_bool *stop = nullptr);
}
