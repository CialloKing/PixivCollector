#include "core/Commands.h"
#include "Mcp.h"
#include "PixivClient.h"
#include "Runtime.h"
#include "accounts/Profiles.h"
#include "accounts/OAuth.h"
#include <QApplication>
#include <QDir>
#include <QJsonArray>
#include <QLocalSocket>
#include <QThread>
#include <qt_windows.h>
#include <cstdio>

namespace
{
std::atomic_bool interrupted = false;

BOOL WINAPI cancel(DWORD reason)
{
    if (reason == CTRL_C_EVENT || reason == CTRL_BREAK_EVENT)
    {
        interrupted = true;
        return TRUE;
    }
    return FALSE;
}

void print(FILE *stream, const QString &text)
{
    const auto bytes = (text + '\n').toUtf8();
    fwrite(bytes.constData(), 1, bytes.size(), stream);
    fflush(stream);
}

QJsonObject parse(QStringList args, QString &config)
{
    if (args.size() < 2)
    {
        throw std::invalid_argument("请指定命令，使用 --help 查看用法。");
    }
    QJsonObject request;
    request.insert("schemaVersion", 1);
    const auto name = args.at(0) + " " + args.at(1);
    args.remove(0, 2);
    request.insert("command", name);
    const QStringList commands =
    {
        "task list", "task run", "task pause", "task resume", "task cancel", "task create",
        "library scan", "archive verify", "archive pause"
    };
    if (!commands.contains(name))
    {
        throw std::invalid_argument("未知命令。");
    }
    if (name.startsWith("task ") && name != "task list" && name != "task create")
    {
        const auto id = args.value(0).toLongLong();
        if (id <= 0)
        {
            throw std::invalid_argument("请填写任务编号。");
        }
        request.insert("id", id);
        args.removeFirst();
    }
    request.insert("requestId", QUuid::createUuid().toString(QUuid::Id128));
    while (!args.isEmpty())
    {
        const auto option = args.takeFirst();
        const auto value = [&]()
        {
            if (args.isEmpty() || args.first().startsWith("--"))
            {
                throw std::invalid_argument("参数缺少值。");
            }
            return args.takeFirst();
        };
        if (option == "--config")
        {
            config = QFileInfo(value()).absoluteFilePath();
        }
        else if (option == "--request-id")
        {
            request.insert("requestId", value());
        }
        else if (option == "--root" && name == "library scan")
        {
            request.insert("root", QFileInfo(value()).absoluteFilePath());
        }
        else if (option == "--full" && (name == "library scan" || name == "archive verify"))
        {
            request.insert("full", true);
        }
        else if ((option == "--rate" && (name == "archive verify" || name == "task create"))
            || (option == "--resume" && name == "archive verify") || (option == "--priority" && name == "task create"))
        {
            bool ok = false;
            const int number = value().toInt(&ok);
            if (!ok || number < 0 || (option == "--resume" && !number))
            {
                throw std::invalid_argument("参数数值无效。");
            }
            request.insert(option.mid(2), number);
        }
        else if (name == "task create" && (option == "--uid" || option == "--input" || option == "--mode" || option == "--pattern"))
        {
            request.insert(option.mid(2), value());
        }
        else if (name == "task create" && option == "--description")
        {
            request.insert("description", true);
        }
        else if (name == "task create" && option == "--no-sidecar")
        {
            request.insert("sidecar", false);
        }
        else if (name == "task create" && option == "--no-embed-timeline")
        {
            request.insert("embedTimeline", false);
        }
        else if (name == "task create" && option == "--ugoira-formats")
        {
            request.insert("ugoiraFormats", QJsonArray::fromStringList(value().toLower().split(',')));
        }
        else
        {
            throw std::invalid_argument("命令含未知或不适用的参数。");
        }
    }
    if ((name == "library scan" && !request.contains("root"))
        || (name == "task create" && (!request.contains("uid") || !request.contains("input"))))
    {
        throw std::invalid_argument("缺少目录、账号或作品参数。");
    }
    return request;
}

void restore(Accounts &accounts, const QString &uid, QWidget &host)
{
    Profiles profiles;
    for (const auto &account : accounts.list())
    {
        if (account.uid != uid)
        {
            continue;
        }
        const auto grant = profiles.grant(account);
        if (grant.valid())
        {
            QEventLoop wait;
            const auto login = accounts.begin(uid);
            auto *auth = OAuth::create(accounts, login, profiles, &wait);
            QObject::connect(auth, &OAuth::finished, &wait, [&](const QString &actual, const QString &reason)
            {
                if (actual.isEmpty())
                {
                    print(stderr, reason);
                }
                wait.quit();
            });
            auth->login(grant);
            wait.exec();
            accounts.cancel(login);
            return;
        }
        if (!profiles.remembered(account) || !LoginView::available())
        {
            return;
        }
        const auto login = accounts.begin(uid);
        QEventLoop wait;
        LoginView view(&host);
        QObject::connect(&view, &LoginView::identity, &wait, [&](const QString &actual, const QString &name)
        {
            try
            {
                accounts.verify(login, actual, name);
            }
            catch (const std::exception &e)
            {
                print(stderr, QString::fromUtf8(e.what()));
            }
            wait.quit();
        });
        QObject::connect(&view, &LoginView::failed, &wait, &QEventLoop::quit);
        QTimer::singleShot(45000, &wait, &QEventLoop::quit);
        QTimer::singleShot(0, &view, [&]()
        {
            view.start(profiles.folder(account.profile), LoginView::Restore);
        });
        wait.exec();
        accounts.cancel(login);
        return;
    }
}
}

QJsonObject runCommand(QJsonObject request, const Settings &settings)
{
    const auto path = canonicalDatabase(settings.databasePath());
    const auto endpoint = Commands::endpoint(path);
    request.insert("library", endpoint);
    const auto bytes = encode(request).toUtf8() + '\n';
    if (bytes.size() > 65536)
    {
        return Commands::reply(2, "命令过长。");
    }
    std::unique_ptr<Library> library;
    try
    {
        library = std::make_unique<Library>(path, &settings);
    }
    catch (const Library::LockError &e)
    {
        // 只向持锁实例交付。握手失败绝不绕开图库锁。
        QLocalSocket socket;
        for (int attempt = 0; attempt < 20; ++attempt)
        {
            socket.connectToServer(endpoint);
            if (socket.waitForConnected(250))
            {
                break;
            }
            socket.abort();
            QThread::msleep(100);
        }
        if (socket.state() != QLocalSocket::ConnectedState)
        {
            return Commands::reply(1, QString::fromUtf8(e.what()) + " 无法连接同一图库的核心。");
        }
        socket.write(bytes);
        socket.flush();
        QByteArray data;
        while (!data.endsWith('\n') && !interrupted)
        {
            if (socket.bytesAvailable() || socket.waitForReadyRead(500))
            {
                data.append(socket.readAll());
            }
            else if (socket.state() != QLocalSocket::ConnectedState)
            {
                data.append(socket.readAll());
                break;
            }
        }
        if (interrupted)
        {
            return Commands::reply(5, "已停止等待，服务端操作可能仍在运行。");
        }
        const auto result = decode(QString::fromUtf8(data));
        if (result.value("schemaVersion") != 1 || !result.contains("code"))
        {
            return Commands::reply(1, "通信中断或协议不兼容，请核对原请求。");
        }
        return result;
    }
    if (!library->backupWarning.isEmpty())
    {
        print(stderr, library->backupWarning);
    }
    QWidget hidden;
    Engine engine(*library, nullptr, true);
    PixivClient client(engine, library->accounts(), &hidden);
    Commands commands(*library, engine);
    if (!commands.listening())
    {
        return Commands::reply(1, "无法启动本机命令管道。");
    }
    QObject::connect(&engine, &Engine::restoreAccount, &hidden, [&](const QString &uid)
    {
        restore(library->accounts(), uid, hidden);
    });
    QObject::connect(&commands, &Commands::progress, &hidden, [](const QString &text)
    {
        print(stderr, text);
    });
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &commands, [&]()
    {
        if (interrupted)
        {
            commands.interrupt();
            engine.stop();
        }
    });
    timer.start(100);
    return commands.submit(request);
}

int runCli(int argc, char **argv)
{
    QApplication app(argc, argv);
    // 两个入口共用同一应用数据目录，避免 Qt 按可执行文件名另选目录。
    QApplication::setApplicationName("PixivCollector");
    app.setQuitOnLastWindowClosed(false);
    SetConsoleCtrlHandler(cancel, TRUE);
    auto args = app.arguments().mid(1);
    QString config = QCoreApplication::applicationDirPath() + "/config/settings.json";
    if (args.value(0) == "mcp" && args.value(1) == "serve" && !args.contains("--help"))
    {
        return serveMcp(args.mid(2), config);
    }
    const bool json = args.removeAll("--json");
    QJsonObject result;
    try
    {
        if (args.contains("--help"))
        {
            result = Commands::reply(0, "PixivCollectorCLI 命令 [--json] [--config FILE] [--request-id ID]\n"
                "  library scan --root DIR [--full]\n  task list | task run|pause|resume|cancel ID\n"
                "  task create --uid UID --input PID [--mode 预览|直接下载|仅建档] [--rate KiB/s] [--pattern 模板] [--no-sidecar] [--description]\n"
                "              [--no-embed-timeline] [--ugoira-formats gif,webp,apng,webm,mp4]\n"
                "  archive verify [--full] [--rate KiB/s] [--resume ID] | archive pause\n"
                "  mcp serve [--config FILE] [--allow-write]  本地 stdio 服务，默认只读");
        }
        else
        {
            const auto request = parse(args, config);
            Settings settings(config);
            const auto error = settings.load();
            result = error.isEmpty() ? runCommand(request, settings) : Commands::reply(2, error);
        }
    }
    catch (const std::invalid_argument &e)
    {
        result = Commands::reply(2, QString::fromUtf8(e.what()));
    }
    catch (const std::exception &e)
    {
        result = Commands::reply(1, QString::fromUtf8(e.what()));
    }
    const auto code = result.value("code").toInt(1);
    if (json)
    {
        print(stdout, encode(result));
    }
    else
    {
        for (const auto &row : result.value("items").toArray())
        {
            print(stdout, encode(row.toObject()));
        }
        const auto id = result.value("operationId").toInteger();
        print(code ? stderr : stdout, (id ? QString("#%1 ").arg(id) : QString()) + result.value("message").toString());
    }
    return code;
}
