#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>

#include "model/ServerTypes.h"
#include "widgets/Common.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QToolButton;

namespace mcsm {

class ContainerPage : public PageBase
{
    Q_OBJECT

public:
    explicit ContainerPage(QWidget *parent = nullptr);

    void onActivated() override;
    void onServerSelectionChanged(const QString &serverId) override;

private:
    QWidget *buildRiskCard();
    QWidget *buildEditorCard();
    void loadServer(const QString &serverId, bool force = false);
    void applyServer(const ServerInfo &info);
    void loadServerTypes(const QString &currentType);
    void loadVersions(const QString &type, const QString &currentVersion);
    void loadJavaReleases(int currentMajor);
    void updateRuntimePreview();
    void ensureJavaMajor(int major);
    void setEditorEnabled(bool enabled);
    void requestRebuild();
    void setBusy(bool busy);
    void setStatus(const QString &text, bool error = false);

    ServerSelector *m_selector = nullptr;
    QLabel *m_targetLabel = nullptr;
    QLabel *m_runtimeLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    QComboBox *m_memory = nullptr;
    QLineEdit *m_memoryLimit = nullptr;
    QComboBox *m_type = nullptr;
    QComboBox *m_version = nullptr;
    QComboBox *m_java = nullptr;
    QLabel *m_sourceHint = nullptr;
    QLabel *m_imagePreview = nullptr;
    QToolButton *m_advancedToggle = nullptr;
    QWidget *m_advancedPanel = nullptr;
    QLineEdit *m_javaOptions = nullptr;
    QPlainTextEdit *m_startScriptExtra = nullptr;
    GradientButton *m_saveButton = nullptr;
    GradientButton *m_resetButton = nullptr;
    ServerInfo m_current;
    QString m_serverId;
    QString m_currentVersionType;
    QJsonArray m_types;
    QHash<QString, QJsonObject> m_versionMeta;
    bool m_busy = false;
};

} // namespace mcsm
