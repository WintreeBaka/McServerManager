#pragma once

#include "model/ServerTypes.h"
#include "widgets/Common.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QSpinBox;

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
    void requestRebuild();
    void setBusy(bool busy);
    void setStatus(const QString &text, bool error = false);

    ServerSelector *m_selector = nullptr;
    QLabel *m_targetLabel = nullptr;
    QLabel *m_runtimeLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    QComboBox *m_memory = nullptr;
    QLineEdit *m_memoryLimit = nullptr;
    QSpinBox *m_java = nullptr;
    QLineEdit *m_image = nullptr;
    QLineEdit *m_javaOptions = nullptr;
    QPlainTextEdit *m_startScriptExtra = nullptr;
    GradientButton *m_saveButton = nullptr;
    GradientButton *m_resetButton = nullptr;
    ServerInfo m_current;
    QString m_serverId;
    bool m_busy = false;
};

} // namespace mcsm
