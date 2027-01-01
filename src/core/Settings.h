#pragma once

#include <QJsonObject>
#include <QString>

struct Appearance
{
    QString theme = "system";
    QString density = "standard";
    int scale = 100;

    bool operator==(const Appearance &) const = default;
};

class Settings
{
public:
    explicit Settings(const QString &path);

    QString load();
    Appearance appearance() const;
    QJsonObject window() const;
    QString databasePath() const;
    QString save(const Appearance &appearance, const QJsonObject &window, bool backup = false);
    QString exportAppearance(const QString &path, const Appearance &value) const;
    static QString importAppearance(const QString &path, Appearance &value);

private:
    QString path_;
    QByteArray original_;
    QJsonObject root_;
};
