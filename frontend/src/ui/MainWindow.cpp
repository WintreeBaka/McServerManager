#include "ui/MainWindow.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QShortcut>
#include <QVBoxLayout>

#include "app/AppContext.h"
#include "pages/BackupPage.h"
#include "pages/ConfigPage.h"
#include "pages/ConsolePage.h"
#include "pages/ContainerPage.h"
#include "pages/CreateServerDialog.h"
#include "pages/DashboardPage.h"
#include "pages/PluginPage.h"
#include "pages/PluginPageView.h"
#include "pages/ServersPage.h"
#include "pages/SettingsPage.h"
#include "plugin/PluginHost.h"
#include "ui/FramelessHelper.h"
#include "ui/Sidebar.h"
#include "ui/TitleBar.h"
#include "ui/ToastHost.h"
#include "widgets/AnimatedStack.h"
#include "widgets/Common.h"

namespace mcsm {
namespace {

enum PageIndex {
    Dashboard = 0,
    Servers,
    Console,
    Config,
    Backup,
    Plugin,
    Settings,
    Container,
    PageCount
};

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("我的世界服务器管理器"));
    resize(1360, 860);
    setMinimumSize(1080, 700);
    FramelessHelper::attach(this, 6);
    buildUi();

    AppContext *context = AppContext::instance();
    connect(context, &AppContext::notify, this, [this](const QString &message, const QString &level) {
        m_toasts->push(message, level);
    });
    connect(context, &AppContext::backendAvailabilityChanged, this, [this](bool available) {
        m_titleBar->setBackendState(available, available ? QStringLiteral("mcsm-cli 已就绪")
                                                        : QStringLiteral("未找到 mcsm-cli"));
        updateStatusStrip();
    });
    connect(context, &AppContext::selectionChanged, this, [this](const QString &) {
        updateStatusStrip();
    });
    connect(context->servers(), &ServerModel::changed, this, &MainWindow::updateStatusStrip);
    connect(context, &AppContext::environmentChanged, this, [this](const QJsonObject &doctor) {
        const QJsonObject docker = doctor.value(QStringLiteral("docker")).toObject();
        const bool running = docker.value(QStringLiteral("daemonRunning")).toBool();
        m_titleBar->setDockerState(running ? QStringLiteral("running") : QStringLiteral("stopped"),
                                   docker.value(QStringLiteral("error")).toString());
    });
    connect(context, &AppContext::themeChanged, this, [this]() {
        // the title bar bakes palette colours into inline stylesheets, so it has to be
        // repainted explicitly; the role-based widgets are handled by the app style sheet
        m_titleBar->applyTheme();
        invalidateBackground();
        update();
    });

    m_titleBar->setBackendState(context->backend()->isConfigured(), context->backend()->executable());
    m_titleBar->setThemeIsDark(ThemeManager::instance()->isDark());
    updateStatusStrip();
    refreshEnvironment();
    m_dashboard->onActivated();
}

void MainWindow::buildUi()
{
    auto *central = new QWidget(this);
    auto *rootLayout = new QVBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    m_titleBar = new TitleBar(this);
    rootLayout->addWidget(m_titleBar);

    auto *content = new QWidget(central);
    auto *contentLayout = new QHBoxLayout(content);
    contentLayout->setContentsMargins(12, 10, 16, 8);
    contentLayout->setSpacing(14);

    // main menu stays on the left; the settings page is reached from the gear
    // button in the title bar, so it is not part of this list
    m_sidebar = new Sidebar(content);
    m_sidebar->addItem(QStringLiteral("▤"), QStringLiteral("总览"), QStringLiteral("服务器与环境概览"));
    m_sidebar->addItem(QStringLiteral("▣"), QStringLiteral("服务器"), QStringLiteral("服务器列表与详情"));
    m_sidebar->addItem(QStringLiteral("▶"), QStringLiteral("控制台"), QStringLiteral("实时日志与指令"));
    m_sidebar->addItem(QStringLiteral("✎"), QStringLiteral("配置文件"), QStringLiteral("快捷 / 专家配置"));
    m_sidebar->addItem(QStringLiteral("▥"), QStringLiteral("备份"), QStringLiteral("定时备份与回滚"));
    // “服务器插件” = Bukkit/Paper plugins installed into one server; the manager
    // extensions live in 设置 → 插件扩展, so the two must not share a label
    m_sidebar->addItem(QStringLiteral("✦"), QStringLiteral("服务器插件"),
                       QStringLiteral("为选中的服务器安装 / 管理 Bukkit、Paper 插件"));
    m_stack = new AnimatedStack(content);
    m_dashboard = new DashboardPage(m_stack);
    m_servers = new ServersPage(m_stack);
    m_console = new ConsolePage(m_stack);
    m_config = new ConfigPage(m_stack);
    m_backup = new BackupPage(m_stack);
    m_plugin = new PluginPage(m_stack);
    m_settings = new SettingsPage(m_stack);
    m_container = new ContainerPage(m_stack);
    m_stack->addPage(m_dashboard);
    m_stack->addPage(m_servers);
    m_stack->addPage(m_console);
    m_stack->addPage(m_config);
    m_stack->addPage(m_backup);
    m_stack->addPage(m_plugin);
    m_stack->addPage(m_settings);
    m_stack->addPage(m_container);
    m_stack->setDuration(300);

    contentLayout->addWidget(m_sidebar);
    contentLayout->addWidget(m_stack, 1);
    rootLayout->addWidget(content, 1);

    auto *statusStrip = new QWidget(central);
    statusStrip->setFixedHeight(32);
    auto *statusLayout = new QHBoxLayout(statusStrip);
    statusLayout->setContentsMargins(22, 0, 22, 4);
    statusLayout->setSpacing(16);
    m_statusLabel = makeLabel(QStringLiteral("就绪"), QStringLiteral("hint"), statusStrip);
    m_selectionLabel = makeLabel(QStringLiteral("未选择服务器"), QStringLiteral("hint"), statusStrip);
    statusLayout->addWidget(m_statusLabel, 1);
    statusLayout->addWidget(m_selectionLabel);
    rootLayout->addWidget(statusStrip);

    setCentralWidget(central);

    m_toasts = new ToastHost(central);
    m_toasts->raise();

    // The sidebar has a conditional container entry, so visible rows use an
    // explicit mapping to stack page indexes instead of assuming 1:1 order.
    connect(m_sidebar, &Sidebar::itemSelected, this, &MainWindow::selectSidebarItem);

    // Ctrl+1 … Ctrl+7 jump between pages (also used by the automated UI test).
    for (int i = 0; i < PageCount; ++i) {
        auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(i + 1)), this);
        connect(shortcut, &QShortcut::activated, this, [this, i]() { navigateTo(i); });
    }
    connect(m_titleBar, &TitleBar::themeToggleRequested, this, []() {
        ThemeManager::instance()->toggle();
        AppContext::instance()->logActivity(
            QStringLiteral("已切换到%1").arg(ThemeManager::instance()->isDark()
                                                  ? QStringLiteral("暗黑主题")
                                                  : QStringLiteral("亮色主题")),
            QStringLiteral("info"));
    });
    connect(m_titleBar, &TitleBar::settingsRequested, this, [this]() { navigateTo(Settings); });

    connect(m_dashboard, &DashboardPage::createServerRequested, this, &MainWindow::openCreateDialog);
    connect(m_settings, &SettingsPage::backRequested, this, [this]() { navigateTo(Dashboard); });
    connect(m_servers, &ServersPage::createServerRequested, this, &MainWindow::openCreateDialog);
    connect(m_servers, &ServersPage::openConsoleRequested, this, [this](const QString &id) {
        AppContext::instance()->setSelectedServerId(id);
        navigateTo(Console);
    });
    connect(m_servers, &ServersPage::openConfigRequested, this, [this](const QString &id) {
        AppContext::instance()->setSelectedServerId(id);
        navigateTo(Config);
    });
    connect(m_servers, &ServersPage::openBackupRequested, this, [this](const QString &id) {
        AppContext::instance()->setSelectedServerId(id);
        navigateTo(Backup);
    });
    connect(m_servers, &ServersPage::openPluginRequested, this, [this](const QString &id) {
        AppContext::instance()->setSelectedServerId(id);
        navigateTo(Plugin);
    });
    connect(m_servers, &ServersPage::openContainerRequested, this, [this](const QString &id) {
        AppContext::instance()->setSelectedServerId(id);
        navigateTo(Container);
    });
    connect(AppContext::instance(), &AppContext::experimentalChanged, this, [this](bool) {
        rebuildNavigation();
        if (m_stack->currentIndex() == Container
            && !(AppContext::instance()->experimentalEnabled()
                 && AppContext::instance()->containerEditingEnabled()))
            navigateTo(Dashboard);
    });
    connect(AppContext::instance(), &AppContext::containerEditingChanged, this, [this](bool) {
        rebuildNavigation();
        if (m_stack->currentIndex() == Container
            && !AppContext::instance()->containerEditingEnabled())
            navigateTo(Dashboard);
    });

    // ---- plugin contributed pages -------------------------------------------
    PluginHost *plugins = AppContext::instance()->plugins();
    connect(plugins, &PluginHost::pagesReset, this, &MainWindow::removePluginPages);
    connect(plugins, &PluginHost::pageRegistered, this, &MainWindow::addPluginPage);
    connect(plugins, &PluginHost::pageContentChanged, this, &MainWindow::syncPluginPageContent);
    connect(plugins, &PluginHost::pageOpenRequested, this, [this](const QString &pageId) {
        const int index = indexOfPluginPage(pageId);
        if (index >= 0)
            navigateTo(index);
    });
    for (const PluginPageInfo &page : plugins->pages())
        addPluginPage(page.id);

    rebuildNavigation();
}

void MainWindow::navigateTo(int index)
{
    if (index < 0 || index >= m_stack->count() || index == m_stack->currentIndex())
        return;
    if (index == Container
        && !(AppContext::instance()->experimentalEnabled()
             && AppContext::instance()->containerEditingEnabled()))
        return;
    // let the page we are leaving release its resources (log streams, timers)
    if (auto *leaving = qobject_cast<PageBase *>(m_stack->currentWidget()))
        leaving->onDeactivated();
    syncSidebarTo(index);
    // the settings page brings its own left menu, so the main one steps aside
    m_sidebar->setVisible(index != Settings);
    m_stack->setCurrentIndex(index, true, index > m_stack->currentIndex() ? 1 : -1);
    if (auto *page = qobject_cast<PageBase *>(m_stack->page(index)))
        page->onActivated();
    updateStatusStrip();
}

void MainWindow::syncSidebarTo(int pageIndex)
{
    m_sidebar->setCurrentIndex(m_sidebarPages.indexOf(pageIndex));
}

void MainWindow::selectSidebarItem(int sidebarIndex)
{
    if (sidebarIndex < 0 || sidebarIndex >= m_sidebarPages.size())
        return;
    navigateTo(m_sidebarPages.at(sidebarIndex));
}

void MainWindow::rebuildNavigation()
{
    m_sidebar->clearItems();
    m_sidebarPages.clear();

    const auto addPage = [this](int page, const QString &glyph, const QString &label,
                                const QString &tooltip) {
        m_sidebar->addItem(glyph, label, tooltip);
        m_sidebarPages.append(page);
    };
    addPage(Dashboard, QStringLiteral("▤"), QStringLiteral("总览"),
            QStringLiteral("服务器与环境概览"));
    addPage(Servers, QStringLiteral("▣"), QStringLiteral("服务器"),
            QStringLiteral("服务器列表与详情"));
    if (AppContext::instance()->experimentalEnabled()
        && AppContext::instance()->containerEditingEnabled()) {
        addPage(Container, QStringLiteral("◇"), QStringLiteral("容器"),
                QStringLiteral("实验性：修改已有容器并重建"));
    }
    addPage(Console, QStringLiteral("▶"), QStringLiteral("控制台"),
            QStringLiteral("实时日志与指令"));
    addPage(Config, QStringLiteral("✎"), QStringLiteral("配置文件"),
            QStringLiteral("快捷 / 专家配置"));
    addPage(Backup, QStringLiteral("▥"), QStringLiteral("备份"),
            QStringLiteral("定时备份与回滚"));
    addPage(Plugin, QStringLiteral("✦"), QStringLiteral("服务器插件"),
            QStringLiteral("为选中的服务器安装 / 管理 Bukkit、Paper 插件"));

    for (const PluginPageInfo &info : AppContext::instance()->plugins()->pages()) {
        const int page = indexOfPluginPage(info.id);
        if (page < 0)
            continue;
        addPage(page, info.icon.isEmpty() ? QStringLiteral("✦") : info.icon, info.title,
                QStringLiteral("%1 · 来自插件 %2").arg(info.title, info.pluginName));
    }
    syncSidebarTo(m_stack->currentIndex());
}

int MainWindow::indexOfPluginPage(const QString &pageId) const
{
    for (int i = 0; i < m_stack->count(); ++i) {
        auto *page = qobject_cast<PluginPageView *>(m_stack->page(i));
        if (page && page->pageId() == pageId)
            return i;
    }
    return -1;
}

void MainWindow::addPluginPage(const QString &pageId)
{
    PluginHost *plugins = AppContext::instance()->plugins();
    const PluginPageInfo info = plugins->pageInfo(pageId);
    if (info.id.isEmpty() || m_pluginPages.contains(pageId))
        return;
    auto *view = new PluginPageView(info, m_stack);
    view->setBlocks(plugins->pageContent(pageId));
    m_stack->addPage(view);
    m_pluginPages.insert(pageId, view);
    rebuildNavigation();
    updateStatusStrip();
}

void MainWindow::syncPluginPageContent(const QString &pageId)
{
    PluginPageView *view = m_pluginPages.value(pageId);
    if (!view)
        return;
    view->setBlocks(AppContext::instance()->plugins()->pageContent(pageId));
}

void MainWindow::removePluginPages()
{
    if (m_pluginPages.isEmpty())
        return;
    const int previousPage = m_stack->currentIndex();
    auto *current = qobject_cast<PluginPageView *>(m_stack->currentWidget());
    const bool wasOnPluginPage = current && m_pluginPages.contains(current->pageId());

    const QVector<PluginPageView *> views = m_pluginPages.values().toVector();
    for (PluginPageView *view : views)
        m_stack->removePage(view);
    m_pluginPages.clear();
    rebuildNavigation();

    if (wasOnPluginPage) {
        navigateTo(Dashboard);
    } else {
        m_stack->setCurrentIndexSilently(qBound(0, previousPage, m_stack->count() - 1));
        syncSidebarTo(m_stack->currentIndex());
    }
    updateStatusStrip();
}

void MainWindow::showPage(const QString &name)
{
    const QString key = name.trimmed().toLower();
    // settings sections: --page settings-plugins / settings-runtime / settings-experimental …
    if (key.startsWith(QLatin1String("settings-")) || key == QLatin1String("extensions")) {
        navigateTo(Settings);
        m_settings->showSection(key == QLatin1String("extensions")
                                    ? QStringLiteral("plugins")
                                    : key.mid(QStringLiteral("settings-").size()));
        return;
    }
    // plugin contributed pages can be deep linked by their page id
    for (const PluginPageInfo &page : AppContext::instance()->plugins()->pages()) {
        if (page.id.compare(key, Qt::CaseInsensitive) == 0) {
            const int index = indexOfPluginPage(page.id);
            if (index >= 0) {
                navigateTo(index);
                return;
            }
        }
    }
    static const QHash<QString, int> pages = {
        {QStringLiteral("dashboard"), Dashboard}, {QStringLiteral("overview"), Dashboard},
        {QStringLiteral("servers"), Servers},     {QStringLiteral("console"), Console},
        {QStringLiteral("logs"), Console},        {QStringLiteral("config"), Config},
        {QStringLiteral("backup"), Backup},       {QStringLiteral("backups"), Backup},
        {QStringLiteral("plugin"), Plugin},       {QStringLiteral("plugins"), Plugin},
        {QStringLiteral("container"), Container}, {QStringLiteral("containers"), Container},
        {QStringLiteral("settings"), Settings},
    };
    const int index = pages.value(name.trimmed().toLower(), -1);
    if (index >= 0)
        navigateTo(index);
}

void MainWindow::openCreateDialog()
{
    CreateServerDialog dialog(this);
    connect(&dialog, &CreateServerDialog::serverCreated, this, [this](const QString &id) {
        AppContext::instance()->setSelectedServerId(id);
        AppContext::instance()->refreshServers([this](bool ok, const QString &) {
            if (ok)
                navigateTo(Servers);
        });
    });
    dialog.exec();
}

void MainWindow::updateStatusStrip()
{
    ServerModel *model = AppContext::instance()->servers();
    const int total = model->rowCount();
    const int running = model->runningCount();
    const int errors = model->errorCount();
    m_statusLabel->setText(QStringLiteral("共 %1 台服务器 · %2 台运行中%3")
                               .arg(total)
                               .arg(running)
                               .arg(errors > 0 ? QStringLiteral(" · %1 台需要处理").arg(errors)
                                               : QString()));

    const QString id = AppContext::instance()->selectedServerId();
    if (id.isEmpty()) {
        m_selectionLabel->setText(QStringLiteral("未选择服务器"));
        return;
    }
    const ServerInfo info = model->serverById(id);
    m_selectionLabel->setText(QStringLiteral("当前：%1（%2）").arg(info.name, info.statusText()));
}

void MainWindow::refreshEnvironment()
{
    AppContext::instance()->refreshEnvironment();
}

void MainWindow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    if (m_background.isNull() || m_background.size() != size() * devicePixelRatioF()) {
        renderBackground();
    }
    QPainter painter(this);
    if (!m_background.isNull())
        painter.drawPixmap(0, 0, m_background);
}

void MainWindow::renderBackground()
{
    const Palette &palette = ThemeManager::instance()->palette();
    const qreal ratio = devicePixelRatioF();
    QPixmap pixmap(qMax(1, int(width() * ratio)), qMax(1, int(height() * ratio)));
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(rect(), ThemeManager::windowGradient(palette, QRectF(0, 0, width(), height())));
    painter.end();
    m_background = pixmap;
}

void MainWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    invalidateBackground();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    // Servers run in their own containers, so closing the manager leaves them up.
    // Say so before the window disappears, otherwise it looks like an accidental
    // shutdown of the game servers.
    QStringList running;
    for (const ServerInfo &info : AppContext::instance()->servers()->servers()) {
        if (info.isRunning())
            running << (info.name.isEmpty() ? info.id : info.name);
    }
    if (!running.isEmpty()) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("退出管理器"),
            QStringLiteral("以下服务器仍在运行：\n\n%1\n\n"
                           "退出管理器不会关闭它们，服务器会继续在容器中运行。确定退出吗？")
                .arg(running.join(QStringLiteral("、"))),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            event->ignore();
            return;
        }
    }
    AppContext::instance()->stopScheduler();
    QMainWindow::closeEvent(event);
}

} // namespace mcsm
