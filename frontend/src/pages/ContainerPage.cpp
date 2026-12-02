#include "pages/ContainerPage.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>

#include "app/AppContext.h"
#include "widgets/DestructiveConfirmDialog.h"

namespace mcsm {

ContainerPage::ContainerPage(QWidget *parent)
    : PageBase(QStringLiteral("容器"),
               QStringLiteral("实验性：调整已有容器的资源、运行环境与启动脚本"),
               parent)
{
    auto *toolbar = new QWidget(this);
    auto *toolbarLayout = new QHBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(0, 0, 0, 0);
    toolbarLayout->setSpacing(10);
    m_selector = new ServerSelector(toolbar);
    toolbarLayout->addWidget(m_selector);
    setHeaderTrailing(toolbar);

    auto *columns = new QHBoxLayout();
    columns->setSpacing(16);
    columns->addWidget(buildRiskCard(), 2);
    columns->addWidget(buildEditorCard(), 5);
    body()->addLayout(columns, 1);

    connect(m_selector, &ServerSelector::serverChanged, this, [this](const QString &id) {
        if (id.isEmpty())
            return;
        AppContext::instance()->setSelectedServerId(id);
        loadServer(id, true);
    });
    connect(m_saveButton, &QPushButton::clicked, this, &ContainerPage::requestRebuild);
    connect(m_resetButton, &QPushButton::clicked, this, [this]() {
        loadServer(m_selector->currentServerId(), true);
    });
    connect(m_type, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        const QString type = m_type->currentData().toString();
        if (!type.isEmpty() && !m_serverId.isEmpty() && type != m_currentVersionType)
            loadVersions(type, QString());
    });

    const QString selected = AppContext::instance()->selectedServerId();
    if (!selected.isEmpty())
        loadServer(selected);
}

QWidget *ContainerPage::buildRiskCard()
{
    auto *card = new CardFrame(this);
    auto *layout = CardFrame::verticalLayout(card, 18, 12);
    layout->addWidget(makeSectionHeader(QStringLiteral("当前容器"),
                                        QStringLiteral("重建前请确认目标服务器"), nullptr, card));

    m_targetLabel = makeLabel(QStringLiteral("未选择服务器"), QStringLiteral("title"), card);
    m_targetLabel->setWordWrap(true);
    m_runtimeLabel = makeLabel(QStringLiteral("从右上角选择服务器"), QStringLiteral("hint"), card);
    m_runtimeLabel->setWordWrap(true);
    layout->addWidget(m_targetLabel);
    layout->addWidget(m_runtimeLabel);

    auto *danger = new CardFrame(card);
    danger->setVariant(CardFrame::Alt);
    auto *dangerLayout = new QVBoxLayout(danger);
    dangerLayout->setContentsMargins(16, 14, 16, 14);
    dangerLayout->setSpacing(8);
    auto *title = makeLabel(QStringLiteral("重建风险"), QStringLiteral("subtitle"), danger);
    title->setStyleSheet(
        QStringLiteral("color: %1;").arg(ThemeManager::instance()->palette().danger.name()));
    auto *text = makeLabel(
        QStringLiteral("保存后会停止并删除旧容器，再使用新的镜像、JDK、内存和启动参数重建。"
                       "容器内的存档、插件和配置可能出现损坏，且无法回滚。"),
        QStringLiteral("hint"), danger);
    text->setWordWrap(true);
    auto *advice = makeLabel(
        QStringLiteral("建议先使用“容器搬运工”插件导出容器，或至少完成一次可验证的备份。"),
        QStringLiteral("caption"), danger);
    advice->setWordWrap(true);
    dangerLayout->addWidget(title);
    dangerLayout->addWidget(text);
    dangerLayout->addWidget(advice);
    layout->addWidget(danger);
    layout->addStretch(1);
    return card;
}

QWidget *ContainerPage::buildEditorCard()
{
    auto *card = new CardFrame(this);
    auto *layout = CardFrame::verticalLayout(card, 20, 14);
    layout->addWidget(makeSectionHeader(QStringLiteral("容器参数"),
                                        QStringLiteral("运行环境由官方版本列表和服务端元数据确定"),
                                        nullptr, card));

    layout->addWidget(makeLabel(QStringLiteral("通用"), QStringLiteral("subtitle"), card));
    auto *generalForm = new QFormLayout();
    generalForm->setHorizontalSpacing(18);
    generalForm->setVerticalSpacing(14);
    generalForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    m_memory = new QComboBox(card);
    m_memory->setEditable(true);
    m_memory->addItems({QStringLiteral("1G"), QStringLiteral("2G"), QStringLiteral("4G"),
                        QStringLiteral("6G"), QStringLiteral("8G"), QStringLiteral("12G"),
                        QStringLiteral("16G")});
    generalForm->addRow(QStringLiteral("JVM 堆内存"), m_memory);

    m_memoryLimit = new QLineEdit(card);
    m_memoryLimit->setPlaceholderText(QStringLiteral("留空时跟随 JVM 堆内存，例如 6G"));
    generalForm->addRow(QStringLiteral("容器内存上限"), m_memoryLimit);
    layout->addLayout(generalForm);

    layout->addWidget(makeLabel(QStringLiteral("运行环境"), QStringLiteral("subtitle"), card));
    auto *runtimeForm = new QFormLayout();
    runtimeForm->setHorizontalSpacing(18);
    runtimeForm->setVerticalSpacing(14);
    runtimeForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    m_type = new QComboBox(card);
    m_type->setEditable(false);
    runtimeForm->addRow(QStringLiteral("服务端内核"), m_type);
    m_version = new QComboBox(card);
    m_version->setEditable(false);
    runtimeForm->addRow(QStringLiteral("Minecraft 版本"), m_version);
    m_java = new QComboBox(card);
    m_java->setEditable(false);
    runtimeForm->addRow(QStringLiteral("JDK 版本"), m_java);
    m_imagePreview = makeLabel(QString(), QStringLiteral("hint"), card);
    m_imagePreview->setTextInteractionFlags(Qt::TextSelectableByMouse);
    runtimeForm->addRow(QStringLiteral("容器镜像"), m_imagePreview);
    m_sourceHint = makeLabel(
        QStringLiteral("选择服务端和游戏版本后会显示官方推荐 JDK；也可从官方 JDK 列表单独选择。"),
        QStringLiteral("hint"), card);
    m_sourceHint->setWordWrap(true);
    runtimeForm->addRow(QString(), m_sourceHint);
    layout->addLayout(runtimeForm);

    m_advancedToggle = new QToolButton(card);
    m_advancedToggle->setCheckable(true);
    m_advancedToggle->setChecked(false);
    m_advancedToggle->setText(QStringLiteral("▸  高级选项"));
    m_advancedToggle->setCursor(Qt::PointingHandCursor);
    m_advancedToggle->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    const Palette palette = ThemeManager::instance()->palette();
    m_advancedToggle->setStyleSheet(
        QStringLiteral("QToolButton { text-align: left; padding: 10px 12px; "
                       "border: 1px solid %1; border-radius: 8px; "
                       "background: %2; color: %3; font-weight: 600; }")
            .arg(palette.border.name(), palette.surfaceAlt.name(), palette.text.name()));
    layout->addWidget(m_advancedToggle);

    m_advancedPanel = new QWidget(card);
    auto *advancedLayout = new QVBoxLayout(m_advancedPanel);
    advancedLayout->setContentsMargins(0, 2, 0, 0);
    advancedLayout->setSpacing(10);
    auto *warning = makeLabel(
        QStringLiteral("除非你知道你在做什么，否则请不要填写此处。"),
        QStringLiteral("hint"), m_advancedPanel);
    warning->setWordWrap(true);
    warning->setStyleSheet(
        QStringLiteral("color: %1; background: %2; border: 1px solid %1; "
                       "border-radius: 7px; padding: 9px 11px; font-weight: 600;")
            .arg(palette.danger.name(),
                 palette.dark ? QStringLiteral("rgba(255, 92, 112, 0.10)")
                              : QStringLiteral("rgba(211, 47, 67, 0.08)")));
    auto *advancedForm = new QFormLayout();
    advancedForm->setHorizontalSpacing(18);
    advancedForm->setVerticalSpacing(14);
    advancedForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_javaOptions = new QLineEdit(card);
    m_javaOptions->setPlaceholderText(
        QStringLiteral("追加到 JAVA_OPTS，例如 -XX:+UseG1GC -Dfoo=bar"));
    advancedForm->addRow(QStringLiteral("JVM 启动参数"), m_javaOptions);

    m_startScriptExtra = new QPlainTextEdit(m_advancedPanel);
    m_startScriptExtra->setPlaceholderText(
        QStringLiteral("可选：填写在 exec java 前执行的脚本，例如 mkdir -p plugins/update"));
    m_startScriptExtra->setFixedHeight(82);
    advancedForm->addRow(QStringLiteral("启动脚本附加命令"), m_startScriptExtra);
    advancedLayout->addWidget(warning);
    advancedLayout->addLayout(advancedForm);
    advancedLayout->addWidget(makeLabel(
        QStringLiteral("JVM 参数会写入 JAVA_OPTS；附加命令会插入重建后的 /data/start.sh，"
                       "并在 exec java 前执行。参数错误可能导致服务器无法启动。"),
        QStringLiteral("caption"), m_advancedPanel));
    m_advancedPanel->hide();
    layout->addWidget(m_advancedPanel);

    connect(m_advancedToggle, &QToolButton::toggled, this, [this](bool expanded) {
        m_advancedToggle->setText(expanded ? QStringLiteral("▾  高级选项")
                                           : QStringLiteral("▸  高级选项"));
        m_advancedPanel->setVisible(expanded);
    });
    connect(m_java, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { updateRuntimePreview(); });
    connect(m_version, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        const QString version = m_version->currentData().toString();
        const QJsonObject meta = m_versionMeta.value(version);
        if (meta.isEmpty()) {
            m_sourceHint->setText(QStringLiteral("请选择 Minecraft 版本。"));
            return;
        }
        const QString javaLabel =
            meta.value(QStringLiteral("javaLabel")).toString();
        m_sourceHint->setText(
            javaLabel.isEmpty()
                ? QStringLiteral("已选择 Minecraft %1。").arg(version)
                : QStringLiteral("Minecraft %1 官方推荐 %2；下方 JDK 可单独调整。")
                      .arg(version, javaLabel));
        const int javaMajor = meta.value(QStringLiteral("javaMajor")).toInt();
        if (javaMajor > 0)
            ensureJavaMajor(javaMajor);
        updateRuntimePreview();
    });
    layout->addStretch(1);

    auto *footer = new QWidget(card);
    auto *footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(0, 0, 0, 0);
    footerLayout->setSpacing(10);
    m_statusLabel =
        makeLabel(QStringLiteral("选择服务器后可修改容器参数"), QStringLiteral("hint"), footer);
    m_statusLabel->setWordWrap(true);
    m_resetButton = new GradientButton(QStringLiteral("还原未保存的修改"), footer);
    m_resetButton->setStyle(GradientButton::Outline);
    m_resetButton->setCompact(true);
    m_saveButton = new GradientButton(QStringLiteral("验证并重建容器"), footer);
    m_saveButton->setStyle(GradientButton::Danger);
    m_saveButton->setCompact(true);
    m_saveButton->setEnabled(false);
    footerLayout->addWidget(m_statusLabel, 1);
    footerLayout->addWidget(m_resetButton);
    footerLayout->addWidget(m_saveButton);
    layout->addWidget(footer);
    return card;
}

void ContainerPage::onActivated()
{
    const QString id = AppContext::instance()->selectedServerId();
    if (id.isEmpty())
        return;
    m_selector->selectServer(id);
    if (id != m_serverId)
        loadServer(id);
}

void ContainerPage::onServerSelectionChanged(const QString &serverId)
{
    if (serverId.isEmpty())
        return;
    m_selector->selectServer(serverId);
    if (serverId != m_serverId)
        loadServer(serverId);
}

void ContainerPage::loadServer(const QString &serverId, bool force)
{
    if (serverId.isEmpty() || m_busy)
        return;
    if (!force && serverId == m_serverId && !m_current.id.isEmpty())
        return;
    m_serverId = serverId;
    setBusy(true);
    setStatus(QStringLiteral("正在读取容器参数…"));
    AppContext::instance()->backend()->request(
        {QStringLiteral("server"), QStringLiteral("get"), QStringLiteral("--id"), serverId}, this,
        [this, serverId](const Reply &reply) {
            setBusy(false);
            if (m_serverId != serverId)
                return;
            if (!reply.ok) {
                setStatus(QStringLiteral("读取容器参数失败：%1").arg(reply.errorText()), true);
                return;
            }
            ServerInfo info = ServerInfo::fromJson(reply.data);
            if (info.id.isEmpty())
                info.id = serverId;
            applyServer(info);
        });
}

void ContainerPage::applyServer(const ServerInfo &info)
{
    m_current = info;
    m_serverId = info.id;
    m_targetLabel->setText(info.name.isEmpty() ? info.id : info.name);
    const bool host = info.runtime.compare(QLatin1String("host")) == 0;
    m_runtimeLabel->setText(
        host ? QStringLiteral("该服务器使用宿主机运行模式，不支持在此重建容器。")
             : QStringLiteral("容器 mcsm-%1 · 当前状态：%2").arg(info.id, info.statusText()));
    const QString memory = info.memory.trimmed().isEmpty() ? QStringLiteral("4G") : info.memory;
    if (m_memory->findText(memory, Qt::MatchFixedString) < 0)
        m_memory->addItem(memory);
    m_memory->setCurrentText(memory);
    m_memoryLimit->setText(info.memoryLimit);
    {
        const QSignalBlocker typeBlocker(m_type);
        m_type->clear();
        const QString type = info.type.trimmed();
        if (!type.isEmpty()) {
            int index = m_type->findData(type);
            if (index < 0) {
                m_type->addItem(type, type);
                index = m_type->count() - 1;
            }
            m_type->setCurrentIndex(index);
        }
    }
    {
        const QSignalBlocker versionBlocker(m_version);
        m_version->clear();
        if (!info.mcVersion.isEmpty())
            m_version->addItem(info.mcVersion, info.mcVersion);
    }
    {
        const QSignalBlocker javaBlocker(m_java);
        m_java->clear();
        if (info.javaMajor > 0)
            ensureJavaMajor(info.javaMajor);
    }
    m_javaOptions->setText(info.extraJavaOptions);
    m_startScriptExtra->setPlainText(info.startScriptExtra);
    m_currentVersionType = info.type;
    m_versionMeta.clear();
    updateRuntimePreview();
    loadServerTypes(info.type);
    loadVersions(info.type, info.mcVersion);
    loadJavaReleases(info.javaMajor);
    setEditorEnabled(!host);
    m_saveButton->setEnabled(!host && !m_busy);
    m_resetButton->setEnabled(!host && !m_busy);
    if (host)
        setStatus(QStringLiteral("宿主机模式不支持容器重建。"), true);
    else
        setStatus(QStringLiteral("修改参数后需要验证 8 位后端确认码才能重建。"));
}

void ContainerPage::loadServerTypes(const QString &currentType)
{
    const QString serverId = m_serverId;
    AppContext::instance()->backend()->request(
        {QStringLiteral("types")}, this,
        [this, serverId, currentType](const Reply &reply) {
            // Do not overwrite a newer user selection when the startup catalog
            // request finishes after they changed the server type.
            if (m_serverId != serverId || m_currentVersionType != currentType)
                return;
            const QSignalBlocker blocker(m_type);
            m_type->clear();
            if (reply.ok) {
                m_types = reply.data.value(QStringLiteral("types")).toArray();
                for (const QJsonValue &value : m_types) {
                    const QJsonObject type = value.toObject();
                    const QString id = type.value(QStringLiteral("id")).toString();
                    if (!id.isEmpty()) {
                        m_type->addItem(type.value(QStringLiteral("label")).toString(), id);
                        m_type->setItemData(m_type->count() - 1,
                                            type.value(QStringLiteral("description")).toString(),
                                            Qt::ToolTipRole);
                    }
                }
            } else {
                m_types = QJsonArray();
            }
            const QString wanted = currentType.isEmpty()
                ? (m_current.id.isEmpty() ? QString() : m_current.type)
                : currentType;
            int index = wanted.isEmpty() ? -1 : m_type->findData(wanted);
            if (index < 0 && !wanted.isEmpty()) {
                m_type->addItem(wanted, wanted);
                index = m_type->count() - 1;
            }
            if (index >= 0)
                m_type->setCurrentIndex(index);
            else if (m_type->count() > 0)
                m_type->setCurrentIndex(0);
            if (!reply.ok) {
                m_type->setToolTip(
                    QStringLiteral("无法加载服务端类型，已保留当前配置：%1")
                        .arg(reply.errorText()));
            } else {
                m_type->setToolTip(QString());
            }
        });
}

void ContainerPage::loadVersions(const QString &type, const QString &currentVersion)
{
    if (type.isEmpty() || m_serverId.isEmpty())
        return;
    const QString serverId = m_serverId;
    m_currentVersionType = type;
    m_versionMeta.clear();
    {
        const QSignalBlocker blocker(m_version);
        m_version->clear();
        m_version->addItem(QStringLiteral("正在从官方接口加载版本…"), QString());
    }
    m_sourceHint->setText(QStringLiteral("正在获取 %1 的官方版本列表…").arg(type));
    AppContext::instance()->backend()->request(
        {QStringLiteral("versions"), QStringLiteral("--type"), type}, this,
        [this, serverId, type, currentVersion](const Reply &reply) {
            if (m_serverId != serverId || m_currentVersionType != type)
                return;
            const QSignalBlocker blocker(m_version);
            m_version->clear();
            if (reply.ok) {
                const QJsonArray versions =
                    reply.data.value(QStringLiteral("versions")).toArray();
                for (const QJsonValue &value : versions) {
                    const QJsonObject version = value.toObject();
                    const QString id = version.value(QStringLiteral("id")).toString();
                    if (id.isEmpty())
                        continue;
                    m_version->addItem(id, id);
                    m_versionMeta.insert(id, version);
                }
            }
            int index = currentVersion.isEmpty() ? -1 : m_version->findData(currentVersion);
            if (index < 0 && !currentVersion.isEmpty()) {
                m_version->addItem(currentVersion, currentVersion);
                index = m_version->count() - 1;
            }
            if (index >= 0)
                m_version->setCurrentIndex(index);
            else if (m_version->count() > 0)
                m_version->setCurrentIndex(0);
            if (!reply.ok) {
                m_version->setToolTip(
                    QStringLiteral("无法加载官方版本列表，已保留当前版本：%1")
                        .arg(reply.errorText()));
                m_sourceHint->setText(
                    QStringLiteral("无法加载 Minecraft 版本列表：%1").arg(reply.errorText()));
            } else {
                m_version->setToolTip(QString());
                const QString selected = m_version->currentData().toString();
                const QJsonObject meta = m_versionMeta.value(selected);
                if (!meta.isEmpty() && currentVersion.isEmpty()) {
                    const int javaMajor = meta.value(QStringLiteral("javaMajor")).toInt();
                    if (javaMajor > 0)
                        ensureJavaMajor(javaMajor);
                }
                m_sourceHint->setText(
                    meta.isEmpty()
                        ? QStringLiteral("已选择 Minecraft %1。").arg(selected)
                        : QStringLiteral("Minecraft %1 官方推荐 %2；下方 JDK 可单独调整。")
                              .arg(selected,
                                   meta.value(QStringLiteral("javaLabel")).toString()));
            }
            updateRuntimePreview();
        });
}

void ContainerPage::ensureJavaMajor(int major)
{
    if (!m_java || major <= 0)
        return;
    int index = m_java->findData(major);
    if (index < 0) {
        m_java->addItem(QStringLiteral("JDK %1 · 当前配置").arg(major), major);
        index = m_java->count() - 1;
    }
    m_java->setCurrentIndex(index);
}

void ContainerPage::loadJavaReleases(int currentMajor)
{
    const QString serverId = m_serverId;
    {
        const QSignalBlocker blocker(m_java);
        m_java->clear();
        m_java->addItem(QStringLiteral("正在从 Adoptium 加载 JDK…"), 0);
    }
    m_java->setToolTip(QStringLiteral("正在从 Adoptium 获取官方 JDK 版本列表…"));
    AppContext::instance()->backend()->request(
        {QStringLiteral("java"), QStringLiteral("--action"), QStringLiteral("releases")}, this,
        [this, serverId, currentMajor](const Reply &reply) {
            if (m_serverId != serverId)
                return;
            const int selectedBeforeRefresh = m_java->currentData().toInt();
            const QSignalBlocker blocker(m_java);
            m_java->clear();
            if (reply.ok) {
                const QJsonArray releases =
                    reply.data.value(QStringLiteral("releases")).toArray();
                for (const QJsonValue &value : releases) {
                    const QJsonObject release = value.toObject();
                    const int major = release.value(QStringLiteral("major")).toInt();
                    if (major <= 0 || m_java->findData(major) >= 0)
                        continue;
                    const QString label = QStringLiteral("JDK %1%2")
                                              .arg(major)
                                              .arg(release.value(QStringLiteral("lts")).toBool()
                                                       ? QStringLiteral(" · LTS")
                                                       : QString());
                    m_java->addItem(label, major);
                    m_java->setItemData(m_java->count() - 1,
                                        release.value(QStringLiteral("image")).toString(),
                                        Qt::ToolTipRole);
                    m_java->setItemData(m_java->count() - 1,
                                        release.value(QStringLiteral("lts")).toBool(),
                                        Qt::UserRole + 1);
                }
            } else {
                ensureJavaMajor(currentMajor);
            }

            const QString selectedVersion = m_version->currentData().toString();
            const int recommendedMajor =
                m_versionMeta.value(selectedVersion).value(QStringLiteral("javaMajor")).toInt();
            int wantedMajor = selectedBeforeRefresh > 0 ? selectedBeforeRefresh : currentMajor;
            int index = wantedMajor > 0 ? m_java->findData(wantedMajor) : -1;
            if (index < 0 && recommendedMajor > 0)
                index = m_java->findData(recommendedMajor);
            if (index < 0 && reply.ok) {
                for (int i = 0; i < m_java->count(); ++i) {
                    if (m_java->itemData(i, Qt::UserRole + 1).toBool()) {
                        index = i;
                        break;
                    }
                }
            }
            if (index < 0 && m_java->count() > 0)
                index = 0;
            if (index >= 0) {
                m_java->setCurrentIndex(index);
            } else if (currentMajor > 0) {
                ensureJavaMajor(currentMajor);
            }

            if (reply.ok) {
                QString tooltip = QStringLiteral("来源：%1。列表会自动包含官方新增版本。")
                                      .arg(reply.data.value(QStringLiteral("source")).toString());
                if (currentMajor > 0 && m_java->findData(currentMajor) < 0) {
                    tooltip = QStringLiteral(
                                  "原配置 JDK %1 不在 Adoptium 官方可用列表中，"
                                  "已选择可用版本；请确认后再重建。")
                                  .arg(currentMajor);
                }
                m_java->setToolTip(tooltip);
            } else {
                m_java->setToolTip(
                    QStringLiteral("官方 JDK 列表加载失败，仅保留当前配置：%1")
                        .arg(reply.errorText()));
            }
            updateRuntimePreview();
        });
}

void ContainerPage::updateRuntimePreview()
{
    if (!m_imagePreview || !m_java)
        return;
    const int major = m_java->currentData().toInt();
    if (major <= 0) {
        m_imagePreview->setText(QStringLiteral("请选择 JDK 版本"));
        return;
    }
    const int imageMajor = major == 16 ? 17 : major;
    m_imagePreview->setText(QStringLiteral("eclipse-temurin:%1-jre").arg(imageMajor));
    m_imagePreview->setToolTip(
        QStringLiteral("重建前会拉取该镜像；成功后清理不再被其他服务器使用的旧 JDK 镜像。"));
}

void ContainerPage::setEditorEnabled(bool enabled)
{
    for (QWidget *widget : {static_cast<QWidget *>(m_memory),
                            static_cast<QWidget *>(m_memoryLimit),
                            static_cast<QWidget *>(m_type),
                            static_cast<QWidget *>(m_version),
                            static_cast<QWidget *>(m_java),
                            static_cast<QWidget *>(m_advancedToggle),
                            static_cast<QWidget *>(m_advancedPanel),
                            static_cast<QWidget *>(m_javaOptions),
                            static_cast<QWidget *>(m_startScriptExtra)}) {
        if (widget)
            widget->setEnabled(enabled);
    }
}

void ContainerPage::requestRebuild()
{
    if (m_busy)
        return;
    const QString id = m_serverId.trimmed();
    if (id.isEmpty()) {
        setStatus(QStringLiteral("请先选择服务器。"), true);
        return;
    }
    if (m_current.runtime.compare(QLatin1String("host")) == 0) {
        setStatus(QStringLiteral("宿主机模式不支持容器重建。"), true);
        return;
    }

    const QString memory = m_memory->currentText().trimmed();
    const QString type = m_type->currentData().toString().trimmed();
    const QString version = m_version->currentData().toString().trimmed();
    const int javaMajor = m_java->currentData().toInt();
    if (memory.isEmpty() || type.isEmpty() || version.isEmpty() || javaMajor <= 0) {
        setStatus(QStringLiteral("请先选择有效的主内存、服务端、Minecraft 版本和 JDK。"), true);
        return;
    }

    const QString description = QStringLiteral(
        "此操作将重建容器，可能会导致：存档损坏、插件损坏等问题，且无法回滚。"
        "建议使用容器搬运工插件导出容器后再进行操作。");
    DestructiveConfirmDialog dialog(
        QStringLiteral("container.rebuild"), id, QStringLiteral("重建容器"), description,
        QStringLiteral("我已了解风险，并确认已导出或备份容器数据"), false, true, this);
    dialog.setWarningTitle(QStringLiteral("重建后无法回滚"));
    dialog.setConfirmText(QStringLiteral("验证并重建"));
    if (dialog.exec() != QDialog::Accepted)
        return;

    setBusy(true);
    setStatus(QStringLiteral("验证通过，正在重建容器；拉取镜像和启动可能需要数分钟…"));
    QStringList args = {
        QStringLiteral("server"),        QStringLiteral("update"),
        QStringLiteral("--id"),          id,
        QStringLiteral("--memory"),      memory,
        QStringLiteral("--memory-limit"), m_memoryLimit->text().trimmed(),
        QStringLiteral("--java"),        QString::number(javaMajor),
        QStringLiteral("--java-options"), m_javaOptions->text().trimmed(),
        QStringLiteral("--start-script"), m_startScriptExtra->toPlainText().trimmed(),
        QStringLiteral("--recreate"),    QStringLiteral("true"),
        QStringLiteral("--confirm-token"), dialog.confirmationToken(),
        QStringLiteral("--confirm-code"),  dialog.confirmationCode(),
    };
    if (type != m_current.type || version != m_current.mcVersion) {
        args << QStringLiteral("--type") << type << QStringLiteral("--mc-version") << version;
    }
    AppContext::instance()->backend()->request(
        args, this,
        [this, id](const Reply &reply) {
            setBusy(false);
            if (!reply.ok) {
                setStatus(QStringLiteral("重建失败：%1").arg(reply.errorText()), true);
                AppContext::instance()->notify(QStringLiteral("容器重建失败"),
                                               QStringLiteral("error"));
                return;
            }
            const bool started = reply.data.value(QStringLiteral("started")).toBool();
            QString status = started
                ? QStringLiteral("容器已重建并重新启动。")
                : QStringLiteral("容器已重建；服务器保持停止，下次启动时使用新容器。");
            if (reply.data.value(QStringLiteral("oldImageRemoved")).toBool())
                status += QStringLiteral(" 旧 JDK 镜像已清理。");
            else if (reply.data.value(QStringLiteral("oldImageShared")).toBool())
                status += QStringLiteral(" 旧 JDK 镜像仍被其他服务器使用，已保留。");
            else if (reply.data.value(QStringLiteral("oldImageCleanupError")).toString().size())
                status += QStringLiteral(" 旧 JDK 镜像清理失败（不影响新容器）。");
            setStatus(status);
            AppContext::instance()->notify(QStringLiteral("容器已重建"), QStringLiteral("success"));
            AppContext::instance()->refreshServers([this, id](bool, const QString &) {
                if (m_serverId == id)
                    loadServer(id, true);
            });
        },
        nullptr, 600000);
}

void ContainerPage::setBusy(bool busy)
{
    m_busy = busy;
    m_selector->setEnabled(!busy);
    const bool host = m_current.runtime.compare(QLatin1String("host")) == 0;
    setEditorEnabled(!busy && !host && !m_serverId.isEmpty());
    m_saveButton->setEnabled(!busy && m_current.runtime.compare(QLatin1String("host")) != 0
                             && !m_serverId.isEmpty());
    m_resetButton->setEnabled(!busy && m_current.runtime.compare(QLatin1String("host")) != 0);
}

void ContainerPage::setStatus(const QString &text, bool error)
{
    if (!m_statusLabel)
        return;
    m_statusLabel->setText(text);
    m_statusLabel->setStyleSheet(
        error ? QStringLiteral("color: %1;")
                    .arg(ThemeManager::instance()->palette().danger.name())
              : QString());
}

} // namespace mcsm
