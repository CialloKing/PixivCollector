#pragma once

#include <QJsonObject>
#include <QString>

struct Appearance
{
    QString theme = "system";
    QString density = "standard";
    int scale = 100;
    QString accent;
    bool animations = true;

    bool operator==(const Appearance &) const = default;
};

QString canonicalDatabase(const QString &path);
QJsonObject taskOptions(const QJsonObject &config, const QString &uid, const QJsonObject &task,
    const QJsonObject &once = QJsonObject());

class Settings
{
public:
    explicit Settings(const QString &path);

    QString load(bool readOnly = false);
    Appearance appearance() const;
    QJsonObject window() const;
    QString databasePath() const;
    QString path(const QString &section, const QString &key, const QString &fallback) const;
    QString configure(const QJsonObject &changes);
    QJsonObject values() const
    {
        return root_;
    }
    QString save(const Appearance &appearance, const QJsonObject &window, bool backup = false);
    QString exportAppearance(const QString &path, const Appearance &value) const;
    static QString importAppearance(const QString &path, Appearance &value);

private:
    QString path_;
    QByteArray original_;
    QJsonObject root_;
};
