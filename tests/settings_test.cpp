#include "core/Settings.h"

#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>

class SettingsTest : public QObject
{
    Q_OBJECT

private slots:
    void roundTrip()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("配置/settings.json");
        const auto preset = dir.filePath("外观.json");
        Settings settings(path);
        QVERIFY(settings.load().isEmpty());
        Appearance value;
        value.theme = "dark";
        value.scale = 120;
        QVERIFY(settings.save(value, QJsonObject()).isEmpty());
        QVERIFY(settings.exportAppearance(preset, value).isEmpty());
        QVERIFY(!settings.exportAppearance(path, Appearance()).isEmpty());

        Settings reopened(path);
        QVERIFY(reopened.load().isEmpty());
        QCOMPARE(reopened.appearance(), value);
        Appearance imported;
        QVERIFY(Settings::importAppearance(preset, imported).isEmpty());
        QCOMPARE(imported, value);
    }

    void rejectAndPreserve()
    {
        QTemporaryDir dir;
        const auto path = dir.filePath("settings.json");
        const QByteArray original = R"({"schemaVersion":1,"library":{"database":"D:/图库.db"},"custom":false})";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(original);
        file.close();
        Settings settings(path);
        QVERIFY(settings.load().isEmpty());
        Appearance value;
        QFile preset(dir.filePath("invalid.json"));
        const QStringList invalid =
        {
            "{", R"({"schemaVersion":2,"ui":{"theme":"dark"}})",
            R"({"schemaVersion":1,"ui":{"theme":"dark","scale":"110"}})",
            R"({"schemaVersion":1,"ui":{"scale":160}})", QString::fromUtf8(original)
        };
        for (const auto &json : invalid)
        {
            QVERIFY(preset.open(QIODevice::WriteOnly));
            preset.write(json.toUtf8());
            preset.close();
            QVERIFY(!Settings::importAppearance(preset.fileName(), value).isEmpty());
            QCOMPARE(value, Appearance());
        }
        QVERIFY(settings.save(value, QJsonObject(), true).isEmpty());
        QFile backup(path + ".bak");
        QVERIFY(backup.open(QIODevice::ReadOnly));
        QCOMPARE(backup.readAll(), original);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto saved = QJsonDocument::fromJson(file.readAll()).object();
        QCOMPARE(saved.value("library"), QJsonDocument::fromJson(original).object().value("library"));
        QCOMPARE(saved.value("custom"), QJsonValue(false));
    }
};

QTEST_GUILESS_MAIN(SettingsTest)
#include "settings_test.moc"
