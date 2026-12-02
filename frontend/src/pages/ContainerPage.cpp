#include "pages/ContainerPage.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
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
                                        QStringLiteral("保存时通过后端一次性确认码验证"), nullptr, card));

    auto *form = new QFormLayout();
    form->setHorizontalSpacing(18);
    form->setVerticalSpacing(14);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    m_memory = new QComboBox(card);
    m_memory->setEditable(true);
    m_memory->addItems({QStringLiteral("1G"), QStringLiteral("2G"), QStringLiteral("4G"),
                        QStringLiteral("6G"), QStringLiteral("8G"), QStringLiteral("12G"),
                        QStringLiteral("16G")});
    form->addRow(QStringLiteral("JVM 堆内存"), m_memory);

    m_memoryLimit = new QLineEdit(card);
    m_memoryLimit->setPlaceholderText(QStringLiteral("留空时跟随 JVM 堆内存，例如 6G"));
    form->addRow(QStringLiteral("容器内存上限"), m_memoryLimit);

    m_java = new QSpinBox(card);
    m_java->setRange(8, 99);
    m_java->setSuffix(QStringLiteral(" (Java)"));
    form->addRow(QStringLiteral("JDK 版本"), m_java);

    m_image = new QLineEdit(card);
    m_image->setPlaceholderText(QStringLiteral("例如 eclipse-temurin:21-jre"));
    form->addRow(QStringLiteral("服务端镜像 / 内核"), m_image);

    m_javaOptions = new QLineEdit(card);
    m_javaOptions->setPlaceholderText(
        QStringLiteral("追加到 JAVA_OPTS，例如 -XX:+UseG1GC -Dfoo=bar"));
    form->addRow(QStringLiteral("启动参数（JAVA_OPTS）"), m_javaOptions);

    m_startScriptExtra = new QPlainTextEdit(card);
    m_startScriptExtra->setPlaceholderText(
        QStringLiteral("可选：填写在 exec java 前执行的脚本，例如 mkdir -p plugins/update"));
    m_startScriptExtra->setFixedHeight(82);
    form->addRow(QStringLiteral("启动脚本附加命令"), m_startScriptExtra);
    layout->addLayout(form);

    auto *note = makeLabel(
        QStringLiteral("JVM 参数写入 JAVA_OPTS；附加命令会写入重建后的 /data/start.sh。"
                       "自定义镜像必须提供 java 命令，并兼容该脚本。"),
        QStringLiteral("hint"), card);
    note->setWordWrap(true);
    layout->addWidget(note);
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
    m_java->setValue(qBound(8, info.javaMajor, 99));
    m_image->setText(info.image);
    m_javaOptions->setText(info.extraJavaOptions);
    m_startScriptExtra->setPlainText(info.startScriptExtra);

    for (QWidget *widget : {static_cast<QWidget *>(m_memory),     static_cast<QWidget *>(m_memoryLimit),
                            static_cast<QWidget *>(m_java),       static_cast<QWidget *>(m_image),
                            static_cast<QWidget *>(m_javaOptions),
                            static_cast<QWidget *>(m_startScriptExtra),
                            static_cast<QWidget *>(m_resetButton)}) {
        widget->setEnabled(!host);
    }
    m_saveButton->setEnabled(!host);
    if (host)
        setStatus(QStringLiteral("宿主机模式不支持容器重建。"), true);
    else
        setStatus(QStringLiteral("修改参数后需要验证 8 位后端确认码才能重建。"));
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
    const QString image = m_image->text().trimmed();
    if (memory.isEmpty() || image.isEmpty()) {
        setStatus(QStringLiteral("JVM 堆内存和服务端镜像不能为空。"), true);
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
    const QStringList args = {
        QStringLiteral("server"),        QStringLiteral("update"),
        QStringLiteral("--id"),          id,
        QStringLiteral("--memory"),      memory,
        QStringLiteral("--memory-limit"), m_memoryLimit->text().trimmed(),
        QStringLiteral("--image"),       image,
        QStringLiteral("--java"),        QString::number(m_java->value()),
        QStringLiteral("--java-options"), m_javaOptions->text().trimmed(),
        QStringLiteral("--start-script"), m_startScriptExtra->toPlainText().trimmed(),
        QStringLiteral("--recreate"),    QStringLiteral("true"),
        QStringLiteral("--confirm-token"), dialog.confirmationToken(),
        QStringLiteral("--confirm-code"),  dialog.confirmationCode(),
    };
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
            setStatus(started ? QStringLiteral("容器已重建并重新启动。")
                              : QStringLiteral("容器已重建；服务器保持停止，下次启动时使用新容器。"));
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
