#pragma once

#include <QHash>
#include <QJsonObject>
#include <QRegularExpression>

class QImageReader;

struct Clues
{
    QString pid;
    int page = -1;
    bool conflict = false;
    QStringList evidence;
    QString title;
    QString artist;
    QStringList metadata;
    QJsonObject source;

    void add(const QString &source, const QString &id, int index);
    void embedded(QImageReader &reader);
};

bool validPid(const QString &id);
QRegularExpression compilePattern(const QString &pattern);
bool readName(Clues &clues, const QString &relative, const QRegularExpression &pattern);

struct Sidecar
{
    Sidecar(const QJsonObject &work, int index, const QJsonObject &version = QJsonObject());
    QString pid;
    int page;
    QString title;
    QString artist;
    QString hash;
    qint64 bytes;
    QJsonObject source;
    QString description;
};

// 只解析清单中的相对路径做匹配，不按外部提供的路径打开任何文件。
using Sidecars = QMultiHash<QString, Sidecar>;
QJsonObject manifestSource(const QJsonObject &json);
void readSidecar(Sidecars &index, const QJsonObject &json, const QString &directory);
void readMatches(Clues &clues, const Sidecars &index, const QString &relative,
                 const QString &hash, qint64 bytes);
