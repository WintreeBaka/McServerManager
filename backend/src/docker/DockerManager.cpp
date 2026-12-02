#include "docker/DockerManager.h"

#include <QDir>
#include <QRegularExpression>

#include "core/AppPaths.h"
#include "core/Logger.h"
#include "core/StringUtil.h"
#include "net/VersionResolver.h"
#include "plugin/PluginRuntime.h"
#include "server/ServerRecord.h"

namespace mcsm {
namespace {

const QString kDockerCandidates[] = {
    QStringLiteral("docker"),
    QStringLiteral("C:/Program Files/Docker/Docker/resources/bin/docker.exe"),
    QStringLiteral("/usr/bin/docker"),
    QStringLiteral("/usr/local/bin/docker"),
};

QString resolveDocker()
{
    static QString cached;
    if (!cached.isEmpty())
        return cached;
    for (const QString &candidate : kDockerCandidates) {
        if (ProcessRunner::programExists(candidate)) {
            cached = candidate;
            return cached;
        }
    }
    return QString();
}

/// `JAVA_OPTS` handed to the container: the per-server options plus whatever
/// backend plugins asked for in their `server.beforeStart` hook.
QString javaOptionsWithPlugins(const ServerRecord &record)
{
    const QJsonObject patch = PluginRuntime::readStartPatch(record);
    if (patch.isEmpty())
        return record.effectiveJavaOptions();
    const QStringList extra = Json::toList(patch.value(QStringLiteral("jvmArgs")));
    if (extra.isEmpty())
        return record.effectiveJavaOptions();
    return QStringLiteral("%1 %2").arg(record.effectiveJavaOptions(), extra.join(QLatin1Char(' ')))
        .simplified();
}

} // namespace

QJsonObject DockerStatus::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("cliFound"), cliFound);
    object.insert(QStringLiteral("daemonRunning"), daemonRunning);
    object.insert(QStringLiteral("version"), version);
    object.insert(QStringLiteral("error"), error);
    return object;
}

QString DockerManager::program()
{
    return resolveDocker();
}

QString DockerManager::containerName(const QString &serverId)
{
    return QStringLiteral("mcsm-") + serverId;
}

QString DockerManager::mountPath(const QString &hostPath)
{
    return QString::fromLocal8Bit(ProcessRunner::toDockerPath(hostPath));
}

DockerStatus DockerManager::status()
{
    DockerStatus result;
    const QString docker = program();
    if (docker.isEmpty()) {
        result.error = QStringLiteral("docker CLI not found in PATH");
        return result;
    }
    result.cliFound = true;

    const ProcessResult version = ProcessRunner::run(
        docker, {QStringLiteral("version"), QStringLiteral("--format"), QStringLiteral("{{.Server.Version}}")},
        20000);
    if (version.ok() && !version.stdOut.trimmed().isEmpty()) {
        result.daemonRunning = true;
        result.version = version.stdOut.trimmed();
        return result;
    }

    const ProcessResult info = ProcessRunner::run(docker, {QStringLiteral("info"), QStringLiteral("--format"),
                                                           QStringLiteral("{{.ServerVersion}}")},
                                                  20000);
    if (info.ok()) {
        result.daemonRunning = true;
        result.version = info.stdOut.trimmed();
        return result;
    }

    result.error = QStringLiteral("docker daemon is not reachable")
                       + (info.stdErr.trimmed().isEmpty() ? QString()
                                                          : QStringLiteral(": ")
                                                                + StringUtil::ellipsize(info.stdErr.trimmed(), 300));
    return result;
}

bool DockerManager::imageExists(const QString &image)
{
    const QString docker = program();
    if (docker.isEmpty() || image.isEmpty())
        return false;
    const ProcessResult result = ProcessRunner::run(
        docker, {QStringLiteral("image"), QStringLiteral("inspect"), image}, 30000);
    return result.ok();
}

bool DockerManager::ensureImage(const QString &image, QString *error, int timeoutMs)
{
    if (imageExists(image)) {
        Logger::debug(QStringLiteral("docker"), QStringLiteral("image present: %1").arg(image));
        return true;
    }
    const QString docker = program();
    if (docker.isEmpty()) {
        if (error)
            *error = QStringLiteral("docker CLI not found");
        return false;
    }
    Logger::info(QStringLiteral("docker"), QStringLiteral("pulling image %1").arg(image));
    const ProcessResult result = ProcessRunner::run(docker, {QStringLiteral("pull"), image}, timeoutMs);
    if (!result.ok()) {
        if (error)
            *error = QStringLiteral("docker pull %1 failed: %2").arg(image, result.errorText());
        return false;
    }
    return true;
}

ProcessResult DockerManager::removeImage(const QString &image)
{
    if (image.trimmed().isEmpty()) {
        ProcessResult result;
        result.exitCode = 2;
        result.stdErr = QStringLiteral("image name is empty");
        return result;
    }
    return ProcessRunner::run(program(), {QStringLiteral("image"), QStringLiteral("rm"), image}, 120000);
}

QStringList DockerManager::localImages(const QString &filterPrefix)
{
    QStringList images;
    const QString docker = program();
    if (docker.isEmpty())
        return images;
    const ProcessResult result = ProcessRunner::run(
        docker,
        {QStringLiteral("images"), QStringLiteral("--format"),
         QStringLiteral("{{.Repository}}:{{.Tag}}")},
        30000);
    if (!result.ok())
        return images;
    const QStringList lines = StringUtil::splitLines(result.stdOut);
    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;
        if (!filterPrefix.isEmpty() && !trimmed.startsWith(filterPrefix))
            continue;
        images << trimmed;
    }
    images.removeDuplicates();
    return images;
}

ProcessResult DockerManager::runContainer(const ServerRecord &record,
                                          const QString &image,
                                          const QString &startScript,
                                          QString *error)
{
    const QString docker = program();
    if (docker.isEmpty()) {
        if (error)
            *error = QStringLiteral("docker CLI not found");
        return ProcessResult {};
    }

    const QString name = containerName(record.id);
    // Defensive: never destroy a live container here. ServerLifecycle checks the
    // state first, but a direct caller must not be able to kill a running server
    // by rebuilding it (H1 in the 2026-11-08 audit).
    const ContainerState current = inspectState(record.id);
    if (current.ok && current.exists
        && (current.state == QLatin1String("running")
            || current.state == QLatin1String("paused")
            || current.state == QLatin1String("restarting"))) {
        const QString message =
            QStringLiteral("容器 %1 正在运行（%2），拒绝重建；如需重启请使用 restart")
                .arg(name, current.state);
        if (error)
            *error = message;
        ProcessResult blocked;
        blocked.started = true;
        blocked.exitCode = 1;
        blocked.stdErr = message;
        return blocked;
    }
    removeContainer(record.id, true);

    const QString mount = mountPath(record.dir);
    const QString memory = record.memory.isEmpty() ? QStringLiteral("4G") : record.memory;

    QStringList args = {
        QStringLiteral("run"), QStringLiteral("-d"),
        QStringLiteral("--name"), name,
        QStringLiteral("--restart"), record.autoRestart ? QStringLiteral("unless-stopped")
                                                        : QStringLiteral("no"),
        QStringLiteral("-p"), QStringLiteral("%1:%1/tcp").arg(record.port),
        // RCON is how the manager sends console commands: publish it on the
        // loopback interface only, never on the LAN.
        QStringLiteral("-p"), QStringLiteral("127.0.0.1:%1:%1/tcp").arg(record.rconPort),
        QStringLiteral("-e"), QStringLiteral("TZ=Asia/Shanghai"),
        QStringLiteral("-e"), QStringLiteral("SERVER_PORT=%1").arg(record.port),
        QStringLiteral("-e"), QStringLiteral("MEMORY=%1").arg(memory),
        QStringLiteral("-e"), QStringLiteral("JAVA_OPTS=%1").arg(javaOptionsWithPlugins(record)),
        QStringLiteral("-e"), QStringLiteral("MCSM_SERVER_ID=%1").arg(record.id),
        QStringLiteral("--label"), QStringLiteral("mcsm.managed=true"),
        QStringLiteral("--label"), QStringLiteral("mcsm.server=%1").arg(record.id),
        QStringLiteral("-v"), QStringLiteral("%1:/data").arg(mount),
        QStringLiteral("-w"), QStringLiteral("/data"),
        QStringLiteral("--memory"), record.containerMemoryLimit(),
    };

    // backend plugins may extend the container: extra environment variables and
    // raw `docker run` flags contributed by `server.beforeStart` hooks.
    const QJsonObject patch = PluginRuntime::readStartPatch(record);
    if (!patch.isEmpty()) {
        const QJsonObject env = patch.value(QStringLiteral("env")).toObject();
        for (auto it = env.constBegin(); it != env.constEnd(); ++it) {
            args << QStringLiteral("-e")
                 << QStringLiteral("%1=%2").arg(it.key(), it.value().toVariant().toString());
        }
        const QStringList extra = Json::toList(patch.value(QStringLiteral("dockerArgs")));
        for (int index = 0; index < extra.size(); ++index) {
            const QString flag = extra.at(index).trimmed();
            const QString lower = flag.toLower();
            const bool privileged = lower == QLatin1String("--privileged")
                || lower.startsWith(QLatin1String("--privileged="));
            const bool volume = lower == QLatin1String("-v")
                || lower.startsWith(QLatin1String("-v="))
                || lower == QLatin1String("--volume")
                || lower.startsWith(QLatin1String("--volume="));
            const bool networkHost = lower == QLatin1String("--network=host")
                || lower == QLatin1String("--net=host")
                || ((lower == QLatin1String("--network") || lower == QLatin1String("--net"))
                    && index + 1 < extra.size()
                    && extra.at(index + 1).trimmed().compare(QLatin1String("host"),
                                                            Qt::CaseInsensitive) == 0);
            if (privileged || volume || networkHost) {
                if (error)
                    *error = QStringLiteral("插件 dockerArgs 包含被禁止的参数：%1").arg(flag);
                return ProcessResult {};
            }
            if (!flag.isEmpty())
                args << flag;
        }
    }

    args << image << QStringLiteral("/bin/sh") << startScript;

    ProcessResult result = ProcessRunner::run(docker, args, 120000);
    if (!result.ok() && error)
        *error = result.errorText();
    return result;
}

bool DockerManager::containerExists(const QString &serverId)
{
    const ProcessResult result = inspect(serverId, QStringLiteral("{{.Id}}"));
    return result.ok() && !result.stdOut.trimmed().isEmpty();
}

QString DockerManager::containerState(const QString &serverId)
{
    const ContainerState info = inspectState(serverId);
    if (!info.ok)
        return QStringLiteral("unknown");
    return info.state;
}

ContainerState DockerManager::inspectState(const QString &serverId)
{
    ContainerState info;
    const ProcessResult result = inspect(serverId, QStringLiteral("{{.State.Status}}"));
    if (result.ok()) {
        info.ok = true;
        info.exists = true;
        info.state = result.stdOut.trimmed();
        if (info.state.isEmpty())
            info.state = QStringLiteral("unknown");
        return info;
    }
    // docker inspect exits non-zero both for "no such container" and for
    // daemon/permission/timeout failures; only the former means "missing".
    const QString text = (result.stdOut + QStringLiteral("\n") + result.stdErr).toLower();
    if (text.contains(QLatin1String("no such object"))
        || text.contains(QLatin1String("no such container"))) {
        info.ok = true;
        info.exists = false;
        info.state = QStringLiteral("missing");
        return info;
    }
    info.ok = false;
    info.exists = false;
    info.error = result.errorText();
    info.state = QStringLiteral("unknown");
    return info;
}

ProcessResult DockerManager::startExisting(const QString &serverId)
{
    return ProcessRunner::run(program(), {QStringLiteral("start"), containerName(serverId)}, 60000);
}

ProcessResult DockerManager::stopContainer(const QString &serverId, int timeoutSec, bool force)
{
    QStringList args {QStringLiteral("stop"), QStringLiteral("-t"), QString::number(timeoutSec)};
    if (force)
        args << QStringLiteral("--signal=SIGKILL");
    args << containerName(serverId);
    return ProcessRunner::run(program(), args, (timeoutSec + 30) * 1000);
}

ProcessResult DockerManager::removeContainer(const QString &serverId, bool force)
{
    QStringList args {QStringLiteral("rm")};
    if (force)
        args << QStringLiteral("-f");
    args << containerName(serverId);
    return ProcessRunner::run(program(), args, 90000);
}

ProcessResult DockerManager::exec(const QString &serverId,
                                  const QStringList &command,
                                  int timeoutMs,
                                  const QByteArray &stdinData)
{
    QStringList args {QStringLiteral("exec"), QStringLiteral("-i"), containerName(serverId)};
    args << command;
    return ProcessRunner::run(program(), args, timeoutMs, stdinData);
}

QString DockerManager::logs(const QString &serverId, int tailLines, bool timestamps)
{
    // container gone (server never started or was deleted): an empty log is the
    // right answer, not docker's error message
    if (containerState(serverId) == QLatin1String("missing"))
        return QString();
    QStringList args {QStringLiteral("logs")};
    if (tailLines > 0)
        args << QStringLiteral("--tail") << QString::number(tailLines);
    if (timestamps)
        args << QStringLiteral("--timestamps");
    args << containerName(serverId);
    const ProcessResult result = ProcessRunner::run(program(), args, 60000);
    if (!result.started)
        return QString();
    // docker logs writes the container stream to stderr
    QString text = result.stdOut;
    text.append(result.stdErr);
    return StringUtil::stripAnsi(text);
}

QJsonObject DockerManager::stats(const QString &serverId)
{
    QJsonObject object;
    const ProcessResult result = ProcessRunner::run(
        program(),
        {QStringLiteral("stats"), QStringLiteral("--no-stream"), QStringLiteral("--format"),
         QStringLiteral("{{.CPUPerc}}|{{.MemUsage}}|{{.MemPerc}}"),
         containerName(serverId)},
        30000);
    if (!result.ok())
        return object;
    const QStringList parts = result.stdOut.trimmed().split(QLatin1Char('|'));
    if (parts.size() >= 3) {
        object.insert(QStringLiteral("cpu"), parts.at(0).trimmed());
        object.insert(QStringLiteral("memory"), parts.at(1).trimmed());
        object.insert(QStringLiteral("memoryPercent"), parts.at(2).trimmed());
    }
    return object;
}

ProcessResult DockerManager::inspect(const QString &serverId, const QString &format)
{
    return ProcessRunner::run(program(),
                              {QStringLiteral("inspect"), QStringLiteral("-f"), format,
                               containerName(serverId)},
                              30000);
}

} // namespace mcsm
