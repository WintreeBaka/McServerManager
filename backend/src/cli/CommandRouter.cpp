#include "cli/CommandRouter.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <memory>

#include "backup/BackupService.h"
#include "cli/ConfirmationService.h"
#include "config/ConfigManager.h"
#include "config/ConfigSchema.h"
#include "core/AppPaths.h"
#include "core/Archive.h"
#include "core/Logger.h"
#include "core/ProcessRunner.h"
#include "core/StringUtil.h"
#include "docker/DockerManager.h"
#include "docker/TemplateWriter.h"
#include "java/JavaManager.h"
#include "maintenance/CleanupService.h"
#include "net/HttpClient.h"
#include "net/VersionResolver.h"
#include "plugin/PackageManager.h"
#include "plugin/PluginManager.h"
#include "plugin/PluginRuntime.h"
#include "schedule/Scheduler.h"
#include "server/ServerInstaller.h"
#include "server/ServerLifecycle.h"
#include "server/ServerStore.h"

namespace mcsm {

CommandRouter::CommandRouter(const QStringList &arguments)
    : m_args(arguments)
{
    const QStringList positionals = m_args.positionals();
    if (positionals.isEmpty()) {
        m_command = QStringLiteral("help");
    } else {
        m_command = positionals.first().toLower();
        if (positionals.size() > 1)
            m_sub = positionals.at(1).toLower();
    }
    if (m_command == QLatin1String("server") && m_sub == QLatin1String("logs")
        && m_args.boolValue(QStringLiteral("follow"), false)) {
        m_streaming = true;
    }
}

QStringList CommandRouter::helpLines() const
{
    return {
        QStringLiteral("McServerManager backend (mcsm-cli)"),
        QString(),
        QStringLiteral("  doctor                                    环境自检"),
        QStringLiteral("  types                                     支持的服务端类型"),
        QStringLiteral("  versions --type <paper>                   可用游戏版本列表"),
        QStringLiteral("  java --action list|ensure [--major 17]    JDK 镜像管理"),
        QStringLiteral("  install --name X --type paper --version 1.20.4 [--port 25565]"),
        QStringLiteral("  server list|get|start|stop|restart|kill|status|delete ..."),
        QStringLiteral("  confirm issue --action <name> --target <exact-target>"),
        QStringLiteral("  server logs --id X [--tail 200] [--follow]"),
        QStringLiteral("  server command --id X --command \"say hi\""),
        QStringLiteral("  config schema|read|apply|raw|validate|backups|rollback --id X"),
        QStringLiteral("  config apply --id X --values '{...}' | --values-file values.json"),
        QStringLiteral("  backup list|create|restore|remove|schedule --id X"),
        QStringLiteral("  plugin sources|search|install|list|remove|toggle --id X"),
        QStringLiteral("  plugin packages [--enabled]                  已安装的扩展插件包"),
        QStringLiteral("  plugin package install --zip <file> | --url <url> [--force]"),
        QStringLiteral("  plugin package info|enable|disable|remove --name <plugin-id>"),
        QStringLiteral("  plugin package permissions --name <id> [--grant a,b | --revoke-all]"),
        QStringLiteral("  plugin package install ... [--grant a,b | --grant-all]"),
        QStringLiteral("  plugin package inspect --zip <file>          预览插件包（不安装）"),
        QStringLiteral("  plugin call --name <id> --method <name> [--params '{...}']"),
        QStringLiteral("  plugin hook --name <id>|--all --hook <name> [--payload '{...}']"),
        QStringLiteral("  plugin service start|stop|status --name <id> 支持库 / Web 面板服务"),
        QStringLiteral("  plugin api                                  插件接口清单（机器可读）"),
        QStringLiteral("  schedule tick|status                     定时备份守护进程"),
        QStringLiteral("  maintenance clean                        清理日志、缓存和临时文件"),
        QStringLiteral("  settings get|set"),
        QString(),
        QStringLiteral("Global flags: --json --pretty --verbose --quiet --home <dir>"),
    };
}

Result CommandRouter::run()
{
    if (m_streaming)
        return Result::ok();
    if (m_command == QLatin1String("help") || m_command == QLatin1String("--help")) {
        return Result::ok(QJsonObject {
            {QStringLiteral("usage"), QJsonArray::fromStringList(helpLines())},
        });
    }
    return dispatch(m_command);
}

Result CommandRouter::dispatch(const QString &command)
{
    if (command == QLatin1String("doctor"))
        return cmdDoctor();
    if (command == QLatin1String("types"))
        return cmdTypes();
    if (command == QLatin1String("versions"))
        return cmdVersions();
    if (command == QLatin1String("java"))
        return cmdJava();
    if (command == QLatin1String("install") || command == QLatin1String("create"))
        return cmdInstall();
    if (command == QLatin1String("server"))
        return cmdServer();
    if (command == QLatin1String("config"))
        return cmdConfig();
    if (command == QLatin1String("backup"))
        return cmdBackup();
    if (command == QLatin1String("plugin"))
        return cmdPlugin();
    if (command == QLatin1String("schedule") || command == QLatin1String("daemon"))
        return cmdSchedule();
    if (command == QLatin1String("settings"))
        return cmdSettings();
    if (command == QLatin1String("maintenance"))
        return cmdMaintenance();
    if (command == QLatin1String("confirm"))
        return cmdConfirm();
    if (command == QLatin1String("version")) {
        return Result::ok(QJsonObject {
            {QStringLiteral("name"), QStringLiteral("mcsm-cli")},
            {QStringLiteral("version"), QCoreApplication::applicationVersion()},
            {QStringLiteral("home"), AppPaths::root()},
            {QStringLiteral("userAgent"), HttpClient::userAgent()},
        });
    }
    return Result::fail(QStringLiteral("UNKNOWN_COMMAND"),
                        QStringLiteral("未知命令 '%1'").arg(command),
                        QStringLiteral("执行 `mcsm-cli help` 查看可用命令"));
}

Result CommandRouter::cmdMaintenance()
{
    if (m_sub != QLatin1String("clean")) {
        return Result::fail(QStringLiteral("UNKNOWN_COMMAND"),
                            QStringLiteral("未知维护命令 '%1'").arg(m_sub),
                            QStringLiteral("可用命令：maintenance clean"));
    }
    return CleanupService::clean();
}

Result CommandRouter::cmdDoctor()
{
    const DockerStatus docker = DockerManager::status();
    const JavaManager::HostJava hostJava = JavaManager::detectHostJava();

    QJsonObject host;
    host.insert(QStringLiteral("os"), QSysInfo::prettyProductName());
    host.insert(QStringLiteral("arch"), QSysInfo::currentCpuArchitecture());
    host.insert(QStringLiteral("dataRoot"), AppPaths::root());
    host.insert(QStringLiteral("backend"), QCoreApplication::applicationFilePath());
    host.insert(QStringLiteral("qtVersion"), QLatin1String(qVersion()));

    QJsonObject java;
    java.insert(QStringLiteral("hostFound"), hostJava.found);
    java.insert(QStringLiteral("hostVersion"), hostJava.version);
    java.insert(QStringLiteral("hostMajor"), hostJava.major);
    java.insert(QStringLiteral("images"), QJsonArray::fromStringList(JavaManager::installedImages()));
    java.insert(QStringLiteral("strategy"), QStringLiteral("docker"));
    java.insert(QStringLiteral("overview"), JavaManager::overview());

    QJsonObject tools;
    tools.insert(QStringLiteral("docker"), docker.toJson());
    tools.insert(QStringLiteral("tar"), ProcessRunner::programExists(QStringLiteral("tar")));
    tools.insert(QStringLiteral("tarPath"),
                 ProcessRunner::resolveProgram({QStringLiteral("tar"),
                                                QStringLiteral("C:/Windows/System32/tar.exe")}));
    tools.insert(QStringLiteral("powershell"), ProcessRunner::programExists(QStringLiteral("powershell")));

    Result result = Result::ok(QJsonObject {
        {QStringLiteral("host"), host},
        {QStringLiteral("docker"), docker.toJson()},
        {QStringLiteral("java"), java},
        {QStringLiteral("tools"), tools},
        {QStringLiteral("serverCount"), ServerStore().all().size()},
        {QStringLiteral("supportedTypes"), QJsonArray::fromStringList(VersionResolver::supportedTypes())},
    });
    if (!docker.cliFound)
        result.warn(QStringLiteral("未检测到 docker 命令，请先安装 Docker Desktop"));
    else if (!docker.daemonRunning)
        result.warn(QStringLiteral("Docker 服务未运行：%1").arg(docker.error));
    return result;
}

Result CommandRouter::cmdTypes()
{
    QJsonArray types;
    const QVector<QPair<QString, QString>> known = {
        {QStringLiteral("vanilla"), QStringLiteral("官方原版服务端，最稳定，不支持插件")},
        {QStringLiteral("paper"), QStringLiteral("PaperMC，性能优秀，支持 Bukkit 插件（推荐）")},
        {QStringLiteral("purpur"), QStringLiteral("Purpur，Paper 的分支，可调参数更多")},
        {QStringLiteral("fabric"), QStringLiteral("Fabric Loader，适合使用模组 (mods)")},
    };
    for (const auto &entry : known) {
        types.append(QJsonObject {{QStringLiteral("id"), entry.first},
                                  {QStringLiteral("label"), entry.first},
                                  {QStringLiteral("description"), entry.second},
                                  {QStringLiteral("supportsPlugins"),
                                   entry.first == QLatin1String("paper")
                                       || entry.first == QLatin1String("purpur")}});
    }
    return Result::ok(QJsonObject {{QStringLiteral("types"), types}});
}

Result CommandRouter::cmdVersions()
{
    const QString type = m_args.value(QStringLiteral("type"), QStringLiteral("paper"));
    QString error;
    const QVector<ResolvedServer> metadata = VersionResolver::listVersionMetadata(type, &error);
    if (metadata.isEmpty()) {
        return Result::fail(QStringLiteral("VERSION_LIST_FAILED"),
                            QStringLiteral("无法获取 %1 的版本列表").arg(type),
                            error.isEmpty() ? QStringLiteral("请检查网络连接") : error);
    }
    QJsonArray versions;
    for (const ResolvedServer &item : metadata) {
        QJsonObject object;
        object.insert(QStringLiteral("id"), item.mcVersion);
        object.insert(QStringLiteral("type"), item.type);
        object.insert(QStringLiteral("javaMajor"), item.javaMajor);
        object.insert(QStringLiteral("javaLabel"), VersionResolver::javaLabel(item.javaMajor));
        object.insert(QStringLiteral("javaImage"), VersionResolver::javaImage(item.javaMajor));
        object.insert(QStringLiteral("releaseTime"), item.releaseTime);
        object.insert(QStringLiteral("channel"), item.channel);
        versions.append(object);
    }
    return Result::ok(QJsonObject {{QStringLiteral("type"), type},
                                   {QStringLiteral("count"), versions.size()},
                                   {QStringLiteral("versions"), versions}});
}

Result CommandRouter::cmdJava()
{
    const QString action = m_args.value(QStringLiteral("action"), QStringLiteral("list"));
    if (action == QLatin1String("list"))
        return Result::ok(JavaManager::overview());
    if (action == QLatin1String("releases")) {
        QString error;
        const QVector<JavaRelease> releases = VersionResolver::listJavaReleases(&error);
        if (releases.isEmpty()) {
            return Result::fail(QStringLiteral("JAVA_LIST_FAILED"),
                                QStringLiteral("无法从 Adoptium 获取 JDK 版本列表"),
                                error.isEmpty() ? QStringLiteral("请检查网络连接") : error);
        }
        QJsonArray array;
        for (const JavaRelease &release : releases) {
            array.append(QJsonObject {
                {QStringLiteral("major"), release.major},
                {QStringLiteral("lts"), release.lts},
                {QStringLiteral("label"), VersionResolver::javaLabel(release.major)},
                {QStringLiteral("image"), VersionResolver::javaImage(release.major)},
            });
        }
        return Result::ok(QJsonObject {
            {QStringLiteral("source"), QStringLiteral("Adoptium API")},
            {QStringLiteral("releases"), array},
        });
    }
    if (action == QLatin1String("ensure")) {
        const int major = m_args.intValue(QStringLiteral("major"), 17);
        QString error;
        if (!JavaManager::ensureImageForMajor(major, &error)) {
            return Result::fail(QStringLiteral("IMAGE_PULL_FAILED"),
                                QStringLiteral("JDK 镜像准备失败"), error);
        }
        return Result::ok(QJsonObject {{QStringLiteral("image"), JavaManager::imageForMajor(major)},
                                       {QStringLiteral("major"), major}});
    }
    if (action == QLatin1String("scan")) {
        const QVector<JavaManager::HostJdk> jdks = JavaManager::scanHostJdks();
        QJsonArray array;
        for (const JavaManager::HostJdk &jdk : jdks)
            array.append(jdk.toJson());
        return Result::ok(QJsonObject {{QStringLiteral("count"), array.size()},
                                       {QStringLiteral("jdks"), array}});
    }
    return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                        QStringLiteral("未知 action '%1'").arg(action));
}

Result CommandRouter::cmdInstall()
{
    InstallRequest request;
    request.name = m_args.value(QStringLiteral("name"));
    request.type = m_args.value(QStringLiteral("type"), QStringLiteral("paper"));
    request.mcVersion = m_args.value(QStringLiteral("version"), m_args.value(QStringLiteral("mc-version")));
    request.preferredId = m_args.value(QStringLiteral("id"));
    request.port = m_args.intValue(QStringLiteral("port"), 0);
    request.rconPort = m_args.intValue(QStringLiteral("rcon-port"), 0);
    request.memory = m_args.value(QStringLiteral("memory"), QStringLiteral("4G"));
    request.memoryLimit = m_args.value(QStringLiteral("memory-limit"));
    request.levelName = m_args.value(QStringLiteral("level-name"), QStringLiteral("world"));
    request.motd = m_args.value(QStringLiteral("motd"));
    request.gamemode = m_args.value(QStringLiteral("gamemode"));
    request.difficulty = m_args.value(QStringLiteral("difficulty"));
    request.maxPlayers = m_args.intValue(QStringLiteral("max-players"), 20);
    request.javaMajor = m_args.intValue(QStringLiteral("java"), 0);
    request.image = m_args.value(QStringLiteral("image"));
    request.javaOptions = m_args.value(QStringLiteral("java-options"));
    request.acceptEula = m_args.boolValue(QStringLiteral("eula"), false);
    request.manual = m_args.boolValue(QStringLiteral("manual"), false);
    request.manualJarPath = m_args.value(QStringLiteral("jar"));
    request.runtime = m_args.value(QStringLiteral("runtime"), QStringLiteral("docker"));
    request.jdkHome = m_args.value(QStringLiteral("jdk-home"), m_args.value(QStringLiteral("jdk")));
    request.skipDocker = m_args.boolValue(QStringLiteral("skip-docker"), false);
    request.autoStart = m_args.boolValue(QStringLiteral("auto-start"), false);
    request.autoRestart = m_args.boolValue(QStringLiteral("auto-restart"), true);
    request.overrides = m_args.jsonObject(QStringLiteral("overrides"));
    if (request.manual) {
        request.mcVersion = m_args.value(QStringLiteral("version"), QStringLiteral("自定义"));
        if (request.type.isEmpty())
            request.type = QStringLiteral("paper");
    }
    if (!StringUtil::isSafeLevelName(request.levelName))
        return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                            QStringLiteral("levelName 只允许 1-64 位字母、数字、空格、点、下划线和短横线，且不能包含 .."));
    QString propertyError;
    if (!ConfigManager::isSafePropertyPair(QStringLiteral("motd"), request.motd, &propertyError))
        return Result::fail(QStringLiteral("INVALID_ARGUMENT"), propertyError);

    ServerStore store;
    InstallProgressFn progress;
    if (m_args.boolValue(QStringLiteral("progress"), false)) {
        progress = [](const QString &stage, int percent, const QString &detail) {
            QJsonObject line;
            line.insert(QStringLiteral("type"), QStringLiteral("progress"));
            line.insert(QStringLiteral("stage"), stage);
            line.insert(QStringLiteral("percent"), percent);
            line.insert(QStringLiteral("detail"), detail);
            const QByteArray bytes = QJsonDocument(line).toJson(QJsonDocument::Compact) + "\n";
            fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
            fflush(stdout);
        };
    }
    return ServerInstaller::install(store, request, progress);
}

Result CommandRouter::cmdServer()
{
    ServerStore store;
    const QString action = m_args.positional(1, QStringLiteral("list"));
    const QString id = m_args.value(QStringLiteral("id"), m_args.positional(2));

    if (action == QLatin1String("list")) {
        if (!store.isHealthy())
            return Result::fail(QStringLiteral("STORE_CORRUPT"),
                                QStringLiteral("服务器注册表损坏，已停止读取以免覆盖数据"),
                                store.lastError());
        QJsonArray array;
        for (const ServerRecord &record : store.all())
            array.append(ServerLifecycle::status(record, m_args.boolValue(QStringLiteral("stats"), false)));
        return Result::ok(QJsonObject {{QStringLiteral("count"), array.size()},
                                       {QStringLiteral("servers"), array},
                                       {QStringLiteral("home"), AppPaths::root()}});
    }
    if (action == QLatin1String("refresh"))
        return ServerLifecycle::refreshAll(store);

    if (action == QLatin1String("register")) {
        const QString file = m_args.value(QStringLiteral("file"));
        if (file.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("缺少 --file 参数"));
        QFile input(file);
        if (!input.open(QIODevice::ReadOnly) || input.size() <= 0 || input.size() > 1024 * 1024)
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("服务器记录文件不存在、为空或超过 1 MiB"));
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(input.readAll(), &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("服务器记录不是合法 JSON 对象"),
                                parseError.errorString());
        const ServerRecord record = ServerRecord::fromJson(document.object());
        QString addError;
        if (!store.add(record, &addError))
            return Result::fail(QStringLiteral("STORE_ERROR"),
                                QStringLiteral("注册服务器失败"), addError);
        return Result::ok(record.toJson(true));
    }

    if (id.isEmpty())
        return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                            QStringLiteral("缺少 --id 参数"));

    const ServerRecord record = store.get(id);
    if (record.id.isEmpty())
        return Result::fail(QStringLiteral("NOT_FOUND"), QStringLiteral("服务器 %1 不存在").arg(id));

    if (action == QLatin1String("get") || action == QLatin1String("status")) {
        QJsonObject object = ServerLifecycle::status(record, true);
        object.insert(QStringLiteral("schedule"), BackupService::scheduleInfo(record));
        object.insert(QStringLiteral("logTail"),
                      QJsonArray::fromStringList(ServerLifecycle::logTail(record, 60)));
        return Result::ok(object);
    }
    if (action == QLatin1String("logs")) {
        const QStringList lines = ServerLifecycle::logTail(record, m_args.intValue(QStringLiteral("tail"), 200));
        return Result::ok(QJsonObject {{QStringLiteral("id"), id},
                                       {QStringLiteral("lines"), QJsonArray::fromStringList(lines)},
                                       {QStringLiteral("text"), lines.join(QLatin1Char('\n'))}});
    }
    if (action == QLatin1String("start")) {
        return ServerLifecycle::start(store, id, m_args.intValue(QStringLiteral("wait"), 90)).toResult();
    }
    if (action == QLatin1String("restart"))
        return ServerLifecycle::restart(store, id, m_args.intValue(QStringLiteral("wait"), 90));
    if (action == QLatin1String("stop"))
        return ServerLifecycle::stop(store, id, m_args.boolValue(QStringLiteral("force"), false));
    if (action == QLatin1String("kill"))
        return ServerLifecycle::kill(store, id);
    if (action == QLatin1String("command")) {
        const QString command = m_args.value(QStringLiteral("command"), m_args.positional(3));
        return ServerLifecycle::sendCommand(store, id, command);
    }
    if (action == QLatin1String("update") || action == QLatin1String("set")) {
        ServerRecord updated = record;
        bool changed = false;
        auto applyText = [&](const QString &flag, QString *field) {
            if (!m_args.has(flag))
                return;
            *field = m_args.value(flag);
            changed = true;
        };
        applyText(QStringLiteral("name"), &updated.name);
        applyText(QStringLiteral("memory"), &updated.memory);
        applyText(QStringLiteral("memory-limit"), &updated.memoryLimit);
        applyText(QStringLiteral("java-options"), &updated.extraJavaOptions);
        applyText(QStringLiteral("start-script"), &updated.startScriptExtra);
        applyText(QStringLiteral("image"), &updated.image);
        applyText(QStringLiteral("type"), &updated.type);
        applyText(QStringLiteral("mc-version"), &updated.mcVersion);
        applyText(QStringLiteral("level-name"), &updated.levelName);
        applyText(QStringLiteral("motd"), &updated.motd);
        const bool sourceChanged =
            m_args.has(QStringLiteral("type")) || m_args.has(QStringLiteral("mc-version"));
        updated.type = updated.type.trimmed().toLower();
        updated.mcVersion = updated.mcVersion.trimmed();
        if (sourceChanged) {
            if (!VersionResolver::isSupported(updated.type)) {
                return Result::fail(
                    QStringLiteral("UNSUPPORTED_TYPE"),
                    QStringLiteral("暂不支持的服务端类型：%1").arg(updated.type),
                    QStringLiteral("支持：%1")
                        .arg(VersionResolver::supportedTypes().join(QStringLiteral(", "))));
            }
            static const QRegularExpression versionPattern(
                QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._+-]{0,63}$"));
            if (updated.mcVersion.isEmpty() || !versionPattern.match(updated.mcVersion).hasMatch()) {
                return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                    QStringLiteral("Minecraft 版本格式无效"));
            }
            updated.manualInstall = false;
        }
        if (m_args.has(QStringLiteral("level-name"))
            && !StringUtil::isSafeLevelName(updated.levelName))
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("levelName 只允许 1-64 位字母、数字、空格、点、下划线和短横线，且不能包含 .."));
        QString propertyError;
        if (m_args.has(QStringLiteral("motd"))
            && !ConfigManager::isSafePropertyPair(QStringLiteral("motd"), updated.motd, &propertyError))
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"), propertyError);
        if (m_args.has(QStringLiteral("port"))) {
            updated.port = m_args.intValue(QStringLiteral("port"), updated.port);
            changed = true;
        }
        if (m_args.has(QStringLiteral("eula"))) {
            updated.eulaAccepted = m_args.boolValue(QStringLiteral("eula"), updated.eulaAccepted);
            changed = true;
        }
        if (m_args.has(QStringLiteral("auto-restart"))) {
            updated.autoRestart = m_args.boolValue(QStringLiteral("auto-restart"), updated.autoRestart);
            changed = true;
        }
        if (m_args.has(QStringLiteral("auto-start"))) {
            updated.autoStart = m_args.boolValue(QStringLiteral("auto-start"), updated.autoStart);
            changed = true;
        }
        if (m_args.has(QStringLiteral("java"))) {
            updated.javaMajor = m_args.intValue(QStringLiteral("java"), updated.javaMajor);
            if (!m_args.has(QStringLiteral("image")))
                updated.image = VersionResolver::javaImage(updated.javaMajor);
            changed = true;
        }
        if (updated.image.isEmpty())
            updated.image = VersionResolver::javaImage(updated.javaMajor);
        if (!changed)
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("没有提供需要更新的字段"));

        const bool recreate = m_args.boolValue(QStringLiteral("recreate"), false);
        if (sourceChanged && !recreate) {
            return Result::fail(
                QStringLiteral("INVALID_ARGUMENT"),
                QStringLiteral("修改服务端类型或 Minecraft 版本必须同时重建容器"));
        }
        const QRegularExpression memoryPattern(
            QStringLiteral("^[1-9][0-9]*(?:\\.[0-9]+)?[kKmMgG]$"));
        if ((recreate || m_args.has(QStringLiteral("memory")))
            && !memoryPattern.match(updated.memory).hasMatch()) {
            return Result::fail(
                QStringLiteral("INVALID_ARGUMENT"),
                QStringLiteral("JVM 堆内存格式无效，请使用例如 2G、4096M 或 512m"));
        }
        if ((recreate || m_args.has(QStringLiteral("memory-limit")))
            && !updated.memoryLimit.isEmpty()
            && !memoryPattern.match(updated.memoryLimit).hasMatch()) {
            return Result::fail(
                QStringLiteral("INVALID_ARGUMENT"),
                QStringLiteral("容器内存限制格式无效，请使用例如 4G、4096M 或 512m"));
        }
        if ((recreate || m_args.has(QStringLiteral("java")))
            && (updated.javaMajor < 8 || updated.javaMajor > 99)) {
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("Java 主版本必须在 8 到 99 之间"));
        }
        const QRegularExpression imagePattern(
            QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._/:@-]{0,255}$"));
        if ((recreate || m_args.has(QStringLiteral("image")))
            && !imagePattern.match(updated.image).hasMatch()) {
            return Result::fail(
                QStringLiteral("INVALID_ARGUMENT"),
                QStringLiteral("容器镜像名称无效，只允许字母、数字和 . _ / : @ -"));
        }
        const QRegularExpression controlCharacters(
            QStringLiteral("[\\x00-\\x1F\\x7F]"));
        if ((recreate || m_args.has(QStringLiteral("java-options")))
            && controlCharacters.match(updated.extraJavaOptions).hasMatch()) {
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("JVM 启动参数不能包含换行或控制字符"));
        }
        if ((recreate || m_args.has(QStringLiteral("start-script")))
            && (updated.startScriptExtra.size() > 16384
                || updated.startScriptExtra.contains(QChar::Null))) {
            return Result::fail(
                QStringLiteral("INVALID_ARGUMENT"),
                QStringLiteral("启动脚本附加命令不能超过 16384 个字符，且不能包含空字符"));
        }

        bool wasRunning = false;
        std::unique_ptr<QTemporaryDir> staging;
        QString stagedJarPath;
        if (recreate) {
            if (updated.usesHostJdk()) {
                return Result::fail(
                    QStringLiteral("UNSUPPORTED_RUNTIME"),
                    QStringLiteral("该服务器使用本机 JDK，不使用可重建的容器"));
            }
            const Result confirmed = requireConfirmation(QStringLiteral("container.rebuild"), id);
            if (!confirmed.isOk())
                return confirmed;

            const ContainerState current = DockerManager::inspectState(id);
            if (!current.ok || current.state == QLatin1String("unknown")) {
                return Result::fail(
                    QStringLiteral("DOCKER_UNAVAILABLE"),
                    QStringLiteral("无法确认当前容器状态，未修改服务器"),
                    current.error);
            }

            if (sourceChanged) {
                ResolvedServer resolved;
                QString resolveError;
                if (!VersionResolver::resolve(updated.type, updated.mcVersion, &resolved,
                                              &resolveError)) {
                    return Result::fail(
                        QStringLiteral("VERSION_RESOLVE_FAILED"),
                        QStringLiteral("无法获取 %1 %2 的服务端下载信息")
                            .arg(updated.type, updated.mcVersion),
                        resolveError);
                }
                updated.jarUrl = resolved.jarUrl;
                updated.sha1 = resolved.sha1;
                updated.sha256 = resolved.sha256;
                updated.jarSize = resolved.sizeBytes;
                updated.jarName = QStringLiteral("server.jar");
                updated.build = resolved.build;
                if (!m_args.has(QStringLiteral("java"))) {
                    updated.javaMajor = resolved.javaMajor;
                    if (!m_args.has(QStringLiteral("image")))
                        updated.image = VersionResolver::javaImage(updated.javaMajor);
                }

                staging = std::make_unique<QTemporaryDir>(
                    QDir(record.dir).filePath(QStringLiteral(".container-update-XXXXXX")));
                if (!staging->isValid()) {
                    return Result::fail(QStringLiteral("IO_ERROR"),
                                        QStringLiteral("无法创建更新暂存目录"),
                                        staging->errorString());
                }
                ServerRecord downloadRecord = updated;
                downloadRecord.dir = staging->path();
                QString downloadError;
                if (!ServerInstaller::downloadJar(&downloadRecord, &downloadError,
                                                  InstallProgressFn())) {
                    return Result::fail(QStringLiteral("DOWNLOAD_FAILED"),
                                        QStringLiteral("下载并校验新服务端失败，服务器未修改"),
                                        downloadError);
                }
                stagedJarPath = downloadRecord.jarPath();
            }

            // Pull the replacement image before stopping the server so a slow or
            // unavailable registry does not extend the current downtime.
            QString imageError;
            if (!DockerManager::ensureImage(updated.image, &imageError)) {
                return Result::fail(QStringLiteral("IMAGE_UNAVAILABLE"),
                                    QStringLiteral("无法准备新容器镜像，服务器未修改"),
                                    imageError);
            }

            wasRunning = current.state == QLatin1String("running")
                         || current.state == QLatin1String("paused")
                         || current.state == QLatin1String("restarting");
            if (wasRunning) {
                const Result stopped = ServerLifecycle::stop(store, id, false);
                if (!stopped.isOk())
                    return stopped;
            } else if (current.exists) {
                const ProcessResult removed = DockerManager::removeContainer(id, true);
                if (!removed.ok()) {
                    return Result::fail(QStringLiteral("REMOVE_CONTAINER_FAILED"),
                                        QStringLiteral("无法移除旧容器，服务器配置未修改"),
                                        removed.errorText());
                }
            }
            updated.status = QStringLiteral("stopped");
        }

        const QString previousJarPath = record.jarPath();
        const QString nextJarPath = updated.jarPath();
        QString previousJarBackup;
        QString previousTargetBackup;
        bool installedStagedJar = false;
        auto rollbackJarSwap = [&]() {
            if (installedStagedJar)
                QFile::remove(nextJarPath);
            if (!previousTargetBackup.isEmpty() && QFileInfo::exists(previousTargetBackup))
                QFile::rename(previousTargetBackup, nextJarPath);
            if (!previousJarBackup.isEmpty() && QFileInfo::exists(previousJarBackup))
                QFile::rename(previousJarBackup, previousJarPath);
        };
        if (!stagedJarPath.isEmpty()) {
            if (QFileInfo::exists(previousJarPath)) {
                previousJarBackup = QDir(staging->path()).filePath(QStringLiteral("previous.jar"));
                if (!QFile::rename(previousJarPath, previousJarBackup))
                    return Result::fail(QStringLiteral("IO_ERROR"),
                                        QStringLiteral("无法暂存旧服务端文件，服务器未修改"),
                                        previousJarPath);
            }
            if (nextJarPath != previousJarPath && QFileInfo::exists(nextJarPath)) {
                previousTargetBackup =
                    QDir(staging->path()).filePath(QStringLiteral("previous-target.jar"));
                if (!QFile::rename(nextJarPath, previousTargetBackup)) {
                    rollbackJarSwap();
                    return Result::fail(QStringLiteral("IO_ERROR"),
                                        QStringLiteral("无法暂存旧版本服务端文件，服务器未修改"),
                                        nextJarPath);
                }
            }
            if (!QFile::rename(stagedJarPath, nextJarPath)) {
                rollbackJarSwap();
                return Result::fail(QStringLiteral("IO_ERROR"),
                                    QStringLiteral("无法应用新服务端文件，服务器未修改"),
                                    nextJarPath);
            }
            installedStagedJar = true;
        }

        QString updateError;
        if (!store.update(updated, &updateError)) {
            rollbackJarSwap();
            return Result::fail(QStringLiteral("STORE_ERROR"), QStringLiteral("更新服务器失败"), updateError);
        }

        QString writeError;
        if (!TemplateWriter::writeEula(updated, updated.eulaAccepted, &writeError))
            Logger::warn(QStringLiteral("cli.server"),
                         QStringLiteral("写入 eula.txt 失败：%1").arg(writeError));
        if (!TemplateWriter::writeStartScript(updated, &writeError))
            Logger::warn(QStringLiteral("cli.server"),
                         QStringLiteral("写入启动脚本失败：%1").arg(writeError));
        if (!TemplateWriter::writeComposeFile(updated, &writeError))
            Logger::warn(QStringLiteral("cli.server"),
                         QStringLiteral("写入 compose 文件失败：%1").arg(writeError));

        // keep the managed properties in sync with the record
        QMap<QString, QString> properties;
        if (m_args.has(QStringLiteral("motd")))
            properties.insert(QStringLiteral("motd"), updated.motd);
        if (m_args.has(QStringLiteral("level-name")))
            properties.insert(QStringLiteral("level-name"), updated.levelName);
        if (m_args.has(QStringLiteral("port")))
            properties.insert(QStringLiteral("server-port"), QString::number(updated.port));
        if (!properties.isEmpty()) {
            QVector<ConfigDiffEntry> diff;
            QString configError;
            if (!ConfigManager::applyValues(updated, properties, QStringLiteral("update"),
                                            QStringLiteral("通过服务器设置修改"), &diff,
                                            &configError)) {
                Logger::warn(QStringLiteral("cli.server"),
                             QStringLiteral("同步 server.properties 失败：%1").arg(configError));
            }
        }

        if (recreate) {
            auto cleanupOldImage = [&store, &record, &updated, &id]() {
                QJsonObject cleanup {
                    {QStringLiteral("oldImage"), record.image},
                    {QStringLiteral("newImage"), updated.image},
                    {QStringLiteral("oldImageRemoved"), false},
                };
                if (record.image == updated.image
                    || !record.image.startsWith(QStringLiteral("eclipse-temurin:"))) {
                    cleanup.insert(QStringLiteral("oldImageCleanupSkipped"), true);
                    return cleanup;
                }
                for (const ServerRecord &other : store.all()) {
                    if (other.id != id && other.image == record.image) {
                        cleanup.insert(QStringLiteral("oldImageCleanupSkipped"), true);
                        cleanup.insert(QStringLiteral("oldImageShared"), true);
                        return cleanup;
                    }
                }
                if (!DockerManager::imageExists(record.image)) {
                    cleanup.insert(QStringLiteral("oldImageRemoved"), true);
                    cleanup.insert(QStringLiteral("oldImageAlreadyMissing"), true);
                    return cleanup;
                }
                const ProcessResult removed = DockerManager::removeImage(record.image);
                cleanup.insert(QStringLiteral("oldImageRemoved"), removed.ok());
                if (!removed.ok())
                    cleanup.insert(QStringLiteral("oldImageCleanupError"), removed.errorText());
                return cleanup;
            };

            if (wasRunning) {
                Result started = ServerLifecycle::start(store, id, 90).toResult();
                started.with(QStringLiteral("recreated"), true)
                    .with(QStringLiteral("wasRunning"), true)
                    .with(QStringLiteral("started"), started.isOk())
                    .with(cleanupOldImage());
                if (started.isOk())
                    started.warn(QStringLiteral("容器已按新配置重建，服务器已重新启动"));
                return started;
            }

            Result result = Result::ok(
                QJsonObject {{QStringLiteral("id"), id},
                             {QStringLiteral("status"), QStringLiteral("stopped")},
                             {QStringLiteral("recreated"), true},
                             {QStringLiteral("wasRunning"), false},
                             {QStringLiteral("started"), false}});
            result.with(cleanupOldImage());
            result.warn(QStringLiteral(
                "旧容器已移除；下次启动时将按新配置创建容器"));
            return result;
        }

        Result result = Result::ok(updated.toJson(true));
        if (updated.image != record.image)
            result.warn(QStringLiteral("运行环境已改为 %1，下次启动会自动拉取").arg(updated.image));
        if (updated.eulaAccepted && !record.eulaAccepted)
            result.warn(QStringLiteral("已记录 EULA 同意状态"));
        if (m_args.has(QStringLiteral("port")) && updated.port != record.port)
            result.warn(QStringLiteral("端口已改为 %1，重启服务器后生效").arg(updated.port));
        return result;
    }
    if (action == QLatin1String("save"))
        return ServerLifecycle::saveWorld(store, id);
    if (action == QLatin1String("delete") || action == QLatin1String("remove")) {
        const Result confirmed = requireConfirmation(QStringLiteral("server.delete"), id);
        if (!confirmed.isOk())
            return confirmed;
        return ServerInstaller::deleteServer(
            store, id, m_args.boolValue(QStringLiteral("purge"), false),
            m_args.boolValue(QStringLiteral("delete-backups"), false));
    }

    return Result::fail(QStringLiteral("UNKNOWN_ACTION"),
                        QStringLiteral("未知 server 子命令 '%1'").arg(action));
}

Result CommandRouter::cmdConfig()
{
    ServerStore store;
    const QString action = m_args.positional(1, QStringLiteral("schema"));
    const QString id = m_args.value(QStringLiteral("id"), m_args.positional(2));

    if (action == QLatin1String("schema")) {
        return Result::ok(QJsonObject {
            {QStringLiteral("groups"), QJsonArray::fromStringList(ConfigSchema::groups())},
            {QStringLiteral("fields"), ConfigSchema::toJson()},
            {QStringLiteral("rawFile"), QStringLiteral("server.properties")},
        });
    }

    const ServerRecord record = store.get(id);
    if (record.id.isEmpty())
        return Result::fail(QStringLiteral("NOT_FOUND"), QStringLiteral("服务器 %1 不存在").arg(id));

    if (action == QLatin1String("read")) {
        QJsonObject data;
        data.insert(QStringLiteral("id"), id);
        data.insert(QStringLiteral("values"), Json::fromMap(ConfigManager::readProperties(record)));
        data.insert(QStringLiteral("raw"), ConfigManager::readRaw(record));
        data.insert(QStringLiteral("path"), record.propertiesPath());
        data.insert(QStringLiteral("exists"), QFileInfo::exists(record.propertiesPath()));
        return Result::ok(data);
    }
    if (action == QLatin1String("validate")) {
        const QString text = m_args.has(QStringLiteral("text"))
                                 ? m_args.value(QStringLiteral("text"))
                                 : ConfigManager::readRaw(record);
        const QStringList issues = ConfigManager::validate(text);
        return Result::ok(QJsonObject {{QStringLiteral("issues"), QJsonArray::fromStringList(issues)},
                                       {QStringLiteral("ok"), issues.isEmpty()}});
    }
    if (action == QLatin1String("apply")) {
        QJsonObject values = m_args.jsonObject(QStringLiteral("values"));
        if (values.isEmpty() && m_args.has(QStringLiteral("values-file"))) {
            QFile file(m_args.value(QStringLiteral("values-file")));
            if (!file.open(QIODevice::ReadOnly)) {
                return Result::fail(QStringLiteral("IO_ERROR"),
                                    QStringLiteral("无法读取 --values-file"),
                                    m_args.value(QStringLiteral("values-file")));
            }
            bool ok = false;
            values = Json::parseObject(QString::fromUtf8(file.readAll()), &ok);
            if (!ok) {
                return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                    QStringLiteral("--values-file 不是合法的 JSON 对象"),
                                    m_args.value(QStringLiteral("values-file")));
            }
        }
        if (values.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("缺少 --values 或 --values-file"));
        QMap<QString, QString> map;
        for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
            QString value;
            if (it.value().isBool())
                value = it.value().toBool() ? QStringLiteral("true") : QStringLiteral("false");
            else if (it.value().isDouble())
                value = QString::number(it.value().toDouble(), 'g', 12);
            else
                value = it.value().toString();
            map.insert(it.key(), value);
        }
        QVector<ConfigDiffEntry> changes;
        QString error;
        if (!ConfigManager::applyValues(record, map, QStringLiteral("quick"),
                                        m_args.value(QStringLiteral("note")), &changes, &error)) {
            return Result::fail(QStringLiteral("CONFIG_WRITE_FAILED"),
                                QStringLiteral("写入配置失败"), error);
        }
        QJsonArray changeArray;
        for (const ConfigDiffEntry &entry : changes)
            changeArray.append(entry.toJson());
        QJsonObject data;
        data.insert(QStringLiteral("changes"), changeArray);
        data.insert(QStringLiteral("count"), changeArray.size());
        data.insert(QStringLiteral("raw"), ConfigManager::readRaw(record));
        data.insert(QStringLiteral("values"), Json::fromMap(ConfigManager::readProperties(record)));
        if (!changes.isEmpty())
            data.insert(QStringLiteral("backupId"),
                        ConfigManager::listBackups(record).isEmpty()
                            ? QString()
                            : ConfigManager::listBackups(record).last().id);
        Result result = Result::ok(data);
        if (!changes.isEmpty())
            result.warn(QStringLiteral("修改前已自动备份，可随时回滚"));
        return result;
    }
    if (action == QLatin1String("raw")) {
        QString text = m_args.value(QStringLiteral("text"));
        if (text.isEmpty() && m_args.has(QStringLiteral("file"))) {
            QFile file(m_args.value(QStringLiteral("file")));
            if (!file.open(QIODevice::ReadOnly))
                return Result::fail(QStringLiteral("IO_ERROR"), QStringLiteral("无法读取输入文件"));
            text = QString::fromUtf8(file.readAll());
        }
        if (text.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("缺少 --text 或 --file"));
        QVector<ConfigDiffEntry> changes;
        QString error;
        if (!ConfigManager::applyRaw(record, text, m_args.value(QStringLiteral("note")), &changes, &error))
            return Result::fail(QStringLiteral("CONFIG_WRITE_FAILED"), QStringLiteral("保存失败"), error);
        QJsonArray changeArray;
        for (const ConfigDiffEntry &entry : changes)
            changeArray.append(entry.toJson());
        Result result = Result::ok(QJsonObject {{QStringLiteral("changes"), changeArray},
                                                {QStringLiteral("count"), changeArray.size()},
                                                {QStringLiteral("raw"), ConfigManager::readRaw(record)}});
        result.warn(QStringLiteral("专家模式内容已保存，旧版本已备份"));
        return result;
    }
    if (action == QLatin1String("backups")) {
        QJsonArray array;
        for (const ConfigBackup &backup : ConfigManager::listBackups(record)) {
            QJsonObject object = backup.toJson();
            object.insert(QStringLiteral("changeCount"), backup.changes.size());
            object.insert(QStringLiteral("preview"), ConfigManager::readRaw(backup.file).left(4000));
            array.append(object);
        }
        return Result::ok(QJsonObject {{QStringLiteral("backups"), array},
                                       {QStringLiteral("count"), array.size()}});
    }
    if (action == QLatin1String("rollback")) {
        const QString backupId = m_args.value(QStringLiteral("backup"), m_args.positional(3));
        if (backupId.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("缺少 --backup"));
        QString error;
        if (!ConfigManager::rollback(record, backupId, &error))
            return Result::fail(QStringLiteral("ROLLBACK_FAILED"), QStringLiteral("回滚失败"), error);
        return Result::ok(QJsonObject {{QStringLiteral("restored"), backupId},
                                       {QStringLiteral("raw"), ConfigManager::readRaw(record)},
                                       {QStringLiteral("values"),
                                        Json::fromMap(ConfigManager::readProperties(record))}});
    }
    if (action == QLatin1String("remove") || action == QLatin1String("delete")) {
        const QString backupId = m_args.value(QStringLiteral("backup"), m_args.positional(3));
        if (backupId.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("缺少 --backup"));
        const QString target = id + QLatin1Char('/') + backupId;
        const Result confirmed = requireConfirmation(QStringLiteral("config.backup.delete"), target);
        if (!confirmed.isOk())
            return confirmed;
        QString error;
        if (!ConfigManager::removeBackup(record, backupId, &error)) {
            return Result::fail(QStringLiteral("DELETE_FAILED"),
                                QStringLiteral("删除配置备份失败"), error);
        }
        return Result::ok(QJsonObject {{QStringLiteral("removed"), backupId},
                                       {QStringLiteral("target"), target}});
    }
    return Result::fail(QStringLiteral("UNKNOWN_ACTION"),
                        QStringLiteral("未知 config 子命令 '%1'").arg(action));
}

Result CommandRouter::cmdBackup()
{
    ServerStore store;
    const QString action = m_args.positional(1, QStringLiteral("list"));
    const QString id = m_args.value(QStringLiteral("id"), m_args.positional(2));
    const ServerRecord record = store.get(id);

    if (record.id.isEmpty())
        return Result::fail(QStringLiteral("NOT_FOUND"), QStringLiteral("服务器 %1 不存在").arg(id));

    if (action == QLatin1String("list")) {
        QJsonArray array;
        for (const WorldBackup &backup : BackupService::list(record))
            array.append(backup.toJson());
        const qint64 total = BackupService::totalSize(record);
        return Result::ok(QJsonObject {{QStringLiteral("backups"), array},
                                       {QStringLiteral("count"), array.size()},
                                       {QStringLiteral("totalSize"), double(total)},
                                       {QStringLiteral("totalSizeText"), StringUtil::humanBytes(total)},
                                       {QStringLiteral("schedule"), BackupService::scheduleInfo(record)}});
    }
    if (action == QLatin1String("create")) {
        return BackupService::create(store, id,
                                     m_args.value(QStringLiteral("note")),
                                     m_args.boolValue(QStringLiteral("automatic"), false),
                                     m_args.boolValue(QStringLiteral("plugins"), true),
                                     m_args.boolValue(QStringLiteral("save-first"), true));
    }
    if (action == QLatin1String("restore")) {
        const QString name = m_args.value(QStringLiteral("backup"), m_args.positional(3));
        if (name.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("缺少 --backup"));
        const QString scope = m_args.value(QStringLiteral("scope"), QStringLiteral("world"));
        Result result = BackupService::restore(store, id, name,
                                              m_args.boolValue(QStringLiteral("restart"), false),
                                              scope);
        if (result.isOk() && scope.compare(QLatin1String("all"), Qt::CaseInsensitive) != 0)
            result.warn(QStringLiteral("已恢复世界存档，插件与配置保持不变（如需完整回滚请加 --scope all）"));
        return result;
    }
    if (action == QLatin1String("remove")) {
        const QString name = m_args.value(QStringLiteral("backup"), m_args.positional(3));
        if (name.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("缺少 --backup"));
        const QString target = id + QLatin1Char('/') + name;
        const Result confirmed = requireConfirmation(QStringLiteral("backup.delete"), target);
        if (!confirmed.isOk())
            return confirmed;
        return BackupService::remove(record, name);
    }
    if (action == QLatin1String("schedule")) {
        QJsonObject schedule = m_args.jsonObject(QStringLiteral("schedule"));
        if (m_args.has(QStringLiteral("enabled")))
            schedule.insert(QStringLiteral("enabled"), m_args.boolValue(QStringLiteral("enabled")));
        if (m_args.has(QStringLiteral("interval")))
            schedule.insert(QStringLiteral("intervalMinutes"),
                            m_args.intValue(QStringLiteral("interval"), 180));
        if (m_args.has(QStringLiteral("keep")))
            schedule.insert(QStringLiteral("keep"), m_args.intValue(QStringLiteral("keep"), 10));
        if (m_args.has(QStringLiteral("plugins")))
            schedule.insert(QStringLiteral("includePlugins"), m_args.boolValue(QStringLiteral("plugins")));
        if (m_args.has(QStringLiteral("save-first")))
            schedule.insert(QStringLiteral("saveBeforeBackup"),
                            m_args.boolValue(QStringLiteral("save-first")));
        return BackupService::setSchedule(store, id, schedule);
    }
    return Result::fail(QStringLiteral("UNKNOWN_ACTION"),
                        QStringLiteral("未知 backup 子命令 '%1'").arg(action));
}

Result CommandRouter::cmdPlugin()
{
    ServerStore store;
    const QString action = m_args.positional(1, QStringLiteral("search"));
    const QString id = m_args.value(QStringLiteral("id"), m_args.positional(2));

    if (action == QLatin1String("sources")) {
        return Result::ok(QJsonObject {
            {QStringLiteral("sources"), QJsonArray::fromStringList(PluginManager::sources())},
        });
    }
    // Extension packages are global (they are not tied to one Minecraft
    // server), so they are handled before the server lookup below.
    if (action == QLatin1String("api"))
        return Result::ok(PackageManager::apiManifest());
    if (action == QLatin1String("packages") || action == QLatin1String("package")
        || action == QLatin1String("service") || action == QLatin1String("call")
        || action == QLatin1String("hook")) {
        return cmdPluginPackage();
    }

    const ServerRecord record = store.get(id);
    if (record.id.isEmpty())
        return Result::fail(QStringLiteral("NOT_FOUND"), QStringLiteral("服务器 %1 不存在").arg(id));

    if (action == QLatin1String("search")) {
        const QString source = m_args.value(QStringLiteral("source"), QStringLiteral("modrinth"));
        QString error;
        const QVector<PluginHit> hits = PluginManager::search(source,
                                                             m_args.value(QStringLiteral("query")),
                                                             record,
                                                             m_args.intValue(QStringLiteral("limit"), 20),
                                                             &error);
        if (hits.isEmpty() && !error.isEmpty())
            return Result::fail(QStringLiteral("PLUGIN_SEARCH_FAILED"),
                                QStringLiteral("插件搜索失败"), error);
        QJsonArray array;
        for (const PluginHit &hit : hits)
            array.append(hit.toJson());
        Result result = Result::ok(QJsonObject {{QStringLiteral("source"), source},
                                                {QStringLiteral("count"), array.size()},
                                                {QStringLiteral("results"), array}});
        if (!PluginManager::supportsPlugins(record))
            result.warn(QStringLiteral("%1 服务端不支持 Bukkit 插件").arg(record.type));
        return result;
    }
    if (action == QLatin1String("list")) {
        QJsonArray array;
        for (const InstalledPlugin &plugin : PluginManager::installed(record))
            array.append(plugin.toJson());
        return Result::ok(QJsonObject {{QStringLiteral("plugins"), array},
                                       {QStringLiteral("count"), array.size()},
                                       {QStringLiteral("path"), record.pluginDir()}});
    }
    if (action == QLatin1String("install")) {
        PluginHit hit;
        hit.source = m_args.value(QStringLiteral("source"), QStringLiteral("modrinth"));
        hit.slug = m_args.value(QStringLiteral("slug"));
        hit.id = m_args.value(QStringLiteral("project"), hit.slug);
        hit.title = m_args.value(QStringLiteral("title"), hit.slug);
        hit.downloadUrl = m_args.value(QStringLiteral("url"));
        hit.fileName = m_args.value(QStringLiteral("file"));
        if (hit.slug.isEmpty() && hit.downloadUrl.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("缺少 --slug 或 --url"));
        return PluginManager::install(record, hit);
    }
    if (action == QLatin1String("toggle") || action == QLatin1String("enable")
        || action == QLatin1String("disable")) {
        const QString file = m_args.value(QStringLiteral("file"), m_args.positional(3));
        if (file.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("缺少 --file"));
        bool enabled = action == QLatin1String("enable");
        if (m_args.has(QStringLiteral("enabled")))
            enabled = m_args.boolValue(QStringLiteral("enabled"));
        return PluginManager::setEnabled(record, file, enabled);
    }
    if (action == QLatin1String("remove")) {
        const QString file = m_args.value(QStringLiteral("file"), m_args.positional(3));
        return PluginManager::remove(record, file);
    }
    return Result::fail(QStringLiteral("UNKNOWN_ACTION"),
                        QStringLiteral("未知 plugin 子命令 '%1'").arg(action));
}

Result CommandRouter::cmdPluginPackage()
{
    const QString action = m_args.positional(1, QStringLiteral("packages"));
    const QString sub = m_args.positional(2).toLower();
    const QString name = m_args.value(QStringLiteral("name"), m_args.value(QStringLiteral("id")));

    const auto withToolInfo = [](QJsonObject object) {
        object.insert(QStringLiteral("apiVersion"), PackageManager::apiVersion());
        object.insert(QStringLiteral("pluginsDir"), AppPaths::pluginsDir());
        object.insert(QStringLiteral("extractor"), Archive::toolDescription());
        return object;
    };

    if (action == QLatin1String("packages")) {
        QJsonArray array;
        // `--enabled` filters down to the plugins that are switched on
        const bool includeDisabled = !m_args.boolValue(QStringLiteral("enabled"), false);
        for (const PluginManifest &manifest : PackageManager::installed(includeDisabled))
            array.append(manifest.toJson());
        return Result::ok(withToolInfo(QJsonObject {
            {QStringLiteral("plugins"), array},
            {QStringLiteral("count"), array.size()},
            {QStringLiteral("enabledCount"),
             [&array]() {
                 int enabled = 0;
                 for (const QJsonValue &value : array)
                     if (value.toObject().value(QStringLiteral("enabled")).toBool())
                         ++enabled;
                 return enabled;
             }()},
            {QStringLiteral("registryFile"), AppPaths::pluginRegistryFile()},
        }));
    }

    if (action == QLatin1String("package")) {
        if (sub == QLatin1String("install") || sub == QLatin1String("add")) {
            PluginInstallRequest request;
            request.zipPath = m_args.value(QStringLiteral("zip"), m_args.value(QStringLiteral("file")));
            request.url = m_args.value(QStringLiteral("url"));
            request.expectId = m_args.value(QStringLiteral("expect"));
            request.force = m_args.boolValue(QStringLiteral("force"), false);
            request.enable = !m_args.boolValue(QStringLiteral("disabled"), false);
            request.grantAll = m_args.boolValue(QStringLiteral("grant-all"), false);
            request.grantSpecified = m_args.has(QStringLiteral("grant"));
            if (request.grantSpecified) {
                const QString grantValue = m_args.value(QStringLiteral("grant"));
                request.grantedPermissions = grantValue.split(QLatin1Char(','),
                                                               Qt::SkipEmptyParts);
            }
            Result result = PackageManager::install(request);
            if (!result.isOk())
                return result;

            const QString pluginId = result.data().value(QStringLiteral("id")).toString();
            Result hooks = PluginRuntime::notify(
                QStringLiteral("plugin.install"),
                QJsonObject {{QStringLiteral("plugin"), result.data()},
                             {QStringLiteral("source"),
                              m_args.value(QStringLiteral("url")).isEmpty()
                                  ? QStringLiteral("zip")
                                  : QStringLiteral("url")}});
            for (const QString &warning : hooks.warnings())
                result.warn(warning);
            if (!pluginId.isEmpty())
                result.warn(QStringLiteral("使用 `mcsm-cli plugin package info --name %1` 查看详情")
                                .arg(pluginId));
            return result.with(withToolInfo(QJsonObject()));
        }
        if (sub == QLatin1String("list") || sub.isEmpty()) {
            QJsonArray array;
            for (const PluginManifest &manifest : PackageManager::installed(
                     !m_args.boolValue(QStringLiteral("enabled"), false)))
                array.append(manifest.toJson());
            return Result::ok(withToolInfo(QJsonObject {{QStringLiteral("plugins"), array},
                                                        {QStringLiteral("count"), array.size()}}));
        }
        if (sub == QLatin1String("info") || sub == QLatin1String("show")) {
            const PluginManifest manifest = PackageManager::find(name);
            if (manifest.id.isEmpty())
                return Result::fail(QStringLiteral("NOT_FOUND"),
                                    QStringLiteral("插件 %1 未安装").arg(name));
            QJsonObject data = manifest.toJson();
            QString runtimeError;
            data.insert(QStringLiteral("launchCommand"),
                        PluginRuntime::describeRuntime(manifest, &runtimeError));
            if (!runtimeError.isEmpty())
                data.insert(QStringLiteral("launchError"), runtimeError);
            QJsonObject service = PluginRuntime::serviceStatus(manifest.id).data();
            if (!service.isEmpty())
                data.insert(QStringLiteral("service"), service);
            return Result::ok(withToolInfo(data));
        }
        if (sub == QLatin1String("inspect") || sub == QLatin1String("check")) {
            const QString zip = m_args.value(QStringLiteral("zip"), m_args.value(QStringLiteral("file")));
            const QString url = m_args.value(QStringLiteral("url"));
            if (zip.isEmpty() && url.isEmpty())
                return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                    QStringLiteral("缺少 --zip 或 --url"));
            const QString staging = QDir(AppPaths::tmpDir())
                                        .filePath(QStringLiteral("plugin-inspect-%1")
                                                      .arg(StringUtil::randomToken(8)));
            QDir().mkpath(staging);
            QString archivePath = zip;
            if (!url.isEmpty()) {
                archivePath = QDir(staging).filePath(QStringLiteral("source.zip"));
                QString downloadError;
                if (!HttpClient::download(QUrl(url), archivePath, &downloadError)) {
                    Archive::removeTree(staging, nullptr);
                    return Result::fail(QStringLiteral("PLUGIN_DOWNLOAD_FAILED"),
                                        QStringLiteral("插件包下载失败"), downloadError);
                }
            }
            const QString extractDir = QDir(staging).filePath(QStringLiteral("extract"));
            QString extractError;
            if (!Archive::extractZip(archivePath, extractDir, &extractError)) {
                Archive::removeTree(staging, nullptr);
                return Result::fail(QStringLiteral("PLUGIN_EXTRACT_FAILED"),
                                    QStringLiteral("解压插件包失败"), extractError);
            }
            QString inspectError;
            const PluginValidation validation = PackageManager::inspectDirectory(extractDir, &inspectError);
            PluginManifest manifest = validation.manifest;
            QJsonObject data = manifest.toJson();
            data.insert(QStringLiteral("valid"), validation.ok);
            data.insert(QStringLiteral("errors"), QJsonArray::fromStringList(validation.errors));
            data.insert(QStringLiteral("problems"), QJsonArray::fromStringList(validation.warnings));
            data.insert(QStringLiteral("alreadyInstalled"),
                        !manifest.id.isEmpty() && PackageManager::exists(manifest.id));
            if (!manifest.id.isEmpty() && PackageManager::exists(manifest.id)) {
                const PluginManifest existing = PackageManager::find(manifest.id);
                data.insert(QStringLiteral("currentGrantedPermissions"),
                            QJsonArray::fromStringList(existing.grantedPermissions));
                QJsonArray additions;
                for (const QString &permission : manifest.permissions) {
                    if (!existing.permissions.contains(permission))
                        additions.append(permission);
                }
                data.insert(QStringLiteral("newPermissions"), additions);
            }
            Archive::removeTree(staging, nullptr);
            Result result = Result::ok(withToolInfo(data));
            for (const QString &warning : validation.warnings)
                result.warn(warning);
            if (!validation.ok) {
                Result failure = Result::fail(QStringLiteral("INVALID_PLUGIN_PACKAGE"),
                                              QStringLiteral("插件包校验未通过"),
                                              validation.errors.join(QStringLiteral("\n")));
                failure.with(withToolInfo(data));
                return failure;
            }
            return result;
        }
        if (sub == QLatin1String("enable") || sub == QLatin1String("disable")) {
            const bool enable = sub == QLatin1String("enable");
            if (name.isEmpty())
                return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                    QStringLiteral("缺少 --name <插件 id>"));
            if (!enable) {
                Result before = PluginRuntime::notify(
                    QStringLiteral("plugin.disable"),
                    QJsonObject {{QStringLiteral("plugin"),
                                  QJsonObject {{QStringLiteral("id"), name}}}});
                Result state = PackageManager::setEnabled(name, false);
                for (const QString &warning : before.warnings())
                    state.warn(warning);
                return state;
            }
            Result state = PackageManager::setEnabled(name, true);
            if (!state.isOk())
                return state;
            Result after = PluginRuntime::notify(
                QStringLiteral("plugin.enable"),
                QJsonObject {{QStringLiteral("plugin"), state.data()}});
            for (const QString &warning : after.warnings())
                state.warn(warning);
            return state;
        }
        if (sub == QLatin1String("remove") || sub == QLatin1String("uninstall")
            || sub == QLatin1String("delete")) {
            if (name.isEmpty())
                return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                    QStringLiteral("缺少 --name <插件 id>"));
            const PluginManifest manifest = PackageManager::find(name);
            if (manifest.id.isEmpty())
                return Result::fail(QStringLiteral("NOT_FOUND"),
                                    QStringLiteral("插件 %1 未安装").arg(name));
            PluginRuntime::serviceStop(manifest.id);
            Result hooks = PluginRuntime::notify(
                QStringLiteral("plugin.uninstall"),
                QJsonObject {{QStringLiteral("plugin"), manifest.toJson()},
                             {QStringLiteral("purgeData"),
                              m_args.boolValue(QStringLiteral("purge-data"), false)}});
            Result result = PackageManager::remove(manifest.id,
                                                   m_args.boolValue(QStringLiteral("purge-data"), false));
            for (const QString &warning : hooks.warnings())
                result.warn(warning);
            return result;
        }
        if (sub == QLatin1String("permissions") || sub == QLatin1String("permission")) {
            if (name.isEmpty())
                return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                    QStringLiteral("缺少 --name <插件 id>"));
            const bool revokeAll =
                m_args.boolValue(QStringLiteral("revoke-all"), false);
            if (!m_args.has(QStringLiteral("grant")) && !revokeAll) {
                const PluginManifest manifest = PackageManager::find(name);
                if (manifest.id.isEmpty())
                    return Result::fail(QStringLiteral("NOT_FOUND"),
                                        QStringLiteral("插件 %1 未安装").arg(name));
                return Result::ok(withToolInfo(manifest.toJson()));
            }
            QStringList grants;
            if (!revokeAll) {
                grants = m_args.value(QStringLiteral("grant"))
                             .split(QLatin1Char(','), Qt::SkipEmptyParts);
            }
            return PackageManager::setPermissions(name, grants);
        }
        return Result::fail(QStringLiteral("UNKNOWN_ACTION"),
                            QStringLiteral("未知 plugin package 子命令 '%1'").arg(sub));
    }

    // ------------------------------------------------------------- call ------
    if (action == QLatin1String("call") || action == QLatin1String("invoke")) {
        if (name.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("缺少 --name <插件 id>"));
        const QString method = m_args.value(QStringLiteral("method"), m_args.value(QStringLiteral("call")));
        if (method.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("缺少 --method <方法名>"));
        const PluginManifest manifest = PackageManager::find(name);
        if (manifest.id.isEmpty())
            return Result::fail(QStringLiteral("NOT_FOUND"),
                                QStringLiteral("插件 %1 未安装").arg(name));
        const PluginCallOutcome outcome =
            PluginRuntime::call(manifest, method, m_args.jsonObject(QStringLiteral("params")),
                                m_args.intValue(QStringLiteral("timeout"), 0));
        if (!outcome.ok) {
            Result failure = Result::fail(outcome.code, outcome.message, outcome.detail);
            failure.with(outcome.toJson());
            return failure;
        }
        Result result = Result::ok(outcome.toJson());
        for (const QString &warning : outcome.warnings)
            result.warn(warning);
        return result;
    }

    // ------------------------------------------------------------- hook ------
    if (action == QLatin1String("hook")) {
        const QString hook = m_args.value(QStringLiteral("hook"), m_args.value(QStringLiteral("event")));
        if (hook.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("缺少 --hook <钩子名>"));
        const QJsonObject payload = m_args.jsonObject(QStringLiteral("payload"));
        if (m_args.boolValue(QStringLiteral("all"), false) || name.isEmpty()) {
            Result result = PluginRuntime::notify(hook, payload);
            return result;
        }
        const PluginManifest manifest = PackageManager::find(name);
        if (manifest.id.isEmpty())
            return Result::fail(QStringLiteral("NOT_FOUND"),
                                QStringLiteral("插件 %1 未安装").arg(name));
        const PluginCallOutcome outcome =
            PluginRuntime::call(manifest, hook, payload, m_args.intValue(QStringLiteral("timeout"), 0));
        if (!outcome.ok) {
            Result failure = Result::fail(outcome.code, outcome.message, outcome.detail);
            failure.with(outcome.toJson());
            return failure;
        }
        return Result::ok(outcome.toJson());
    }

    // ---------------------------------------------------------- service ------
    if (action == QLatin1String("service")) {
        if (name.isEmpty())
            return Result::fail(QStringLiteral("INVALID_ARGUMENT"),
                                QStringLiteral("缺少 --name <插件 id>"));
        if (sub == QLatin1String("start"))
            return PluginRuntime::serviceStart(name);
        if (sub == QLatin1String("stop"))
            return PluginRuntime::serviceStop(name);
        if (sub == QLatin1String("status") || sub.isEmpty())
            return PluginRuntime::serviceStatus(name);
        return Result::fail(QStringLiteral("UNKNOWN_ACTION"),
                            QStringLiteral("未知 plugin service 子命令 '%1'").arg(sub));
    }

    return Result::fail(QStringLiteral("UNKNOWN_COMMAND"),
                        QStringLiteral("未知 plugin 命令 '%1'").arg(action));
}

Result CommandRouter::cmdSchedule()
{
    const QString action = m_args.positional(1, QStringLiteral("tick"));
    if (action == QLatin1String("tick")) {
        const Scheduler::TickReport report = Scheduler::tick(m_args.boolValue(QStringLiteral("verbose"), false));
        return Result::ok(report.toJson());
    }
    if (action == QLatin1String("status")) {
        ServerStore store;
        QJsonArray array;
        const QDateTime now = QDateTime::currentDateTime();
        for (const ServerRecord &record : store.all()) {
            QDateTime nextDue;
            const bool due = Scheduler::isDue(record, now, &nextDue);
            array.append(QJsonObject {
                {QStringLiteral("id"), record.id},
                {QStringLiteral("name"), record.name},
                {QStringLiteral("enabled"), Json::boolean(record.backupSchedule,
                                                          QStringLiteral("enabled"), false)},
                {QStringLiteral("due"), due},
                {QStringLiteral("nextDue"), nextDue.toString(Qt::ISODate)},
                {QStringLiteral("schedule"), record.backupSchedule},
            });
        }
        return Result::ok(QJsonObject {{QStringLiteral("servers"), array},
                                       {QStringLiteral("now"), now.toString(Qt::ISODate)}});
    }
    return Result::fail(QStringLiteral("UNKNOWN_ACTION"),
                        QStringLiteral("未知 schedule 子命令 '%1'").arg(action));
}

Result CommandRouter::cmdSettings()
{
    const QString action = m_args.positional(1, QStringLiteral("get"));
    if (action == QLatin1String("get")) {
        QJsonObject object = Json::readObjectFile(AppPaths::settingsFile());
        object.insert(QStringLiteral("home"), AppPaths::root());
        object.insert(QStringLiteral("registry"), AppPaths::registryFile());
        return Result::ok(object);
    }
    if (action == QLatin1String("set")) {
        QJsonObject object = Json::readObjectFile(AppPaths::settingsFile());
        const QJsonObject values = m_args.jsonObject(QStringLiteral("values"));
        for (auto it = values.constBegin(); it != values.constEnd(); ++it)
            object.insert(it.key(), it.value());
        if (m_args.has(QStringLiteral("theme")))
            object.insert(QStringLiteral("theme"), m_args.value(QStringLiteral("theme")));
        if (m_args.has(QStringLiteral("animations")))
            object.insert(QStringLiteral("animations"), m_args.boolValue(QStringLiteral("animations")));
        QString error;
        if (!Json::writeObjectFile(AppPaths::settingsFile(), object, &error))
            return Result::fail(QStringLiteral("IO_ERROR"), QStringLiteral("保存设置失败"), error);
        return Result::ok(object);
    }
    return Result::fail(QStringLiteral("UNKNOWN_ACTION"),
                        QStringLiteral("未知 settings 子命令 '%1'").arg(action));
}

Result CommandRouter::cmdConfirm()
{
    const QString action = m_args.positional(1).toLower();
    if (action != QLatin1String("issue")) {
        return Result::fail(QStringLiteral("UNKNOWN_ACTION"),
                            QStringLiteral("未知 confirm 子命令 '%1'").arg(action));
    }
    return ConfirmationService::issue(m_args.value(QStringLiteral("action")),
                                      m_args.value(QStringLiteral("target")));
}

Result CommandRouter::requireConfirmation(const QString &action,
                                          const QString &target) const
{
    const QString token = m_args.value(QStringLiteral("confirm-token"));
    const QString code = m_args.value(QStringLiteral("confirm-code"));
    if (token.isEmpty() || code.isEmpty()) {
        return Result::fail(
            QStringLiteral("CONFIRMATION_REQUIRED"),
            QStringLiteral("该危险操作需要后端确认码"),
            QStringLiteral("先运行 confirm issue --action %1 --target %2，再把 token 和 8 位确认码传给对应命令")
                .arg(action, target));
    }
    return ConfirmationService::consume(action, target, token, code);
}

} // namespace mcsm
