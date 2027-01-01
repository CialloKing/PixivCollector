#include "Settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTemporaryFile>

namespace
{
constexpr int maxBytes = 1024 * 1024;

QString readFile(const QString &path, QByteArray &bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        return file.errorString();
    }
    bytes = file.read(maxBytes + 1);
    if (file.error() != QFile::NoError)
    {
        return file.errorString();
    }
    if (bytes.size() > maxBytes)
    {
        return "配置文件超过 1 MiB。";
    }
    return QString();
}

QString writeFile(const QString &path, const QByteArray &bytes)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    {
        return file.errorString();
    }
    return QString();
}

QString parse(const QByteArray &bytes, QJsonObject &root)
{
    const auto doc = QJsonDocument::fromJson(bytes);
    if (!doc.isObject())
    {
        return "请使用有效的 JSON 配置对象。";
    }
    root = doc.object();
    if (root.value("schemaVersion") != 1)
    {
        return "无法识别配置版本，请确认文件或升级应用。";
    }
    if (root.contains("ui") && !root.value("ui").isObject())
    {
        return "外观配置格式错误。";
    }
    const auto library = root.value("library");
    const auto database = library.toObject().value("database");
    if ((!library.isUndefined() && !library.isObject())
        || (!database.isUndefined() && database.toString().trimmed().isEmpty()))
    {
        return "图库路径配置无效。";
    }
    return QString();
}

QString decode(const QJsonObject &ui, Appearance &value)
{
    Appearance next = value;
    if (ui.contains("theme"))
    {
        next.theme = ui.value("theme").toString();
    }
    if (ui.contains("density"))
    {
        next.density = ui.value("density").toString();
    }
    if (ui.contains("scale"))
    {
        next.scale = ui.value("scale").toInt();
    }
    if (next.theme != "system" && next.theme != "light" && next.theme != "dark")
    {
        return "主题必须为 system、light 或 dark。";
    }
    if (next.density != "compact" && next.density != "standard" && next.density != "relaxed")
    {
        return "密度必须为 compact、standard 或 relaxed。";
    }
    if (next.scale < 80 || next.scale > 150 || next.scale % 10 != 0)
    {
        return "缩放比例必须在 80% 到 150% 之间，步长为 10%。";
    }
    value = next;
    return QString();
}

QJsonObject encode(const Appearance &value, QJsonObject ui = QJsonObject())
{
    ui.insert("theme", value.theme);
    ui.insert("density", value.density);
    ui.insert("scale", value.scale);
    return ui;
}
}

Settings::Settings(const QString &path) : path_(path)
{
}

QString Settings::load()
{
    const auto dir = QFileInfo(path_).absoluteDir();
    QTemporaryFile probe(dir.filePath(".write-XXXXXX"));
    if (!dir.mkpath(".") || !probe.open())
    {
        return "配置目录不可写，请选择可写的便携根目录。";
    }

    QJsonObject root;
    QByteArray bytes;
    if (QFileInfo::exists(path_))
    {
        QString error = readFile(path_, bytes);
        if (error.isEmpty())
        {
            error = parse(bytes, root);
        }
        Appearance value;
        if (error.isEmpty())
        {
            error = decode(root.value("ui").toObject(), value);
        }
        if (!error.isEmpty())
        {
            return error;
        }
    }
    original_ = bytes;
    root_ = root;
    return QString();
}

Appearance Settings::appearance() const
{
    Appearance result;
    decode(root_.value("ui").toObject(), result);
    return result;
}

QJsonObject Settings::window() const
{
    return root_.value("window").toObject();
}

QString Settings::databasePath() const
{
    const auto path = root_.value("library").toObject().value("database").toString("data/library.db");
    auto base = QFileInfo(path_).absoluteDir();
    if (base.dirName() == "config")
    {
        base.cdUp();
    }
    return QDir::cleanPath(base.absoluteFilePath(path));
}

QString Settings::save(const Appearance &value, const QJsonObject &window, bool backup)
{
    QJsonObject next = root_;
    next.insert("schemaVersion", 1);
    next.insert("ui", encode(value, root_.value("ui").toObject()));
    next.insert("window", window);
    const auto bytes = QJsonDocument(next).toJson();
    if (bytes.size() > maxBytes)
    {
        return "保存后的配置将超过 1 MiB。";
    }

    // 窗口打开期间若有另一实例或编辑器改写配置，保留磁盘上的版本。
    QByteArray current;
    if (QFileInfo::exists(path_))
    {
        const auto error = readFile(path_, current);
        if (!error.isEmpty())
        {
            return error;
        }
    }
    if (current != original_)
    {
        return "配置已在其他位置更改，请重新打开程序。";
    }
    if (backup && !original_.isEmpty())
    {
        const auto error = writeFile(path_ + ".bak", original_);
        if (!error.isEmpty())
        {
            return "无法备份原配置。" + error;
        }
    }
    const auto error = writeFile(path_, bytes);
    if (error.isEmpty())
    {
        original_ = bytes;
        root_ = next;
    }
    return error;
}

QString Settings::exportAppearance(const QString &path, const Appearance &value) const
{
    // 尚未创建的文件没有规范路径，先解析父目录再比较文件名。
    const QFileInfo target(path);
    const QFileInfo active(path_);
    const bool sameDirectory = target.absoluteDir() == active.absoluteDir();
    const auto name = target.fileName();
    if (sameDirectory && (name.compare(active.fileName(), Qt::CaseInsensitive) == 0
        || name.compare(active.fileName() + ".bak", Qt::CaseInsensitive) == 0))
    {
        return "请另选导出文件，避免覆盖配置或备份。";
    }
    QJsonObject root;
    root.insert("schemaVersion", 1);
    root.insert("ui", encode(value));
    return writeFile(path, QJsonDocument(root).toJson());
}

QString Settings::importAppearance(const QString &path, Appearance &value)
{
    QByteArray bytes;
    QJsonObject root;
    QString error = readFile(path, bytes);
    if (error.isEmpty())
    {
        error = parse(bytes, root);
    }
    if (!error.isEmpty())
    {
        return error;
    }

    // 外观交换文件只允许改变界面，不能借导入修改图库路径或窗口位置。
    const auto ui = root.value("ui").toObject();
    if (root.size() != 2 || ui.isEmpty())
    {
        return "请选择仅包含外观设置的文件。";
    }
    const auto allowed = encode(value);
    for (auto it = ui.begin(); it != ui.end(); ++it)
    {
        if (!allowed.contains(it.key()))
        {
            return "不支持的外观字段。" + it.key();
        }
    }
    return decode(ui, value);
}
