#include "Settings.h"
#include "download/Input.h"
#include "image/Convert.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>
#include <qt_windows.h>
#include <stdexcept>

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
    const auto cache = root.value("cache");
    const auto limit = cache.toObject().value("limitMiB");
    if ((!cache.isUndefined() && !cache.isObject()) || (!limit.isUndefined() && limit.toInt() < 1))
    {
        return "缓存容量必须为正整数（MiB）。";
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
    if (ui.contains("accent"))
    {
        const auto accent = ui.value("accent");
        // 空字符串跟随明暗主题。交换文件只接受 RGB 色值，不解析样式表或资源路径。
        static const QRegularExpression rgb(R"(\A#[0-9a-fA-F]{6}\z)");
        if (!accent.isString() || (!accent.toString().isEmpty() && !rgb.match(accent.toString()).hasMatch()))
        {
            return "强调色必须为空或 #RRGGBB 格式。";
        }
        next.accent = accent.toString();
    }
    if (ui.contains("animations"))
    {
        if (!ui.value("animations").isBool())
        {
            return "界面动效必须为布尔值。";
        }
        next.animations = ui.value("animations").toBool();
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
    ui.insert("accent", value.accent);
    ui.insert("animations", value.animations);
    return ui;
}
}

QString canonicalDatabase(const QString &path)
{
    const QFileInfo info(path);
    if (info.exists())
    {
        const auto filename = QDir::toNativeSeparators(info.absoluteFilePath()).toStdWString();
        const auto handle = CreateFileW(filename.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        BY_HANDLE_FILE_INFORMATION data = BY_HANDLE_FILE_INFORMATION();
        const bool ok = handle != INVALID_HANDLE_VALUE && GetFileInformationByHandle(handle, &data);
        if (handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(handle);
        }
        // 多个硬链接会各自生成锁和 WAL，不能作为独立图库打开。
        if (!ok || data.nNumberOfLinks != 1 || !info.isFile() || info.canonicalFilePath().isEmpty())
        {
            throw std::runtime_error("图库不可读或存在多个硬链接。");
        }
        return info.canonicalFilePath();
    }
    const auto dir = info.absoluteDir().canonicalPath();
    return dir.isEmpty() ? info.absoluteFilePath() : QDir(dir).filePath(info.fileName());
}

namespace
{
QJsonObject merge(QJsonObject base, const QJsonObject &overrides)
{
    for (auto it = overrides.begin(); it != overrides.end(); ++it)
    {
        base.insert(it.key(), it->isObject() && base.value(it.key()).isObject()
            ? QJsonValue(merge(base.value(it.key()).toObject(), it->toObject())) : QJsonValue(it.value()));
    }
    return base;
}
}

QJsonObject taskOptions(const QJsonObject &config, const QString &uid, const QJsonObject &task,
    const QJsonObject &once)
{
    QJsonObject options;
    options.insert("rate", 0);
    options.insert("priority", 2);
    options.insert("sidecar", true);
    options.insert("description", false);
    options.insert("embedTimeline", true);
    options.insert("ugoiraFormats", QJsonArray());
    options.insert("pattern", defaultPattern);
    options.insert("mode", "预览");
    QJsonObject from;
    const auto overlay = [&](const QString &name, const QJsonObject &layer, bool trusted = false)
    {
        static const QStringList keys =
        {
            "rate", "priority", "mode", "pattern", "sidecar", "description", "filter", "reviewDays",
            "embedTimeline", "ugoiraFormats"
        };
        QJsonObject allowed;
        for (auto it = layer.begin(); it != layer.end(); ++it)
        {
            if (trusted || keys.contains(it.key()))
            {
                allowed.insert(it.key(), it.value());
                from.insert(it.key(), name);
            }
        }
        options = merge(options, allowed);
    };
    overlay("global", config.value("download").toObject());
    overlay("pixiv", config.value("sources").toObject().value("pixiv").toObject());
    overlay("account", config.value("accounts").toObject().value(uid).toObject());
    overlay("task", task, true);
    overlay("once", once);
    const QStringList modes =
    {
        "预览", "直接下载", "仅建档"
    };
    if (!modes.contains(options.value("mode").toString()) || !options.value("sidecar").isBool()
        || !options.value("description").isBool() || !options.value("pattern").isString()
        || !options.value("embedTimeline").isBool()
        || options.value("rate").toInt(-1) < 0 || options.value("priority").toInt(-1) < 0
        || (options.contains("filter") && !options.value("filter").isObject()))
    {
        throw std::invalid_argument("下载配置类型或范围错误。");
    }
    Ugoira::selectedFormats(options.value("ugoiraFormats"));
    options.insert("optionSources", from);
    return options;
}

Settings::Settings(const QString &path) : path_(path)
{
}

QString Settings::load(bool readOnly)
{
    const auto dir = QFileInfo(path_).absoluteDir();
    QTemporaryFile probe(dir.filePath(".write-XXXXXX"));
    if (!readOnly && (!dir.mkpath(".") || !probe.open()))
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
    return path("library", "database", "data/library.db");
}

QString Settings::path(const QString &section, const QString &key, const QString &fallback) const
{
    auto value = root_.value(section).toObject().value(key).toString().trimmed();
    auto base = QFileInfo(path_).absoluteDir();
    if (base.dirName() == "config")
    {
        base.cdUp();
    }
    return QDir::cleanPath(base.absoluteFilePath(value.isEmpty() ? fallback : value));
}

QString Settings::configure(const QJsonObject &changes)
{
    auto next = merge(root_, changes);
    next.insert("schemaVersion", 1);
    QJsonObject checked;
    auto problem = parse(QJsonDocument(next).toJson(), checked);
    if (!problem.isEmpty())
    {
        return problem;
    }
    const auto previous = root_;
    root_ = checked;
    problem = save(appearance(), window(), true);
    if (!problem.isEmpty())
    {
        root_ = previous;
    }
    return problem;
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
