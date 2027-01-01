#include "Mcp.h"
#include "core/Commands.h"
#include "download/Input.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <limits>

namespace
{
struct ProtocolError
{
    int code;
    const char *message;
};

constexpr int maxLine = 4 * 1024 * 1024;

QJsonObject object(const QString &key, const QJsonValue &value)
{
    QJsonObject result;
    result.insert(key, value);
    return result;
}

// 工具发现和实际调用共用同一份参数约束，客户端不能借额外字段改写启动配置。
void validate(const QJsonObject &schema, const QJsonObject &args)
{
    const auto fields = schema.value("properties").toObject();
    for (const auto &key : schema.value("required").toArray())
    {
        if (!args.contains(key.toString()))
        {
            throw std::invalid_argument(("缺少参数 " + key.toString()).toStdString());
        }
    }
    for (auto it = args.begin(); it != args.end(); ++it)
    {
        const auto rule = fields.value(it.key()).toObject();
        const auto type = rule.value("type").toString();
        const auto value = it.value();
        const auto number = value.toInteger(-1);
        bool valid = false;
        if (type == "integer")
        {
            valid = number >= rule.value("minimum").toInteger() && number <= rule.value("maximum").toInteger();
        }
        else if (type == "string" && value.isString())
        {
            const auto text = value.toString();
            valid = text.size() <= rule.value("maxLength").toInt(maxLine)
                && (!rule.contains("enum") || rule.value("enum").toArray().contains(value))
                && (!rule.contains("pattern") || QRegularExpression(rule.value("pattern").toString()).match(text).hasMatch());
        }
        else if (type == "boolean")
        {
            valid = value.isBool();
        }
        else if (type == "array" && value.isArray())
        {
            const auto allowed = rule.value("items").toObject().value("enum").toArray();
            QJsonArray seen;
            valid = value.toArray().size() <= rule.value("maxItems").toInt();
            for (const auto &item : value.toArray())
            {
                if (!valid || !allowed.contains(item) || (rule.value("uniqueItems").toBool() && seen.contains(item)))
                {
                    valid = false;
                    break;
                }
                seen.append(item);
            }
        }
        if (!valid)
        {
            throw std::invalid_argument(("未知参数或取值无效 " + it.key().left(64)).toStdString());
        }
    }
}

QJsonObject writeCommand(const Settings &settings, QString name, QJsonObject args)
{
    // 工具名已经过当前连接的白名单核对。直接构建核心请求，不把输入再解释成 CLI 选项。
    const auto key = args.take("request_id").toString();
    args.insert("requestId", key.isEmpty() ? QUuid::createUuid().toString(QUuid::Id128) : key);
    args.insert("schemaVersion", 1);
    if (name == "task_create")
    {
        const auto input = parseInput(args.value("input").toString());
        if (!input.messages.isEmpty() || input.pages.isEmpty())
        {
            return Commands::reply(2, "请检查作品编号和页码，本次未创建任务。");
        }
        if (!args.contains("mode"))
        {
            args.insert("mode", "预览");
        }
    }
    if (!QFileInfo::exists(settings.databasePath()))
    {
        return Commands::reply(1, "请先在桌面端创建图库。");
    }
    args.insert("command", name.replace('_', ' '));
    auto result = runCommand(args, settings);
    // 巡检详情及底层 I/O 错误可能包含绝对路径，留在桌面端处理。
    if (name == "archive verify")
    {
        result.insert("findings", result.take("items").toArray().size());
    }
    if (result.value("code") == 4 && name == "library scan")
    {
        result.insert("message", "部分目录无法读取，请在桌面端检查扫描结果。");
        result.remove("errors");
    }
    if (result.value("code") == 1)
    {
        result.insert("message", "操作未完成，请在桌面端核对状态后再试。");
        result.remove("errors");
    }
    return result;
}

class Server
{
public:
    Server(const Settings &settings, bool writable) : settings_(settings)
    {
        QFile file(":/tools.json");
        if (!file.open(QFile::ReadOnly))
        {
            throw std::runtime_error("无法打开 MCP 工具目录。");
        }
        const auto catalog = QJsonDocument::fromJson(file.readAll()).object();
        const auto fields = catalog.value("fields").toObject();
        const auto tools = catalog.value("tools").toObject();
        for (auto it = tools.begin(); it != tools.end(); ++it)
        {
            const auto spec = it.value().toObject();
            const bool write = spec.value("write").toBool();
            if (write && !writable)
            {
                continue;
            }
            if (write)
            {
                writes_.insert(it.key());
            }
            const auto required = spec.value("required").toArray();
            auto keys = spec.value("optional").toArray();
            if (write && !required.contains("request_id"))
            {
                keys.append("request_id");
            }
            for (const auto &key : required)
            {
                keys.append(key);
            }
            QJsonObject properties;
            for (const auto &key : std::as_const(keys))
            {
                properties.insert(key.toString(), fields.value(key.toString()));
            }
            auto schema = object("type", "object");
            schema.insert("properties", properties);
            schema.insert("required", required);
            schema.insert("additionalProperties", false);
            auto hints = object("readOnlyHint", !write);
            hints.insert("destructiveHint", write);
            hints.insert("openWorldHint", spec.value("online").toBool());
            auto tool = object("name", it.key());
            tool.insert("description", spec.value("description"));
            tool.insert("inputSchema", schema);
            tool.insert("outputSchema", object("type", "object"));
            tool.insert("annotations", hints);
            tools_.insert(it.key(), tool);
            if (!write && spec.contains("resource"))
            {
                resources_.insert("pixivcollector://" + spec.value("resource").toString(), it.key());
            }
        }
        if (tools_.isEmpty())
        {
            throw std::runtime_error("MCP 工具目录为空。");
        }
    }

    QJsonObject handle(const QString &method, const QJsonObject &params)
    {
        if (method == "ping")
        {
            return QJsonObject();
        }
        if (method == "initialize" && !initialized_)
        {
            const auto version = params.value("protocolVersion").toString();
            if (version.isEmpty())
            {
                throw ProtocolError(-32602, "Missing protocolVersion");
            }
            auto info = object("name", "pixivcollector");
            info.insert("version", APP_VERSION);
            auto capabilities = object("tools", QJsonObject());
            capabilities.insert("resources", QJsonObject());
            auto reply = object("protocolVersion", version == "2025-06-18" ? version : QString("2025-11-25"));
            reply.insert("serverInfo", info);
            reply.insert("capabilities", capabilities);
            initialized_ = true;
            return reply;
        }
        if (!initialized_)
        {
            throw ProtocolError(-32002, "Initialize first");
        }
        if (method == "tools/list")
        {
            QJsonArray list;
            for (const auto &tool : std::as_const(tools_))
            {
                list.append(tool);
            }
            return object("tools", list);
        }
        if (method == "tools/call")
        {
            return call(params);
        }
        if (method == "resources/list" || method == "resources/templates/list")
        {
            const bool templates = method == "resources/templates/list";
            QJsonArray list;
            for (auto it = resources_.cbegin(); it != resources_.cend(); ++it)
            {
                if (it.key().endsWith("{id}") == templates)
                {
                    auto item = object("name", it.value());
                    item.insert("mimeType", "application/json");
                    item.insert(templates ? "uriTemplate" : "uri", it.key());
                    list.append(item);
                }
            }
            return object(templates ? "resourceTemplates" : "resources", list);
        }
        if (method == "resources/read")
        {
            return read(params.value("uri").toString());
        }
        throw ProtocolError(-32601, "Method not found");
    }

private:
    QJsonObject call(const QJsonObject &params) const
    {
        const auto name = params.value("name").toString();
        const auto tool = tools_.value(name).toObject();
        if (tool.isEmpty() || (params.contains("arguments") && !params.value("arguments").isObject()))
        {
            throw ProtocolError(-32602, "Unknown tool or invalid arguments");
        }
        const auto args = params.value("arguments").toObject();
        QJsonObject body;
        try
        {
            validate(tool.value("inputSchema").toObject(), args);
            body = writes_.contains(name) ? writeCommand(settings_, name, args)
                : queryLibrary(settings_.databasePath(), name, args);
        }
        catch (const std::invalid_argument &e)
        {
            body = Commands::reply(2, QString::fromUtf8(e.what()));
        }
        catch (const std::exception &)
        {
            body = Commands::reply(1, "无法访问图库，请检查桌面端配置、图库格式及权限。");
        }
        auto text = object("type", "text");
        text.insert("text", encode(body));
        QJsonArray content;
        content.append(text);
        auto result = object("content", content);
        result.insert("structuredContent", body);
        result.insert("isError", body.value("code").toInt() != 0);
        return result;
    }

    QJsonObject read(const QString &uri) const
    {
        auto name = resources_.value(uri);
        QJsonObject args;
        if (name.isEmpty() || uri.endsWith("{id}"))
        {
            const auto slash = uri.lastIndexOf('/');
            name = resources_.value(uri.left(slash + 1) + "{id}");
            const auto suffix = uri.mid(slash + 1);
            const auto id = suffix.toLongLong();
            if (name.isEmpty() || id <= 0 || QString::number(id) != suffix)
            {
                throw ProtocolError(-32002, "Resource unavailable");
            }
            args.insert("id", id);
        }
        auto request = object("name", name);
        request.insert("arguments", args);
        const auto result = call(request);
        if (result.value("isError").toBool())
        {
            throw ProtocolError(-32002, "Resource unavailable");
        }
        auto item = object("uri", uri);
        item.insert("mimeType", "application/json");
        item.insert("text", encode(result.value("structuredContent").toObject()));
        QJsonArray contents;
        contents.append(item);
        return object("contents", contents);
    }

    const Settings &settings_;
    QJsonObject tools_;
    QSet<QString> writes_;
    QMap<QString, QString> resources_;
    bool initialized_ = false;
};

QJsonObject respond(Server &server, const QByteArray &line, bool oversized)
{
    auto reply = object("jsonrpc", "2.0");
    reply.insert("id", QJsonValue::Null);
    try
    {
        if (oversized)
        {
            throw ProtocolError(-32600, "Request too large");
        }
        QJsonParseError error;
        const auto doc = QJsonDocument::fromJson(line, &error);
        if (error.error != QJsonParseError::NoError)
        {
            throw ProtocolError(-32700, "Parse error");
        }
        const auto request = doc.object();
        const auto method = request.value("method").toString();
        if (request.value("jsonrpc") != "2.0" || method.isEmpty())
        {
            throw ProtocolError(-32600, "Invalid request");
        }
        if (!request.contains("id"))
        {
            // 包括 notifications/initialized。通知不回包，也绝不执行无编号工具调用。
            return QJsonObject();
        }
        const auto id = request.value("id");
        if (!id.isString() && (!id.isDouble() || QJsonValue(id.toInteger()) != id))
        {
            throw ProtocolError(-32600, "Invalid request id");
        }
        reply.insert("id", id);
        if (request.contains("params") && !request.value("params").isObject())
        {
            throw ProtocolError(-32602, "Invalid params");
        }
        reply.insert("result", server.handle(method, request.value("params").toObject()));
    }
    catch (const ProtocolError &e)
    {
        auto error = object("code", e.code);
        error.insert("message", e.message);
        reply.insert("error", error);
    }
    return reply;
}
}

int serveMcp(QStringList args, QString config)
{
    const bool writable = args.removeAll("--allow-write");
    if (args.size() == 2 && args.first() == "--config" && !args.last().isEmpty())
    {
        config = QFileInfo(args.last()).absoluteFilePath();
    }
    else if (!args.isEmpty())
    {
        std::cerr << "Usage: PixivCollectorCLI mcp serve [--config FILE] [--allow-write]\n";
        return 2;
    }
    try
    {
        Settings settings(config);
        const auto error = settings.load(true);
        if (!error.isEmpty())
        {
            std::cerr << error.toStdString() << '\n';
            return 2;
        }
        Server server(settings, writable);
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
        std::cin.tie(nullptr);
        // 固定缓冲区，超长帧丢弃至换行，下一帧仍可正常处理。
        QByteArray buffer(maxLine + 2, Qt::Uninitialized);
        while (std::cin.good())
        {
            std::cin.getline(buffer.data(), buffer.size());
            const auto count = std::cin.gcount();
            if (!count)
            {
                break;
            }
            const bool oversized = count > maxLine + 1 || (std::cin.fail() && !std::cin.eof());
            if (oversized)
            {
                std::cin.clear();
                std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
            }
            const auto line = QByteArray::fromRawData(buffer.constData(), count - int(!std::cin.eof()));
            const auto response = respond(server, line, oversized);
            if (!response.isEmpty())
            {
                std::cout << encode(response).toStdString() << '\n' << std::flush;
            }
        }
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
