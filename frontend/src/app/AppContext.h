#pragma once

#include <QJsonObject>
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QSettings>
#include <QTimer>

#include <functional>

#include "app/BackendClient.h"
#include "app/ThemeManager.h"
#include "model/ServerModel.h"

namespace mcsm {

class PluginHost;

/// Application wide services: backend bridge, server list, theme, settings and
/// the background poller that keeps container states fresh.
class AppContext : public QObject
{
    Q_OBJECT

public:
    static AppContext *instance();

    BackendClient *backend() const { return m_backend; }
    ThemeManager *theme() const { return ThemeManager::instance(); }
    ServerModel *servers() const { return m_servers; }
    QSettings *settings() const { return m_settings; }
    /// Plugin packages: frontend script host plus the installed package list.
    PluginHost *plugins() const { return m_plugins; }

    void bootstrap();

    QString selectedServerId() const { return m_selectedId; }
    void setSelectedServerId(const QString &id);

    /// Marks whether the config page holds edits for `serverId` that were not saved
    /// (and therefore are not in a backup). Shown as a '*' after the server name.
    void setConfigEditing(const QString &serverId, bool editing);
    bool isConfigEditing(const QString &serverId) const;

    bool animationsEnabled() const;
    void setAnimationsEnabled(bool enabled);
    double animationScale() const;
    void setAnimationScale(double scale);

    ThemeManager::AccentStyle accentStyle() const;
    void setAccentStyle(ThemeManager::AccentStyle style);
    QString fontFamily() const;
    void setFontFamily(const QString &family);

    /// Experimental features (currently: running a server on a JDK cloned from
    /// this machine). Enabled from the settings menu.
    bool experimentalEnabled() const;
    void setExperimentalEnabled(bool enabled);
    /// Second gate on the experimental page: allows editing an existing
    /// Docker-backed server by rebuilding its container.
    bool containerEditingEnabled() const;
    void setContainerEditingEnabled(bool enabled);

    QString dataHome() const;
    void setDataHome(const QString &home);
    /// Sets the backend executable. A custom path is persisted only when the
    /// user explicitly chose it from Settings.
    void setBackendExecutable(const QString &path, bool userConfirmed);

    /// Refreshes the server list from the backend.
    void refreshServers(std::function<void(bool ok, const QString &message)> done = {});

    void selectedServer(std::function<void(const ServerInfo &, const QString &error)> done);

    void logActivity(const QString &message, const QString &level = QStringLiteral("info"));
    QVector<QPair<QString, QString>> activity() const { return m_activity; }

    /// Re-runs `mcsm-cli doctor` and broadcasts the result. Called periodically
    /// and by every "refresh" action, so the title bar follows Docker being
    /// started or stopped while the app is already running.
    void refreshEnvironment(bool force = false);
    QJsonObject environment() const { return m_environment; }

    /// Rate limiter for "refresh when this page becomes visible" work. Returns
    /// true when `key` was not used within `minIntervalMs`; without it, rapid
    /// page switching spawns one backend process per activation.
    bool throttle(const QString &key, int minIntervalMs);

    /// Applies the active surface palette to a top-level dialog. Reused by
    /// dialogs created after the last global theme application.
    static void applyDialogSurface(QWidget *widget);

    /// Starts `mcsm-cli daemon` so scheduled backups keep running while the app
    /// is open. Safe to call repeatedly.
    void startScheduler();
    void stopScheduler();
    bool schedulerRunning() const;

signals:
    void serversRefreshed(bool ok, const QString &message);
    void selectionChanged(const QString &serverId);
    /// Emitted when a server starts or stops having unsaved config edits.
    void configEditingChanged();
    void activityAdded(const QString &message, const QString &level);
    void notify(const QString &message, const QString &level);
    void themeChanged();
    void experimentalChanged(bool enabled);
    void containerEditingChanged(bool enabled);
    void environmentChanged(const QJsonObject &doctor);
    void backendAvailabilityChanged(bool available);

private slots:
    void onPoll();
    void onThemeChanged();

private:
    explicit AppContext(QObject *parent = nullptr);
    void applyTheme();
    /// Resolves the backend data root once, without blocking the GUI thread.
    void resolveDataHome();
    static void applyComboPopupStyle(QApplication *application);
    void loadSettings();
    void saveSettings();
    bool eventFilter(QObject *watched, QEvent *event) override;

    BackendClient *m_backend = nullptr;
    ServerModel *m_servers = nullptr;
    PluginHost *m_plugins = nullptr;
    QSettings *m_settings = nullptr;
    QTimer m_pollTimer;
    QTimer m_settingsSyncTimer;
    QHash<QString, QElapsedTimer> m_throttles;
    QElapsedTimer m_environmentTimer;
    QPointer<QProcess> m_daemon;
    QString m_selectedId;
    QSet<QString> m_configEditing;
    QVector<QPair<QString, QString>> m_activity;
    QJsonObject m_environment;
    QString m_dataHomeCache;
    /// Sequence of server-list requests: replies older than the newest request
    /// are ignored so a slow snapshot cannot roll the UI back.
    quint64 m_serverListSeq = 0;
    bool m_pollInFlight = false;
    int m_pollTicks = 0;
    bool m_backendExecutableConfirmed = false;
    bool m_experimental = false;
    bool m_containerEditing = false;
    bool m_bootstrapped = false;
    bool m_suppressSave = false;
};

} // namespace mcsm
