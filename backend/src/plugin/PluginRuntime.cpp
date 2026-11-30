#include "plugin/PluginRuntime.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QTcpSocket>
#include <QUrl>

#include "core/AppPaths.h"
#include "core/Archive.h"
#include "core/Logger.h"
#include "core/ProcessRunner.h"
#include "core/StringUtil.h"
#include "plugin/PluginPermissions.h"
#include "server/ServerStore.h"

namespace mcsm {
namespace {

QString serviceFileName()
{
    return QStringLiteral("service.json");
}

/// A PID alone can be reused by an unrelated process; require the recorded
/// executable name to match before we treat it as "our" service / kill it.
bool servicePidMatches(qint64 pid, const QString &image, const QString &command = QString())
{
    if (!ProcessRunner::processMatches(pid, image))
        return false;
    if (command.trimmed().isEmpty())
        return true;
    const QString actual = ProcessRunner::processCommandLine(pid);
    return !actual.isEmpty() && actual.contains(command, Qt::CaseInsensitive);
}

QStringList matchingHooks(const PluginManifest &manifest)
{
    return manifest.hooks;
}

bool granted(const PluginManifest &manifest, const QString &permission)
{
    return PluginPermissions::isGranted(manifest.grantedPermissions, permission);
}

void rejectHostAction(PluginCallOutcome *outcome, const QString &code,
                      const QString &message, const QString &detail = QString())
{
    outcome->ok = false;
    outcome->code = code;
    outcome->message = message;
    outcome->detail = detail;
}

bool importServer(const PluginManifest &manifest, const QJsonValue &value,
                  const QJsonValue &stagingValue, PluginCallOutcome *outcome)
{
    if (!granted(manifest, QStringLiteral("server.import"))) {
        rejectHostAction(outcome, QStringLiteral("PERMISSION_DENIED"),
                         QStringLiteral("插件 %1 没有服务器导入权限").arg(manifest.id),
                         QStringLiteral("所需权限：server.import；请在插件管理页面授权"));
        return false;
    }

    if (!value.isObject()) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_INVALID"),
                         QStringLiteral("插件返回的服务器记录格式无效"));
        return false;
    }

    ServerRecord record = ServerRecord::fromJson(value.toObject());
    const QString id = record.id.trimmed();
    static const QRegularExpression safeId(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$"));
    if (!safeId.match(id).hasMatch()) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_INVALID"),
                         QStringLiteral("导入服务器 id 不合法"),
                         QStringLiteral("id 只能包含字母、数字、点、下划线和连字符，最长 64 个字符"));
        return false;
    }
    record.id = id;

    const QString expectedDir = QDir::cleanPath(QDir::fromNativeSeparators(
        QFileInfo(AppPaths::serverDir(record.id)).absoluteFilePath()));
    const QString actualDir = QDir::cleanPath(QDir::fromNativeSeparators(
        QFileInfo(record.dir).absoluteFilePath()));
    if (record.dir.trimmed().isEmpty()
        || actualDir.compare(expectedDir, Qt::CaseInsensitive) != 0) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_INVALID"),
                         QStringLiteral("导入服务器目录必须与服务器 id 对应"),
                         expectedDir);
        return false;
    }
    const QString staging = stagingValue.toString();
    const bool hasStaging = !staging.trimmed().isEmpty();
    if (!hasStaging && !QFileInfo(expectedDir).isDir()) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_INVALID"),
                         QStringLiteral("导入服务器目录不存在"), expectedDir);
        return false;
    }
    if (hasStaging) {
        const QFileInfo stagingInfo(staging);
        const QString stagingRoot = QDir(AppPaths::pluginDataDir(manifest.id))
                                        .filePath(QStringLiteral("tmp"));
        const QString cleanStaging = QDir::cleanPath(QDir::fromNativeSeparators(
            stagingInfo.absoluteFilePath()));
        const QString cleanRoot = QDir::cleanPath(QDir::fromNativeSeparators(
            QFileInfo(stagingRoot).absoluteFilePath()));
        if (!stagingInfo.isDir()
            || !Archive::isInside(stagingRoot, staging)
            || cleanStaging.compare(cleanRoot, Qt::CaseInsensitive) == 0) {
            rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_INVALID"),
                             QStringLiteral("导入暂存目录必须是插件私有 tmp 目录下的子目录"), staging);
            return false;
        }
        if (QFileInfo::exists(expectedDir)) {
            rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_FAILED"),
                             QStringLiteral("导入目标目录已存在"), expectedDir);
            return false;
        }
    }

    record.dir = expectedDir;
    record.name = record.name.trimmed();
    if (record.name.isEmpty() || record.name.size() > 128) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_INVALID"),
                         QStringLiteral("导入服务器名称不能为空或过长"));
        return false;
    }
    if (record.rconPassword.size() < 12 || record.rconPassword.size() > 128) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_INVALID"),
                         QStringLiteral("导入服务器必须提供 12 到 128 个字符的新 RCON 密码"));
        return false;
    }
    if (record.runtime != QLatin1String("docker")
        && record.runtime != QLatin1String("host")) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_INVALID"),
                         QStringLiteral("导入服务器运行时必须是 docker 或 host"));
        return false;
    }

    record.jdkHome.clear();
    record.extraJavaOptions.clear();
    record.status = QStringLiteral("stopped");
    record.lastError.clear();
    record.lastStartAt = QDateTime();
    record.lastBackupAt = QDateTime();
    QString validationError;
    if (!record.isValid(&validationError)) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_INVALID"),
                         QStringLiteral("导入服务器记录未通过管理器校验"),
                         validationError);
        return false;
    }

    if (hasStaging
        && (!QDir().mkpath(QFileInfo(expectedDir).absolutePath())
            || !QDir().rename(staging, expectedDir))) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_FAILED"),
                         QStringLiteral("无法把导入暂存目录移动到服务器目录"), expectedDir);
        return false;
    }

    ServerStore store;
    QString error;
    if (!store.add(record, &error)) {
        if (hasStaging)
            QDir(expectedDir).removeRecursively();
        rejectHostAction(outcome, QStringLiteral("PLUGIN_SERVER_IMPORT_FAILED"),
                         QStringLiteral("导入服务器登记失败"), error);
        return false;
    }
    outcome->data.insert(QStringLiteral("registeredServer"), record.toJson(true));
    return true;
}

bool exportPluginFile(const PluginManifest &manifest, const QJsonValue &value,
                      PluginCallOutcome *outcome, QString *exportedPath = nullptr)
{
    if (!granted(manifest, QStringLiteral("filesystem.export"))) {
        rejectHostAction(outcome, QStringLiteral("PERMISSION_DENIED"),
                         QStringLiteral("插件 %1 没有文件导出权限").arg(manifest.id),
                         QStringLiteral("所需权限：filesystem.export；请在插件管理页面授权"));
        return false;
    }
    const QJsonObject operation = value.toObject();
    const QString source = operation.value(QStringLiteral("source")).toString();
    const QString target = operation.value(QStringLiteral("target")).toString();
    const QString dataDir = AppPaths::pluginDataDir(manifest.id);
    const QFileInfo sourceInfo(source);
    if (!sourceInfo.isFile() || !Archive::isInside(dataDir, source)) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_EXPORT_INVALID"),
                         QStringLiteral("只能导出插件私有数据目录中的文件"), source);
        return false;
    }
    if (target.trimmed().isEmpty() || !QFileInfo(target).isAbsolute()) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_EXPORT_INVALID"),
                         QStringLiteral("导出目标必须是绝对路径"), target);
        return false;
    }

    const QString cleanTarget = QDir::cleanPath(QFileInfo(target).absoluteFilePath());
    const QString cleanSource = QDir::cleanPath(sourceInfo.absoluteFilePath());
    if (cleanTarget.compare(cleanSource, Qt::CaseInsensitive) == 0) {
        if (exportedPath)
            *exportedPath = cleanTarget;
        else
            outcome->data.insert(QStringLiteral("exportedFile"), cleanTarget);
        return true;
    }
    const QFileInfo targetInfo(cleanTarget);
    if (!QDir().mkpath(targetInfo.absolutePath())) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_EXPORT_FAILED"),
                         QStringLiteral("无法创建导出目录"), targetInfo.absolutePath());
        return false;
    }
    if (targetInfo.exists() && !QFileInfo(cleanTarget).isFile()) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_EXPORT_FAILED"),
                         QStringLiteral("导出目标已存在且不是文件"), cleanTarget);
        return false;
    }
    if (targetInfo.exists() && !QFile::remove(cleanTarget)) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_EXPORT_FAILED"),
                         QStringLiteral("无法覆盖已有导出文件"), cleanTarget);
        return false;
    }
    if (!QFile::copy(sourceInfo.absoluteFilePath(), cleanTarget)) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_EXPORT_FAILED"),
                         QStringLiteral("复制导出文件失败"), cleanTarget);
        return false;
    }
    if (exportedPath)
        *exportedPath = cleanTarget;
    else
        outcome->data.insert(QStringLiteral("exportedFile"), cleanTarget);
    return true;
}

bool exportPluginFiles(const PluginManifest &manifest, const QJsonValue &value,
                       PluginCallOutcome *outcome)
{
    if (!value.isArray() || value.toArray().isEmpty()) {
        rejectHostAction(outcome, QStringLiteral("PLUGIN_EXPORT_INVALID"),
                         QStringLiteral("插件返回的批量导出操作必须是非空数组"));
        return false;
    }
    QJsonArray exported;
    for (const QJsonValue &operation : value.toArray()) {
        QString exportedPath;
        if (!exportPluginFile(manifest, operation, outcome, &exportedPath))
            return false;
        exported.append(exportedPath);
    }
    outcome->data.insert(QStringLiteral("exportedFiles"), exported);
    return true;
}

void cleanupImportWork(const PluginManifest &manifest, const QString &path)
{
    if (path.trimmed().isEmpty())
        return;
    const QString tmpRoot = QDir(AppPaths::pluginDataDir(manifest.id)).filePath(QStringLiteral("tmp"));
    const QString cleanPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    const QString cleanRoot = QDir::cleanPath(QFileInfo(tmpRoot).absoluteFilePath());
    if (!Archive::isInside(cleanRoot, cleanPath)
        || cleanPath.compare(cleanRoot, Qt::CaseInsensitive) == 0) {
        return;
    }
    QDir(cleanPath).removeRecursively();
}

bool hookMatches(const QStringList &declared, const QString &hook)
{
    for (const QString &entry : declared) {
        const QString normalized = entry.trimmed().toLower();
        if (normalized == hook.toLower())
            return true;
        if (normalized.endsWith(QLatin1String(".*"))
            && hook.toLower().startsWith(normalized.left(normalized.size() - 1)))
            return true;
    }
    return false;
}

/// Enabled plugins that can actually run (have a backend entry).
QVector<PluginManifest> runnablePlugins()
{
    QVector<PluginManifest> result;
    for (const PluginManifest &manifest : PackageManager::installed(false)) {
        if (manifest.runtimeEligible && manifest.hasBackend() && !manifest.backendEntry().isEmpty())
            result.append(manifest);
    }
    return result;
}

QString hookPermission(const QString &method)
{
    if (method.startsWith(QLatin1String("server.")))
        return QStringLiteral("servers.read");
    return QString();
}

QStringList nodePermissionArguments(const PluginManifest &manifest)
{
    QStringList args;
    args << QStringLiteral("--permission")
         << QStringLiteral("--allow-fs-read=%1").arg(QDir::toNativeSeparators(manifest.path))
         << QStringLiteral("--allow-fs-read=%1")
                .arg(QDir::toNativeSeparators(AppPaths::pluginDataDir(manifest.id)))
         << QStringLiteral("--allow-fs-write=%1")
                .arg(QDir::toNativeSeparators(AppPaths::pluginDataDir(manifest.id)));
    if (PluginPermissions::isGranted(manifest.grantedPermissions,
                                     QStringLiteral("filesystem.server.read"))
        || PluginPermissions::isGranted(manifest.grantedPermissions,
                                        QStringLiteral("filesystem.server.write"))) {
        args << QStringLiteral("--allow-fs-read=%1")
                    .arg(QDir::toNativeSeparators(AppPaths::serversDir()));
    }
    if (PluginPermissions::isGranted(manifest.grantedPermissions,
                                     QStringLiteral("filesystem.server.write"))) {
        args << QStringLiteral("--allow-fs-write=%1")
                    .arg(QDir::toNativeSeparators(AppPaths::serversDir()));
    }
    if (PluginPermissions::isGranted(manifest.grantedPermissions,
                                     QStringLiteral("process.spawn"))) {
        args << QStringLiteral("--allow-child-process");
    }
    return args;
}

} // namespace

QJsonObject PluginCallOutcome::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("ok"), ok);
    object.insert(QStringLiteral("plugin"), pluginId);
    object.insert(QStringLiteral("method"), method);
    object.insert(QStringLiteral("data"), data);
    object.insert(QStringLiteral("patch"), patch);
    object.insert(QStringLiteral("warnings"), QJsonArray::fromStringList(warnings));
    object.insert(QStringLiteral("log"), QJsonArray::fromStringList(log));
    object.insert(QStringLiteral("exitCode"), exitCode);
    object.insert(QStringLiteral("elapsedMs"), double(elapsedMs));
    if (!ok) {
        object.insert(QStringLiteral("error"),
                      QJsonObject {{QStringLiteral("code"), code},
                                   {QStringLiteral("message"), message},
                                   {QStringLiteral("detail"), detail}});
    }
    return object;
}

// ------------------------------------------------------------- launching -----

bool PluginRuntime::resolveLaunch(const PluginManifest &manifest,
                                  const QString &entryOverride,
                                  Launch *launch,
                                  QString *error)
{
    const QString entry = entryOverride.isEmpty() ? manifest.backendEntry() : entryOverride;
    if (entry.isEmpty()) {
        if (error)
            *error = QStringLiteral("插件 %1 没有后端入口").arg(manifest.id);
        return false;
    }
    // never execute a path that escapes the plugin directory: a manifest could
    // otherwise point at ../../Windows/System32/...
    if (!PackageManager::isSafePluginPath(entry)) {
        if (error)
            *error = QStringLiteral("插件入口路径不合法：%1").arg(entry);
        return false;
    }
    const QString script = QDir(manifest.path).filePath(entry);
    if (!Archive::isInside(manifest.path, script)) {
        if (error)
            *error = QStringLiteral("插件入口超出了插件目录：%1").arg(entry);
        return false;
    }
    if (!QFileInfo::exists(script)) {
        if (error)
            *error = QStringLiteral("入口文件不存在：%1").arg(script);
        return false;
    }

    QString runtime = Json::str(manifest.backend, QStringLiteral("runtime"),
                               QStringLiteral("auto")).toLower();
    const QString suffix = QFileInfo(script).suffix().toLower();
    if (runtime == QLatin1String("auto") || runtime.isEmpty()) {
        if (suffix == QLatin1String("js") || suffix == QLatin1String("mjs")
            || suffix == QLatin1String("cjs"))
            runtime = QStringLiteral("node");
        else if (suffix == QLatin1String("py"))
            runtime = QStringLiteral("python");
        else if (suffix == QLatin1String("jar"))
            runtime = QStringLiteral("java");
        else if (suffix == QLatin1String("exe") || suffix == QLatin1String("cmd")
                 || suffix == QLatin1String("bat") || suffix == QLatin1String("ps1"))
            runtime = QStringLiteral("exec");
        else
            runtime = QStringLiteral("exec");
    }

    Launch resolved;
    resolved.workingDirectory = manifest.path;
    if (runtime == QLatin1String("node")) {
        const QString node = ProcessRunner::resolveProgram({QStringLiteral("node")});
        if (node.isEmpty()) {
            if (error)
                *error = QStringLiteral("插件需要 Node.js 运行时，但未在 PATH 中找到 node");
            return false;
        }
        resolved.program = node;
        QDir().mkpath(AppPaths::pluginDataDir(manifest.id));
        if (manifest.apiVersion >= 2)
            resolved.arguments << nodePermissionArguments(manifest);
        resolved.arguments << script;
        resolved.label = QStringLiteral("node");
    } else if (runtime == QLatin1String("python")) {
        if (manifest.apiVersion >= 2) {
            if (error)
                *error = QStringLiteral("API 2 后端当前只支持 Node.js 沙箱；"
                                        "Python/Java/原生进程因缺少统一权限边界而被拒绝");
            return false;
        }
        const QString python = ProcessRunner::resolveProgram(
            {QStringLiteral("python"), QStringLiteral("python3"), QStringLiteral("py")});
        if (python.isEmpty()) {
            if (error)
                *error = QStringLiteral("插件需要 Python 运行时，但未在 PATH 中找到 python");
            return false;
        }
        resolved.program = python;
        resolved.arguments << script;
        resolved.label = QStringLiteral("python");
    } else if (runtime == QLatin1String("java")) {
        if (manifest.apiVersion >= 2) {
            if (error)
                *error = QStringLiteral("API 2 后端当前只支持 Node.js 沙箱；"
                                        "Python/Java/原生进程因缺少统一权限边界而被拒绝");
            return false;
        }
        const QString java = ProcessRunner::resolveProgram({QStringLiteral("java")});
        if (java.isEmpty()) {
            if (error)
                *error = QStringLiteral("插件需要 Java 运行时，但未在 PATH 中找到 java");
            return false;
        }
        resolved.program = java;
        resolved.arguments << QStringLiteral("-jar") << script;
        resolved.label = QStringLiteral("java");
    } else {
        if (manifest.apiVersion >= 2) {
            if (error)
                *error = QStringLiteral("API 2 不允许直接执行原生程序；请使用 Node.js 后端");
            return false;
        }
        resolved.program = script;
        resolved.label = QStringLiteral("exec");
    }
    resolved.arguments << Json::toList(manifest.backend.value(QStringLiteral("args")));
    *launch = resolved;
    return true;
}

QString PluginRuntime::describeRuntime(const PluginManifest &manifest, QString *error)
{
    Launch launch;
    if (!resolveLaunch(manifest, QString(), &launch, error))
        return QString();
    return QStringLiteral("%1 %2").arg(launch.program, StringUtil::joinArgs(launch.arguments));
}

// ------------------------------------------------------------------ call -----

PluginCallOutcome PluginRuntime::call(const PluginManifest &manifest,
                                      const QString &method,
                                      const QJsonObject &params,
                                      int timeoutMs)
{
    PluginCallOutcome outcome;
    outcome.pluginId = manifest.id;
    outcome.method = method;

    if (!manifest.runtimeEligible || manifest.apiVersion < PackageManager::supportedMinApi()) {
        outcome.code = QStringLiteral("PLUGIN_API_UNSUPPORTED");
        outcome.message = QStringLiteral("插件 %1 与当前插件 API 不兼容").arg(manifest.id);
        outcome.detail = manifest.validationErrors.join(QStringLiteral("\n"));
        Logger::warn(QStringLiteral("plugin"),
                     QStringLiteral("blocked incompatible plugin %1").arg(manifest.id));
        return outcome;
    }
    const QString required = hookPermission(method);
    if (!required.isEmpty()
        && !PluginPermissions::isGranted(manifest.grantedPermissions, required)) {
        outcome.code = QStringLiteral("PERMISSION_DENIED");
        outcome.message = QStringLiteral("插件 %1 没有服务器读取权限").arg(manifest.id);
        outcome.detail = QStringLiteral("所需权限：servers.read；请在插件管理页面授权");
        Logger::warn(QStringLiteral("plugin"),
                     QStringLiteral("permission denied for %1 method %2")
                         .arg(manifest.id, method));
        return outcome;
    }

    Launch launch;
    QString launchError;
    if (!resolveLaunch(manifest, QString(), &launch, &launchError)) {
        outcome.code = QStringLiteral("PLUGIN_RUNTIME_UNAVAILABLE");
        outcome.message = QStringLiteral("无法启动插件 %1").arg(manifest.id);
        outcome.detail = launchError;
        return outcome;
    }

    QJsonObject request;
    request.insert(QStringLiteral("apiVersion"), PackageManager::apiVersion());
    request.insert(QStringLiteral("apiRevision"), PackageManager::apiRevision());
    request.insert(QStringLiteral("plugin"), manifest.id);
    request.insert(QStringLiteral("method"), method);
    request.insert(QStringLiteral("params"), params);
    request.insert(QStringLiteral("caller"), QStringLiteral("mcsm-cli"));
    request.insert(QStringLiteral("pluginsDir"), AppPaths::pluginsDir());
    request.insert(QStringLiteral("dataDir"), AppPaths::pluginDataDir(manifest.id));
    request.insert(QStringLiteral("requestedAt"), QDateTime::currentDateTime().toString(Qt::ISODate));
    request.insert(QStringLiteral("managerVersion"), QCoreApplication::applicationVersion());
    request.insert(QStringLiteral("permissions"),
                   QJsonArray::fromStringList(manifest.grantedPermissions));
    if (granted(manifest, QStringLiteral("filesystem.server.read"))
        || granted(manifest, QStringLiteral("filesystem.server.write"))) {
        request.insert(QStringLiteral("serversDir"), AppPaths::serversDir());
    }
    if (granted(manifest, QStringLiteral("servers.read"))) {
        ServerStore store;
        QJsonArray servers;
        for (const ServerRecord &record : store.all())
            servers.append(record.toJson(true));
        request.insert(QStringLiteral("servers"), servers);
        if (!store.isHealthy())
            request.insert(QStringLiteral("serversError"), store.lastError());
    }

    const QByteArray payload = QJsonDocument(request).toJson(QJsonDocument::Compact) + "\n";
    const int effectiveTimeout =
        timeoutMs > 0 ? timeoutMs : Json::integer(manifest.backend, QStringLiteral("timeoutMs"), 30000);

    QElapsedTimer timer;
    timer.start();
    QProcessEnvironment pluginEnvironment = QProcessEnvironment::systemEnvironment();
    pluginEnvironment.remove(QStringLiteral("MCSM_BACKEND"));
    pluginEnvironment.remove(QStringLiteral("MCSM_HOME"));
    pluginEnvironment.insert(QStringLiteral("MCSM_PLUGIN_ID"), manifest.id);
    pluginEnvironment.insert(QStringLiteral("MCSM_PLUGIN_DATA"),
                             AppPaths::pluginDataDir(manifest.id));
    pluginEnvironment.insert(QStringLiteral("MCSM_GRANTED_PERMISSIONS"),
                             manifest.grantedPermissions.join(QLatin1Char(',')));
    pluginEnvironment.insert(QStringLiteral("MCSM_MANAGER_VERSION"), QCoreApplication::applicationVersion());
    const ProcessResult result = ProcessRunner::run(launch.program, launch.arguments, effectiveTimeout,
                                                    payload, launch.workingDirectory, pluginEnvironment);
    outcome.elapsedMs = timer.elapsed();
    outcome.exitCode = result.exitCode;

    const QStringList lines = StringUtil::splitLines(result.stdOut);
    QJsonObject response;
    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty())
            continue;
        bool parsed = false;
        const QJsonObject object = Json::parseObject(trimmed, &parsed);
        if (!parsed)
            continue;
        if (object.contains(QStringLiteral("type"))) {
            const QString type = object.value(QStringLiteral("type")).toString();
            if (type == QLatin1String("log"))
                outcome.log << object.value(QStringLiteral("line")).toString();
            continue;
        }
        if (object.contains(QStringLiteral("ok")))
            response = object;
    }

    if (!result.started) {
        outcome.code = QStringLiteral("PLUGIN_RUNTIME_UNAVAILABLE");
        outcome.message = QStringLiteral("插件进程启动失败");
        outcome.detail = result.errorText();
        return outcome;
    }
    if (result.timedOut) {
        outcome.code = QStringLiteral("PLUGIN_TIMEOUT");
        outcome.message = QStringLiteral("插件 %1 调用超时").arg(manifest.id);
        outcome.detail = QStringLiteral("method=%1 timeout=%2ms").arg(method).arg(effectiveTimeout);
        return outcome;
    }
    if (response.isEmpty()) {
        outcome.code = QStringLiteral("PLUGIN_PROTOCOL_ERROR");
        outcome.message = QStringLiteral("插件 %1 没有返回合法的 JSON 结果").arg(manifest.id);
        outcome.detail = result.stdErr.trimmed().isEmpty() ? StringUtil::ellipsize(result.stdOut, 600)
                                                           : result.errorText();
        return outcome;
    }

    outcome.ok = response.value(QStringLiteral("ok")).toBool(false);
    outcome.data = response.value(QStringLiteral("data")).toObject();
    outcome.patch = response.value(QStringLiteral("patch")).toObject();
    outcome.warnings = Json::toList(response.value(QStringLiteral("warnings")));
    outcome.log += Json::toList(response.value(QStringLiteral("log")));
    if (outcome.ok && response.contains(QStringLiteral("registerServer"))) {
        const bool registered = importServer(
            manifest, response.value(QStringLiteral("registerServer")),
            response.value(QStringLiteral("importStagingDir")), &outcome);
        cleanupImportWork(manifest, response.value(QStringLiteral("cleanupDir")).toString());
        if (!registered)
            return outcome;
    }
    if (outcome.ok && response.contains(QStringLiteral("exportFile"))
        && !exportPluginFile(manifest, response.value(QStringLiteral("exportFile")), &outcome)) {
        return outcome;
    }
    if (outcome.ok && response.contains(QStringLiteral("exportFiles"))
        && !exportPluginFiles(manifest, response.value(QStringLiteral("exportFiles")), &outcome)) {
        return outcome;
    }
    if (!outcome.ok) {
        const QJsonObject error = response.value(QStringLiteral("error")).toObject();
        outcome.code = Json::str(error, QStringLiteral("code"), QStringLiteral("PLUGIN_ERROR"));
        outcome.message = Json::str(error, QStringLiteral("message"),
                                   QStringLiteral("插件 %1 返回错误").arg(manifest.id));
        outcome.detail = Json::str(error, QStringLiteral("detail"));
    }
    if (!result.stdErr.trimmed().isEmpty())
        outcome.log << result.stdErr.trimmed();
    return outcome;
}

QVector<PluginCallOutcome> PluginRuntime::callHook(const QString &hook,
                                                   const QJsonObject &payload,
                                                   int timeoutMs)
{
    QVector<PluginCallOutcome> outcomes;
    for (const PluginManifest &manifest : runnablePlugins()) {
        if (!hookMatches(matchingHooks(manifest), hook))
            continue;
        outcomes.append(call(manifest, hook, payload, timeoutMs));
    }
    return outcomes;
}

Result PluginRuntime::notify(const QString &hook, const QJsonObject &payload)
{
    const QVector<PluginCallOutcome> outcomes = callHook(hook, payload);
    QJsonArray array;
    QStringList warnings;
    for (const PluginCallOutcome &outcome : outcomes) {
        array.append(outcome.toJson());
        if (!outcome.ok) {
            warnings << QStringLiteral("插件 %1 的 %2 钩子执行失败：%3")
                            .arg(outcome.pluginId, hook,
                                 outcome.detail.isEmpty() ? outcome.message : outcome.detail);
            Logger::warn(QStringLiteral("plugin"),
                         QStringLiteral("hook %1 on %2 failed: %3")
                             .arg(hook, outcome.pluginId, outcome.message));
        }
        for (const QString &warning : outcome.warnings)
            warnings << QStringLiteral("[%1] %2").arg(outcome.pluginId, warning);
    }
    Result result = Result::ok(QJsonObject {{QStringLiteral("hook"), hook},
                                            {QStringLiteral("executed"), array.size()},
                                            {QStringLiteral("results"), array}});
    for (const QString &warning : warnings)
        result.warn(warning);
    return result;
}

QJsonObject PluginRuntime::serverPayload(const ServerRecord &record, const QJsonObject &extra)
{
    QJsonObject server;
    server.insert(QStringLiteral("id"), record.id);
    server.insert(QStringLiteral("name"), record.name);
    server.insert(QStringLiteral("type"), record.type);
    server.insert(QStringLiteral("mcVersion"), record.mcVersion);
    server.insert(QStringLiteral("build"), record.build);
    server.insert(QStringLiteral("jarName"), record.jarName);
    server.insert(QStringLiteral("image"), record.image);
    server.insert(QStringLiteral("runtime"), record.runtime);
    server.insert(QStringLiteral("memory"), record.memory);
    server.insert(QStringLiteral("memoryLimit"), record.memoryLimit);
    server.insert(QStringLiteral("port"), record.port);
    server.insert(QStringLiteral("rconPort"), record.rconPort);
    server.insert(QStringLiteral("motd"), record.motd);
    server.insert(QStringLiteral("levelName"), record.levelName);
    server.insert(QStringLiteral("status"), record.status);
    server.insert(QStringLiteral("eulaAccepted"), record.eulaAccepted);
    server.insert(QStringLiteral("autoRestart"), record.autoRestart);
    server.insert(QStringLiteral("autoStart"), record.autoStart);
    server.insert(QStringLiteral("manualInstall"), record.manualInstall);
    server.insert(QStringLiteral("createdAt"), record.createdAt.toString(Qt::ISODate));
    server.insert(QStringLiteral("lastStartAt"), record.lastStartAt.toString(Qt::ISODate));
    server.insert(QStringLiteral("lastBackupAt"), record.lastBackupAt.toString(Qt::ISODate));
    QJsonObject payload;
    payload.insert(QStringLiteral("server"), server);
    payload.insert(QStringLiteral("serverDir"), record.dir);
    payload.insert(QStringLiteral("timestamp"), QDateTime::currentDateTime().toString(Qt::ISODate));
    for (auto it = extra.constBegin(); it != extra.constEnd(); ++it)
        payload.insert(it.key(), it.value());
    return payload;
}

// --------------------------------------------------------- start patching ----

QJsonObject PluginRuntime::readStartPatch(const ServerRecord &record)
{
    if (record.id.isEmpty())
        return QJsonObject();
    const QString path = AppPaths::serverStartPatchFile(record.id);
    if (!QFileInfo::exists(path))
        return QJsonObject();
    return Json::readObjectFile(path);
}

Result PluginRuntime::refreshStartPatch(const ServerRecord &record)
{
    const QString path = AppPaths::serverStartPatchFile(record.id);

    QVector<PluginManifest> candidates;
    for (const PluginManifest &manifest : runnablePlugins()) {
        if (hookMatches(matchingHooks(manifest), QStringLiteral("server.beforeStart")))
            candidates.append(manifest);
    }
    if (candidates.isEmpty()) {
        QFile::remove(path);
        return Result::ok(QJsonObject {{QStringLiteral("applied"), QJsonArray()}});
    }

    QStringList jvmArgs;
    QStringList dockerArgs;
    QJsonObject env;
    QStringList notes;
    QStringList applied;
    QJsonArray results;

    const QJsonObject payload = serverPayload(record);
    for (const PluginManifest &manifest : candidates) {
        const PluginCallOutcome outcome = call(manifest, QStringLiteral("server.beforeStart"), payload);
        results.append(outcome.toJson());
        if (!outcome.ok) {
            notes << QStringLiteral("插件 %1 调优失败：%2")
                         .arg(manifest.id,
                              outcome.detail.isEmpty() ? outcome.message : outcome.detail);
            continue;
        }
        const bool hasPatch = !outcome.patch.isEmpty();
        const bool canPatch = PluginPermissions::isGranted(
            manifest.grantedPermissions, QStringLiteral("server.start.patch"));
        if (hasPatch && !canPatch) {
            const QString warning =
                QStringLiteral("插件 %1 生成了启动参数修改，但用户未授予 "
                               "server.start.patch，修改已忽略")
                    .arg(manifest.id);
            notes << warning;
            Logger::warn(QStringLiteral("plugin"), warning);
            continue;
        }
        if (outcome.patch.value(QStringLiteral("cancel")).toBool(false)) {
            return Result::fail(
                QStringLiteral("PLUGIN_CANCELLED_START"),
                QStringLiteral("插件 %1 阻止了启动").arg(manifest.id),
                outcome.patch.value(QStringLiteral("reason")).toString(outcome.message));
        }
        const QStringList args = Json::toList(outcome.patch.value(QStringLiteral("jvmArgs")));
        for (const QString &arg : args) {
            if (!arg.trimmed().isEmpty() && !jvmArgs.contains(arg))
                jvmArgs << arg;
        }
        const QStringList dargs = Json::toList(outcome.patch.value(QStringLiteral("dockerArgs")));
        if (!dargs.isEmpty()
            && !PluginPermissions::isGranted(manifest.grantedPermissions,
                                             QStringLiteral("docker.args"))) {
            const QString warning =
                QStringLiteral("插件 %1 想追加 Docker 参数，但用户未授予 docker.args，已忽略")
                    .arg(manifest.id);
            notes << warning;
            Logger::warn(QStringLiteral("plugin"), warning);
        } else {
            for (const QString &arg : dargs)
                dockerArgs << arg;
        }
        const QJsonObject patchEnv = outcome.patch.value(QStringLiteral("env")).toObject();
        for (auto it = patchEnv.constBegin(); it != patchEnv.constEnd(); ++it)
            env.insert(it.key(), it.value());
        const QString note = outcome.patch.value(QStringLiteral("note")).toString();
        if (!note.isEmpty())
            notes << QStringLiteral("[%1] %2").arg(manifest.id, note);
        applied << manifest.id;
    }

    if (applied.isEmpty()) {
        QFile::remove(path);
        Result result = Result::ok(QJsonObject {{QStringLiteral("applied"), QJsonArray()},
                                                {QStringLiteral("results"), results}});
        for (const QString &note : notes)
            result.warn(note);
        return result;
    }

    QJsonObject patch;
    patch.insert(QStringLiteral("jvmArgs"), QJsonArray::fromStringList(jvmArgs));
    patch.insert(QStringLiteral("dockerArgs"), QJsonArray::fromStringList(dockerArgs));
    patch.insert(QStringLiteral("env"), env);
    patch.insert(QStringLiteral("notes"), QJsonArray::fromStringList(notes));
    patch.insert(QStringLiteral("appliedPlugins"), QJsonArray::fromStringList(applied));
    patch.insert(QStringLiteral("updatedAt"), QDateTime::currentDateTime().toString(Qt::ISODate));
    patch.insert(QStringLiteral("server"), record.id);

    QString writeError;
    if (!Json::writeObjectFile(path, patch, &writeError)) {
        return Result::fail(QStringLiteral("IO_ERROR"),
                            QStringLiteral("无法写入插件启动补丁"), writeError);
    }

    Result result = Result::ok(QJsonObject {{QStringLiteral("applied"), QJsonArray::fromStringList(applied)},
                                            {QStringLiteral("jvmArgs"), QJsonArray::fromStringList(jvmArgs)},
                                            {QStringLiteral("dockerArgs"), QJsonArray::fromStringList(dockerArgs)},
                                            {QStringLiteral("env"), env},
                                            {QStringLiteral("notes"), QJsonArray::fromStringList(notes)},
                                            {QStringLiteral("path"), path},
                                            {QStringLiteral("results"), results}});
    for (const QString &note : notes)
        result.warn(note);
    return result;
}

// --------------------------------------------------------------- services ----

QJsonObject PluginRuntime::serviceFile(const QString &pluginId)
{
    return Json::readObjectFile(
        QDir(AppPaths::pluginDataDir(pluginId)).filePath(serviceFileName()));
}

bool PluginRuntime::writeServiceFile(const QString &pluginId, const QJsonObject &object)
{
    const QString path = QDir(AppPaths::pluginDataDir(pluginId)).filePath(serviceFileName());
    if (object.isEmpty())
        return QFile::remove(path);
    QString error;
    return Json::writeObjectFile(path, object, &error);
}

Result PluginRuntime::serviceStart(const QString &pluginId)
{
    const PluginManifest manifest = PackageManager::find(pluginId);
    if (manifest.id.isEmpty())
        return Result::fail(QStringLiteral("NOT_FOUND"),
                            QStringLiteral("插件 %1 未安装").arg(pluginId));
    if (!manifest.runtimeEligible) {
        return Result::fail(QStringLiteral("PLUGIN_API_UNSUPPORTED"),
                            QStringLiteral("插件与当前 API 不兼容，无法启动服务"),
                            manifest.validationErrors.join(QStringLiteral("\n")));
    }
    if (!PluginPermissions::isGranted(manifest.grantedPermissions,
                                      QStringLiteral("web.service"))) {
        return Result::fail(
            QStringLiteral("PERMISSION_DENIED"),
            QStringLiteral("插件 %1 没有启动本地 Web 服务的权限").arg(manifest.id),
            QStringLiteral("请在插件管理页面授予 web.service"));
    }
    const QString service = Json::str(manifest.web, QStringLiteral("service"));
    if (service.isEmpty())
        return Result::fail(QStringLiteral("PLUGIN_NO_SERVICE"),
                            QStringLiteral("插件 %1 没有声明可启动的服务").arg(manifest.id),
                            QStringLiteral("在 plugin.json 的 web.service 中指定入口脚本"));

    const QJsonObject existing = serviceFile(manifest.id);
    const qint64 existingPid = qint64(existing.value(QStringLiteral("pid")).toDouble());
    if (existingPid > 0
        && servicePidMatches(existingPid, existing.value(QStringLiteral("image")).toString(),
                             existing.value(QStringLiteral("command")).toString()))
        return Result::ok(QJsonObject {{QStringLiteral("alreadyRunning"), true},
                                       {QStringLiteral("pid"), double(existingPid)},
                                       {QStringLiteral("url"),
                                        existing.value(QStringLiteral("url")).toString()}});

    Launch launch;
    QString launchError;
    if (!resolveLaunch(manifest, service, &launch, &launchError))
        return Result::fail(QStringLiteral("PLUGIN_RUNTIME_UNAVAILABLE"),
                            QStringLiteral("无法启动插件服务"), launchError);

    const int port = manifest.webPort();
    QProcess process;
    process.setProgram(launch.program);
    process.setArguments(launch.arguments);
    process.setWorkingDirectory(launch.workingDirectory);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("MCSM_PLUGIN_ID"), manifest.id);
    environment.insert(QStringLiteral("MCSM_PLUGIN_DIR"), manifest.path);
    environment.insert(QStringLiteral("MCSM_PLUGIN_DATA"), AppPaths::pluginDataDir(manifest.id));
    environment.remove(QStringLiteral("MCSM_BACKEND"));
    environment.remove(QStringLiteral("MCSM_HOME"));
    environment.insert(QStringLiteral("MCSM_GRANTED_PERMISSIONS"),
                       manifest.grantedPermissions.join(QLatin1Char(',')));
    environment.insert(QStringLiteral("MCSM_MANAGER_VERSION"), QCoreApplication::applicationVersion());
    if (port > 0)
        environment.insert(QStringLiteral("MCSM_PLUGIN_PORT"), QString::number(port));
    process.setProcessEnvironment(environment);

    qint64 pid = 0;
    if (!process.startDetached(&pid)) {
        return Result::fail(QStringLiteral("PLUGIN_RUNTIME_UNAVAILABLE"),
                            QStringLiteral("插件服务启动失败"), process.errorString());
    }

    QJsonObject record;
    record.insert(QStringLiteral("id"), manifest.id);
    record.insert(QStringLiteral("pid"), double(pid));
    record.insert(QStringLiteral("image"), QFileInfo(launch.program).fileName());
    record.insert(QStringLiteral("port"), port);
    record.insert(QStringLiteral("entry"), service);
    record.insert(QStringLiteral("command"),
                  QStringLiteral("%1 %2").arg(launch.program,
                                              StringUtil::joinArgs(launch.arguments)).trimmed());
    record.insert(QStringLiteral("url"), port > 0
                                            ? QStringLiteral("http://127.0.0.1:%1/").arg(port)
                                            : QString());
    record.insert(QStringLiteral("startedAt"), QDateTime::currentDateTime().toString(Qt::ISODate));
    if (!writeServiceFile(manifest.id, record)) {
        // do not leave an untracked service process behind
        ProcessRunner::killProcess(pid, true, 20000);
        return Result::fail(QStringLiteral("IO_ERROR"),
                            QStringLiteral("无法写入插件服务状态，已终止刚启动的进程"));
    }

    QJsonObject data = record;
    data.insert(QStringLiteral("command"), QStringLiteral("%1 %2")
                                              .arg(launch.program,
                                                   StringUtil::joinArgs(launch.arguments)));
    return Result::ok(data);
}

Result PluginRuntime::serviceStop(const QString &pluginId)
{
    const PluginManifest manifest = PackageManager::find(pluginId);
    if (manifest.id.isEmpty())
        return Result::fail(QStringLiteral("NOT_FOUND"),
                            QStringLiteral("插件 %1 未安装").arg(pluginId));
    const QJsonObject record = serviceFile(manifest.id);
    const qint64 pid = qint64(record.value(QStringLiteral("pid")).toDouble());
    bool stopped = false;
    if (pid > 0 && ProcessRunner::processAlive(pid)) {
        if (!servicePidMatches(pid, record.value(QStringLiteral("image")).toString(),
                               record.value(QStringLiteral("command")).toString())) {
            // The PID now belongs to an unrelated program: never kill it.
            writeServiceFile(manifest.id, QJsonObject());
            return Result::fail(QStringLiteral("SERVICE_PID_REUSED"),
                                QStringLiteral("记录的 PID 已被其它程序占用，已清理状态但未结束该进程"),
                                QStringLiteral("pid=%1").arg(pid));
        }
        stopped = ProcessRunner::killProcess(pid, true, 30000);
        if (!stopped) {
            return Result::fail(QStringLiteral("STOP_FAILED"),
                                QStringLiteral("无法停止插件服务进程"),
                                QStringLiteral("pid=%1").arg(pid));
        }
    }
    if (!writeServiceFile(manifest.id, QJsonObject()))
        return Result::fail(QStringLiteral("IO_ERROR"),
                            QStringLiteral("服务已停止，但无法清除 service.json"));
    return Result::ok(QJsonObject {{QStringLiteral("id"), manifest.id},
                                   {QStringLiteral("stopped"), stopped},
                                   {QStringLiteral("pid"), double(pid)}});
}

Result PluginRuntime::serviceStatus(const QString &pluginId)
{
    const PluginManifest manifest = PackageManager::find(pluginId);
    if (manifest.id.isEmpty())
        return Result::fail(QStringLiteral("NOT_FOUND"),
                            QStringLiteral("插件 %1 未安装").arg(pluginId));
    const QJsonObject record = serviceFile(manifest.id);
    const qint64 pid = qint64(record.value(QStringLiteral("pid")).toDouble());
    const int port = record.value(QStringLiteral("port")).toInt();
    const bool alive = servicePidMatches(pid, record.value(QStringLiteral("image")).toString(),
                                         record.value(QStringLiteral("command")).toString());
    const bool listening = ProcessRunner::portOpen(quint16(port));
    QJsonObject data = record;
    data.insert(QStringLiteral("id"), manifest.id);
    data.insert(QStringLiteral("name"), manifest.name);
    data.insert(QStringLiteral("running"), alive || listening);
    data.insert(QStringLiteral("pidAlive"), alive);
    data.insert(QStringLiteral("listening"), listening);
    data.insert(QStringLiteral("declared"), !Json::str(manifest.web, QStringLiteral("service")).isEmpty());
    data.insert(QStringLiteral("hasPanel"), !manifest.webEntry().isEmpty());
    if (!manifest.webEntry().isEmpty())
        data.insert(QStringLiteral("panelPath"), QDir(manifest.path).filePath(manifest.webEntry()));
    return Result::ok(data);
}

} // namespace mcsm
