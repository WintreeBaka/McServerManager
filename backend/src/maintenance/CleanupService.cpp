#include "maintenance/CleanupService.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>

#include <functional>

#include "core/AppPaths.h"
#include "core/Archive.h"
#include "core/StringUtil.h"
#include "docker/DockerManager.h"
#include "server/ServerLifecycle.h"
#include "server/ServerStore.h"

namespace mcsm {
namespace {

struct CleanupStats
{
    qint64 deletedFiles = 0;
    qint64 deletedBytes = 0;
    qint64 skippedFiles = 0;
    QStringList skipped;
};

QString readablePath(const QString &path)
{
    return QDir::toNativeSeparators(path);
}

bool isCurrentBackendLog(const QString &path)
{
    const QFileInfo current(AppPaths::logFilePath());
    const QFileInfo candidate(path);
    return candidate.absolutePath() == current.absolutePath()
        && candidate.fileName().compare(current.fileName(), Qt::CaseInsensitive) == 0;
}

void removeFiles(const QString &directory, const QString &scope, const std::function<bool(const QString &)> &skip,
                 CleanupStats &total, QJsonObject *categories)
{
    const QFileInfo rootInfo(directory);
    if (!rootInfo.exists() || !rootInfo.isDir())
        return;

    CleanupStats scopeStats;
    QDirIterator it(directory, QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (skip && skip(path)) {
            ++scopeStats.skippedFiles;
            scopeStats.skipped.append(readablePath(path));
            continue;
        }
        if (!Archive::isInside(directory, path)) {
            ++scopeStats.skippedFiles;
            scopeStats.skipped.append(readablePath(path));
            continue;
        }

        const qint64 size = it.fileInfo().size();
        QFile file(path);
        if (file.remove()) {
            ++scopeStats.deletedFiles;
            scopeStats.deletedBytes += size;
        } else {
            ++scopeStats.skippedFiles;
            scopeStats.skipped.append(readablePath(path));
        }
    }

    total.deletedFiles += scopeStats.deletedFiles;
    total.deletedBytes += scopeStats.deletedBytes;
    total.skippedFiles += scopeStats.skippedFiles;
    total.skipped.append(scopeStats.skipped);
    const QJsonObject previous = categories->value(scope).toObject();
    categories->insert(
        scope, QJsonObject {
                   {QStringLiteral("files"),
                    Json::bigint(previous, QStringLiteral("files")) + scopeStats.deletedFiles},
                   {QStringLiteral("bytes"),
                    Json::bigint(previous, QStringLiteral("bytes")) + scopeStats.deletedBytes},
                   {QStringLiteral("skipped"),
                    Json::bigint(previous, QStringLiteral("skipped")) + scopeStats.skippedFiles},
               });
}

bool isConfirmationPath(const QString &path)
{
    const QString relative = QDir(AppPaths::tmpDir()).relativeFilePath(path);
    return relative == QStringLiteral("confirmations")
        || relative.startsWith(QStringLiteral("confirmations/"))
        || relative.startsWith(QStringLiteral("confirmations\\"));
}

} // namespace

Result CleanupService::clean()
{
    QString ensureError;
    if (!AppPaths::ensure(&ensureError)) {
        return Result::fail(QStringLiteral("CLEANUP_FAILED"),
                            QStringLiteral("无法初始化数据目录"), ensureError);
    }

    CleanupStats total;
    QJsonObject categories;
    removeFiles(AppPaths::cacheDir(), QStringLiteral("cache"), {}, total, &categories);
    removeFiles(AppPaths::logsDir(), QStringLiteral("logs"), isCurrentBackendLog, total, &categories);
    removeFiles(AppPaths::tmpDir(), QStringLiteral("temp"), isConfirmationPath, total, &categories);

    ServerStore store;
    const QVector<ServerRecord> records = store.all();
    const DockerStatus docker = DockerManager::status();
    const bool dockerCannotRunContainers = !docker.cliFound || !docker.daemonRunning;
    if (!store.isHealthy()) {
        total.skipped.append(QStringLiteral("服务器列表损坏，已跳过所有服务器日志"));
    } else {
        for (const ServerRecord &record : records) {
            QString invalidReason;
            if (!record.isValid(&invalidReason)) {
                total.skipped.append(QStringLiteral("服务器 %1：%2").arg(record.id, invalidReason));
                continue;
            }
            const QString state = ServerLifecycle::runtimeState(record);
            // When Docker itself is unavailable, a container cannot be running.
            // Treat the resulting "unknown" as inactive so its old console log is
            // still disposable. Other unknown states remain protected.
            const bool inactive = state == QLatin1String("stopped")
                || (state == QLatin1String("unknown") && dockerCannotRunContainers);
            if (!inactive) {
                total.skipped.append(
                    QStringLiteral("服务器 %1 当前状态为 %2，已保留其日志")
                        .arg(record.name.isEmpty() ? record.id : record.name, state));
                continue;
            }
            const QString logDir = QDir(record.dir).filePath(QStringLiteral("logs"));
            removeFiles(logDir, QStringLiteral("serverLogs"), [&record](const QString &path) {
                return !Archive::isInside(record.dir, path);
            }, total, &categories);
        }
    }

    QJsonArray skipped;
    for (const QString &item : total.skipped)
        skipped.append(item);

    Result result = Result::ok(QJsonObject {
        {QStringLiteral("deletedFiles"), total.deletedFiles},
        {QStringLiteral("deletedBytes"), total.deletedBytes},
        {QStringLiteral("sizeText"), StringUtil::humanBytes(total.deletedBytes)},
        {QStringLiteral("skippedFiles"), total.skippedFiles},
        {QStringLiteral("skipped"), skipped},
        {QStringLiteral("categories"), categories},
        {QStringLiteral("preserved"),
         QJsonArray::fromStringList(
             {QStringLiteral("世界与配置"), QStringLiteral("世界备份与配置回滚"),
              QStringLiteral("服务器插件与插件数据"), QStringLiteral("服务端 jar"),
              QStringLiteral("进行中的确认码")})},
    });
    if (!total.skipped.isEmpty()) {
        result.warn(QStringLiteral("有 %1 个文件或目录被保留，请查看 skipped 列表")
                        .arg(total.skipped.size()));
    }
    return result;
}

} // namespace mcsm
