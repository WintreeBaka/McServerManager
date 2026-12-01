# 更新日志

## 玩家管理插件 2.0.1（2026-12-01）

### 修复

* 修复运行中服务器虽然能正常刷新在线玩家，却把所有玩家操作误判为“RCON 不可用”并拒绝执行的问题。
  成功完成 RCON `list` 探测后，游戏模式、踢出、封禁、OP、白名单、标题、私信和击杀等在线操作
  现在会继续通过 RCON 执行。
* 修复图形界面把插件返回的具体失败原因统一显示为“插件后端调用失败”的问题；权限、RCON 和参数
  错误现在会直接显示在操作提示中。
* 新增“成功 RCON 探测后必须执行在线操作”的回归测试，覆盖 `list` 与游戏模式命令的完整往返。

## 1.3.3（2026-12-01）

### 插件 API

* 插件接口提升为兼容的 API 2.1：清单整数主级别继续使用 `apiVersion: 2`，新增脱敏服务器
  快照、宿主导入/导出桥接以及 `server.import`、`filesystem.export` 权限；API 2.0 插件无需修改。
* 新增 `exportFiles` 批量宿主导出动作，修复容器搬运工选择保存目录后只显示目标路径、
  实际文件未复制到用户位置的问题；单服务器保存文件和多服务器保存目录均已覆盖。
* 导入暂存目录现在严格限制在插件私有 `tmp/` 的子目录内，`tmp/` 本身和外部路径均会拒绝，
  与插件 SDK 约定一致。

## 1.3.2（2026-11-29）

### 界面修复

* 修复插件导入弹窗在权限较多时复选框被压缩、互相遮挡的问题；权限列表现在使用
  独立滚动区域，并保证每行具有稳定的可点击高度。
* 修复 Toast 通知完全不显示的问题：通知容器现在按真实高度参与布局动画，
  不再因为初始高度为 0 而把卡片裁剪掉。多条通知仍会按顺序堆叠。

## 玩家管理插件 2.0.0（2026-11-29）

### API 2 迁移

* 官方 player-admin 从 API 1 迁移到 API 2，版本升至 `2.0.0`，作用域保持 `global`；
  最低管理器版本为 `1.3.0`。
* 权限收敛为 `ui.pages`、`servers.read`、`filesystem.server.read`、
  `filesystem.server.write` 与 `network.outbound`；移除旧 API 的 `servers.control`、
  `console.send`、`config.write` 和 `filesystem.data`。
* 后端不再读取全局 `servers.json`，也不依赖 `MCSM_BACKEND` / `MCSM_HOME`。前端将当前服务器的
  安全记录传入后端，目录必须位于受管理的 `servers` 根目录内。
* 新增原生 Node Source RCON，替代经 `mcsm-cli` 转发命令；在线玩家列表与操作通过网络直接完成，
  不需要 `process.spawn`。插件自身校验 `network.outbound`，未授权时禁用 RCON 和 Mojang 查询。
  服务器运行但 RCON 不可用时拒绝直接改名单文件。
* 在线名单、白名单、OP、封禁和已知玩家改为可勾选表格配合批量操作；同步修复旧前端源码中的
  中文乱码，并保留自定义 `texts.json`。名单 JSON 损坏时拒绝写入，不会把原文件静默覆盖为空名单。
* 更新官方插件冒烟断言与文档，新增路径安全、离线 UUID、网络权限门禁、损坏名单保护、
  运行态保护、RCON 分片响应和 JSON-Line 入口单元测试。

## 1.3.1（2026-11-28）

### 界面修复

* 修正亮色主题下插件导入、权限管理等顶层对话框曾沿用深色背景的问题；对话框主题
  现在会随设置即时更新。
* 统一次级蓝色操作按钮的填充、描边和悬停亮度，修复插件管理页同一排按钮明暗不一致；
  删除、强制停止等危险操作继续使用独立强调色。
* 修复设置页动画速度滑杆右手柄与右侧轨道被裁切的问题。
* Toast 通知从右侧滑入、横向滑出；后续通知在布局中平滑上移，不再瞬间跳位。
* 服务器详情可删除，世界备份和配置备份也可单独删除。删除弹窗显示后端随机生成的
  8 位确认码，完整输入且确认不可回滚警告后才能提交；服务器删除可单独选择是否
  同时删除世界备份与配置备份。
* 加入正式 SVG / ICO 应用图标，窗口左上角、任务栏和 Windows 可执行文件统一使用该图标；
  更新 README 界面截图。

## 1.3.0（2026-11-27）

### 界面修正与收尾

* 未禁用的次级操作按钮不再使用透明深色填充，`打开页面`、`权限`、`文件夹`、
  `重新检测环境` 等按钮在暗色主题下具有明确的亮色可点击状态。
* 标题栏快捷主题按钮现在和设置页一样输出切换通知；实验性功能开关不再让设置页
  左侧按钮改变位置。
* 设置中的色彩风格改为「粉色 / 蓝色」两种纯色配色，旧版 `gradient` / `flat`
  设置平滑迁移到粉色。蓝色为新增配色；窗口渐变底色和粉色 / 蓝色背景光斑均已移除。
* 总览移除「马卡龙主题 · 平滑过渡动画」装饰标签；重新检测环境只刷新环境诊断，
  被更新请求取代的服务器列表刷新不再误报失败。
* 预留 `assets/icon/app.svg` 应用图标入口；图标缺失时使用内置临时占位图，
  正式 SVG 计划在 1.3.1 提供。

### 破坏性升级：管理器插件 API 2

* 插件接口区间提升为 `2..2`；API 1 插件保留安装记录和管理入口，但不会加载或执行。
* `permissions` 成为强制契约。未知权限拒绝导入；安装默认零授权，安装页和插件管理页均可逐项
  授权、撤销，并提示关闭能力后可能出现的功能异常。
* 新增权限目录、风险等级、升级新增权限提示和 `plugin package permissions` 命令；拒绝操作统一
  返回 `PERMISSION_DENIED`，同时写入插件日志并产生界面通知。
* 前端宿主按权限约束页面、设置读取、服务器数据和后端命令，插件只能调用自己的后端。

### 运行时边界

* API 2 后端只支持 Node.js，并使用 Node Permission Model 限制文件与子进程访问；插件私有数据
  默认可读写，服务器目录和 `child_process` 必须显式授权。
* 生命周期钩子要求 `servers.read`；启动补丁与 Docker 参数分别要求 `server.start.patch` 和
  `docker.args`，未授权内容会被忽略并记录警告。
* API 2 不再向插件进程暴露 `MCSM_BACKEND` / `MCSM_HOME`，Web 服务还需要 `web.service`。
* 示例插件迁移至 API 2；官方 container-porter 与 player-admin 的完整 API 2 迁移留待后续版本。

### 文档

* 重写插件 SDK 权限、错误和隔离边界说明，并在 README、开发指南和插件目录显著标注破坏性升级。

## 1.2.4（2026-11-26）

### 稳定性与健壮性

* 完成修复计划 v3：插件异步回调纳入脚本看门狗；`servers.json` 改为事务化单写者；
  服务器/服务进程增加 PID 复用校验、POSIX 进程组清理和统一的进程探测。
* 前端增加请求输出、日志、插件页面与待处理日志上限，过滤和页面重建使用防抖；
  加载失败不再静默，重启流程会检查前置停止结果。
* player-admin 在线模式不再猜测离线 UUID；越出 `servers` 根目录的访问会被拒绝；
  服务器运行但 RCON 不可用时拒绝直接修改玩家文件。
* 修正 RCON 响应包读取、日志批量落盘与轮转、服务器记录路径校验以及受控注册流程。

### 工具链与发布

* CI 使用最小权限、固定 Action 提交 SHA、匹配的 MinGW，并让冒烟测试阻塞构建。
* Qt 构建工具改为自动发现；递归删除增加根目录、敏感路径和托管标记保护。
* 发布包附带 SHA-256 校验文件与 LGPL-3.0 全文；Gitea 上传不再把令牌放进 curl 参数。
* Windows 构建启用编译器/链接器加固，后端与桌面程序版本统一从 CMake 注入。

### 文档

* 新增完整的[中文开发辅助文档](docs/DEVELOPMENT.zh-CN.md)与
  [English developer guide](docs/DEVELOPMENT.en.md)。
* 新增 PowerShell 脚本执行策略说明，并更新排障与构建文档以移除本机绝对路径假设。

## 1.2.3（2026-11-25）

### 信任链与凭据

* container-porter 导入不再整体信任 manifest：服务器记录按安全字段白名单重建，
  `jdkHome`、启动参数等主机字段不会生效；`runtime: "host"` 必须管理员明确批准。
* 非本机导出的容器镜像在 `docker load` 前要求二次确认；导入包带来源实例标识。
* 容器包默认剔除 RCON 密码，导出时重写顶层 `server.properties`；导入时重新生成密码。
* `server get` / `server list` / 安装与更新结果不再返回 `rconPassword`；
  插件钩子负载改为安全字段白名单。
* player-admin 改为使用受控 `mcsm-cli server command` 通道，不再读取或持有 RCON 密码。
* `servers.json` 写入后收窄为当前用户权限；配置备份和世界备份的敏感属性已写入文档。

### 备份与下载安全

* 备份删除只接受 backups 目录内的 `.tar.gz` / `.zip` 文件名，拒绝绝对路径和 `..`。
* zip 恢复统一走 `Archive::extractZip`；tar 恢复预检路径、符号链接和硬链接。
* 备份成功只在命令成功且归档大小有效时成立，失败残留会被删除。
* HTTP 请求与下载增加 HTTPS（本机回环例外）、逐跳重定向校验和大小上限。
* Mojang / Paper 服务端下载校验上游 SHA-1/SHA-256 与大小；Modrinth 插件校验 SHA-1/SHA-512 与大小。
* 插件 `--url` 直装路径恢复可用并强制 HTTPS；版本解析中的 Minecraft 版本会正确 URL 编码。

### 工具链

* 内置 7-Zip 升级为官方 26.06 x64，并加入 `SHA256SUMS.txt`、
  `tools/verify-third-party.ps1`、打包前校验和 CI 校验步骤。
* 容器搬运工清理陈旧临时目录、修正 `~` 参数分隔、错误详情不再向调用方返回堆栈。

## 1.2.2（2026-11-24）

### 安全

* 插件设置写入只能落在自身的 `pluginData/<插件 id>/` 下，越界键会向插件脚本抛出错误。
* 自定义后端路径只有在用户在设置页明确选择或应用后才会持久信任；便携版始终优先使用同级后端。
* container-porter 导入会同时审计外层容器包和 `data.tar`：拒绝绝对路径、`..`、符号链接、
  硬链接、超过包大小上限和预估解压总量上限的内容；解压后再次校验真实路径落点。
* 插件贡献的 `dockerArgs` 会拒绝 `--privileged`、`-v` / `--volume` 和 host 网络。
* 插件页面与命令结果中的外链统一只允许 http/https；RichText 链接不再直接调用系统打开器，
  插件 URL 导入只接受 https。
* `levelName` 和 `motd` 增加属性注入校验；字体族在写入 QSS 前过滤引号、分号和花括号。

### 修复与收尾

* 插件事件与动作分发先复制处理器快照，避免处理器内同步注册新回调导致迭代器失效。
* 插件安装页和 SDK 文档明确说明：安装插件等于授予完整本机权限，`permissions` 仅是提示。
* EULA 默认不勾选、CLI 默认不自动同意；RCON 随机密码改用系统 CSPRNG。
* 容器启动脚本统一过滤 `jarName`，配置快照 ID 增加到毫秒，删除 `compressTarCommand` 与
  `BackendClient::requestSync` 等未使用代码。

## 1.2.1（2026-11-23）

### 修复

* 仪表盘「运行环境」区域长期显示「检测中」：环境诊断结果能够正常到达页头，
  但仪表盘使用 lambda 配合 `Qt::UniqueConnection`，连接没有建立成功。现在改为在页面
  创建时连接专用成员槽，Docker、JDK 与数据目录状态会随后台环境刷新同步更新。
* 仪表盘「运行环境」的三枚状态图标在切换亮色 / 暗色主题后仍保留旧主题底色：
  这些颜色由内联样式绘制，而仪表盘没有监听主题变化。现在主题切换后会重新着色，
  并同步刷新 Docker、JDK 与数据目录状态文字的状态颜色。

### 插件

* 容器搬运工 **0.1.0**：新增官方插件（`plugins/official/container-porter`），左侧导航多出「导入与导出」页面。
  可以把选中的服务器连同容器镜像导出成单个 `.tar` 容器包（三种粒度：数据 + 配置 / 含镜像 / 含备份与日志），
  也可以在另一台管理器里导入该包 —— 导入会自动分配新的 id 与端口、必要时改写 `server.properties`，
  并把服务器**直接加入服务器列表**。详见 [plugins/official/container-porter/README.md](plugins/official/container-porter/README.md)。
* 容器搬运工 **0.2.0**：服务器表格支持勾选（含「全选 / 全不选」，「当前选中服务器」显示已选项与数量，
  超过三台显示成「A、B、C 等 N 台」），**导出前先让用户选择保存位置**（单选另存为、多选选目录，
  一次导出多台），导入改为「选择容器包导入…」，原来的逐条导入按钮已移除。
* 容器搬运工 **0.2.1**：修复插件页表格勾选框右侧被裁、以及勾选框与卡片左缘距离过大的问题 ——
  勾选框列改用固定列宽，文本内边距改由 delegate 绘制（QSS 的 `item` padding 会连 cell widget 一起内缩）。
* 容器搬运工 **1.0.0**（正式版，当前版本）：
  正式发布：完整版 `com.mcsm.container-porter`（全局）与 CLI 版 `com.mcsm.container-porter.cli`
  （只有后端）同时进入 1.0.0，后端代码同源、容器包可互相导入；
  两版分别发布为 `com.mcsm.container-porter-1.0.0.zip` / `com.mcsm.container-porter.cli-1.0.0.zip`。
* 容器搬运工 **0.2.2**：
  * 新增 **CLI 版** `com.mcsm.container-porter.cli`（作用域 `backend`，只有后端、没有页面），
    给只安装 `mcsm-cli` 的机器用；两版后端代码相同，导出的容器包可以互相导入。
  * 后端 `info` 改为从安装目录的 `plugin.json` 读版本号，不再硬编码 `1.0.0`
    （此前升级到 0.2.x 后后端仍报 1.0.0）。

### 插件 SDK

* `table` 区块新增 `selectable: true` / `key` / `rowIds` / `selected`：可勾选表格，自带全选与计数，
  勾选变化通过 `ui.selection` 事件通知插件 `{pageId, key, selected, count}`。
* `buttons` 新增 `action`（点击直接回调脚本，见 `mcsm.ui.onAction`）与 `pick`
  （`save` / `open` / `dir` / `auto`，先弹原生文件对话框再把路径交给回调）。
* 修复插件页表格表头与内容不对齐（表头改为左对齐并统一内边距）。

## 1.2.0

### 新功能

* **切换服务器不再打断操作**：配置页切换或重新进入服务器时不再弹出「未保存的修改」
  确认框。取而代之的是服务器名称末尾的 `*` 标记（服务器列表、顶栏选择器、详情标题三处），
  表示该服务器的配置与最近一次配置备份不一致，或还没有任何备份；保存配置或回滚后星号消失。
* **退出前提示仍在运行的服务器**：关闭管理器时如果还有服务器在运行，会列出这些服务器并提示
  「退出不会关闭它们，服务器会继续在容器中运行」，可以选择取消退出。

### 修复

* 启动 / 停止服务器时「未保存的修改」弹窗会连续出现两次：顶栏的服务器选择器在每次
  服务器列表刷新后都会无条件发出「服务器已切换」，配置页因此被重复加载。现在只有
  选中项真的改变时才会发出信号。
* 后端 `server list` / `server get` 增加 `configPending` 字段（配置是否领先于最近的备份），
  供界面显示星号，不需要额外请求。
* 保存配置或回滚后星号不消失：保存成功只重载了配置页，没有刷新服务器列表，列表里仍是
  旧的「配置领先于备份」状态。现在保存 / 回滚成功后会立即刷新列表，星号马上消失。

## 1.1.4

界面缺陷修复，无接口与数据格式变更。

### 通知（Toast）

* **右侧被裁切**：通知卡片里的较长中文不再把卡片撑得比 320px 通知条更宽；
  窗口缩放后通知条也会重新贴回右上角，不再停在旧位置被窗口边缘切掉。
* **两条变三条**：卡片位置完全交给布局管理（入场/退场只做淡入淡出），
  两条通知同时到达时不会再互相重叠成“多出来的一条”；
  同一条消息在 700ms 内重复到达会被合并成一条。

### 主题切换

* 切换亮色 / 暗色主题后，标题栏左上角的「后端就绪」「Docker 未运行」状态胶囊、
  窗口按钮与图标会**立即**换成新配色，不再需要重启才正确渲染
  （这些控件把颜色写在行内样式里，原来只有状态变化时才会重刷）。
* 切换「色彩风格」时只弹**一条**通知：主题与色彩两个分段控件在程序内部同步时会走
  `currentChanged`，被误当成用户操作又弹出一条「已切换到××主题」。现在同步过程会
  屏蔽通知，且 `SegmentedControl` 选中项没有变化时不再发信号。
* 标题栏副标题 `Docker 化运行环境 · 一键配置` 不再折行：原来它被挤成两行，
  第二行被固定高度的标题栏裁掉。

### 配置 / 备份页

* 「配置备份」与「备份列表」的「刷新」按钮现在有可见反馈：点击后先显示“正在刷新…”，
  完成后显示条数；未选服务器或刷新失败都会给出明确提示，不再静默无响应。
* 配置备份行的「回滚到此版本」按钮不再被裁掉下半截：行高改为按行的实际宽度测量
  （备注文字会换行），并补上了列表条目 padding 占用的 12px；
  列表宽度或窗口尺寸变化时都会重新排版。
* 备份页进入时先同步当前服务器 ID，避免刷新应答被“服务器已切换”的判断丢弃。
* 「关于」卡片改为读取程序实际版本号，不再硬编码 1.0.0。

## 1.1.3

按 2026-11-08 代码质量审计报告修复的高/中风险问题。

### 数据安全与正确性（H1/H4/M3/M4/M5/M7/L5/L9）

* **H1**：对运行中的 Docker 服务器再次 `start` 不再 `docker rm -f` 重建容器，
  而是返回“服务器已在运行”；`restart` 才是重启。`DockerManager::runContainer` 也加了同样防线。
* **H4**：配置页加载/保存都绑定发起时的 serverId：过期应答直接丢弃；
  有未保存修改时重新进入同一服务器不会覆盖编辑器，切换服务器会先确认。
* **M3**：游戏/RCON 端口统一校验（范围、两者不能相同、不能与任何服务器的 port/rconPort 重叠），
  安装与 `server update` 都走同一校验；显式传入重复端口会被拒绝。
* **M4**：`servers.json` 写入加 `QLockFile`；解析失败不再清空内存，
  而是备份为 `servers.json.broken-<时间>` 并让 `server list` 返回 `STORE_CORRUPT`；
  写盘失败会回滚内存修改（L5）。
* **M5**：`docker inspect` 失败与“容器不存在”区分开；查询失败时状态为 `unknown`，
  `stop` 返回 `DOCKER_UNAVAILABLE` 而不是假装已停止。
* **M7**：`registry.json` 损坏时备份并从 `plugins/` 目录重建；插件安装改为
  “临时目录 + rename”事务式替换；卸载先写注册表，写失败则不删除目录。
* **L9**：备份 `save-off` 期间写 `save-suspended` 标记；若进程崩溃，
  下一次备份会先补发 `save-on`，避免服务器永久停止落盘。

### 信任边界（H2/M1/M2/M6/M9/M16）

* **H2**：服务器插件 jar 文件名白名单（`[A-Za-z0-9._-]+.jar`），并用
  `Archive::isInside` 复核目标必须位于 `plugins/`；`--file`、启用/删除同样校验。
* **M1**：本机 JDK 模式的启动脚本对 memory（`^[0-9]+[MG]$`）、jar 名与 JVM 参数做白名单过滤，
  拒绝 shell 元字符，避免 `& calc` / `; rm` 之类的命令注入。
* **M2**：`server.properties` 写入前拒绝含换行的值与非法键；
  ConfigManager / TemplateWriter 全部改用 `QSaveFile` 原子提交并检查写入字节数。
* **M6**：下载只在最终 2xx 响应时写文件，重定向的 HTML body 不再污染 jar；
  下载完成后校验 zip/jar 魔数，损坏文件会被删除而不是“安装成功”。
* **M9**：压缩包条目列表读取失败时**拒绝解压**（fail-closed），不再跳过 zip-slip 校验。
* **M16**：备份恢复改为“把当前数据移到回滚目录 → 解压 → 成功才删除回滚目录”，
  解压失败自动回滚；zip 恢复改用 7-Zip/tar 参数数组，不再拼接 PowerShell 字符串。

### 异步 UI 与解耦（H3/M10/M11/M12/M13/M14/M15/L2/L3）

* **H3**：前端插件回调携带引擎代际与 `QPointer`，重新加载插件后在途回调被丢弃，消除 UAF。
* **M10**：`backend.timeoutMs` 真正生效（实测 200ms → `PLUGIN_TIMEOUT`）。
* **M11**：插件服务记录进程映像名，PID 被复用时不会误杀无关进程；
  `service.json` 写入失败时终止刚启动的服务；停止失败返回错误。
* **M12**：服务器详情 / 备份列表 / 服务器插件列表 / 搜索结果均绑定 serverId，过期应答被丢弃。
* **M13**：日志流结束/异常会发出 `streamFinished`，控制台提示断开并在返回页面时重连。
* **M14**：轮询加在途标记与请求序号，慢 Docker 下不会叠加请求或用旧快照覆盖新状态。
* **M15**：安装期间禁止关闭新建对话框；对话框销毁时主动终止后台命令并清理活动表。
* **L2/L3**：守护进程启动/退出、日志流停止不再在 UI 线程 `waitForStarted/Finished`。

### 界面与代码质量（L1/L4/L6）

* 仪表盘“运行环境”卡片在加载态为每行设置最小高度，修复文字重叠/小窗口裁切。
* 日志“跟随输出”在高频输出时不再逐行重启动画，改为复用运行中的动画。
* 清理 6 条编译警告（2 处 shadow、未使用的 `toJs()` 等）。

### 发布物

* 自 1.1.3 起每个 Release 同时提供两种包：
  * `McServerManager-<版本>-win64.zip`：含 GUI 的便携版；
  * `McServerManager-<版本>-cli-win64.zip`：纯 CLI 精简版（仅 Qt Core/Network，约 6.5 MB）。
* `tools/package-release.ps1` 新增 `-Flavor cli`；`packaging/QUICKSTART-CLI.txt` 为 CLI 版上手说明。

## 1.1.2

### 首个官方插件：玩家管理（player-admin）

* 源码：[`plugins/official/player-admin`](plugins/official/player-admin/)，作用域 `global`（前端页面 + 后端）。
* 页面：白名单 / 封禁 / OP 名单用表格展示；在线玩家与已知玩家按「一人一行」排列操作按钮，
  不再需要在成排按钮里横向找玩家。
* 操作：踢出、封禁、解封、设为 / 取消 OP、加入 / 移出白名单、开启 / 关闭 / 重载白名单、
  发送标题（含副标题）、私信、切换游戏模式、击杀、全服广播。
* 数据来源：服务器运行时走 RCON（服务端自己写名单，正版 UUID 正确）；
  未运行时退化为直接写 `whitelist.json` / `ops.json` / `banned-players.json` 并给出提示。
* 文案：标题、踢出/封禁理由、私信内容放在插件数据目录的 `texts.json`，改完约 20 秒生效。
* 打包：`plugins/build-plugins.ps1` 输出到 `dist/plugins/`，可直接在「设置 → 插件扩展」导入。

### 界面

* 插件页面按钮现在支持 `buttons.items[].level`：`primary`（默认）/ `outline`（可写 `ghost`）/
  `soft` / `danger`。此前所有插件按钮固定为半透明 Soft，深色主题下看起来像禁用状态。
* `docs/PLUGIN-SDK.md` 同步说明按钮色调取值。

### 插件安全与兼容

* 玩家名只允许 `A-Za-z0-9_`（1–16 位），理由 / 标题 / 私信会去掉换行并限制长度，
  防止通过 RCON 拼接执行第二条指令。
* 修复插件在 Windows 上没有管理器传入路径时使用 Roaming 目录的问题（改为 `LOCALAPPDATA`）。
* `player-admin` 声明 `minManagerVersion: 1.1.2`（1.1.1 可运行，但按钮色调不完整）。

### 测试

* `tools/smoke-test.ps1` 增加「官方插件包必须有效」用例：**68 项全部通过**。
* 实测官方插件：包校验 `global` + `apiVersion 1`；`health` / `dashboard` / `act` 离线写名单；
  非法玩家名与换行注入均被拒绝；本机安装后页面正常渲染。

## 1.1.1

### 接口版本（apiVersion）改为整数区间

* `apiVersion` 现在是**整数**：管理器每增加一批新接口 `+1`。
* 管理器维护 `SUPPORTED_MIN_API` / `SUPPORTED_MAX_API`（当前均为 `1`）：
  插件的 `apiVersion` 不在区间内会**拒绝加载**，日志与界面写明原因。
* 破坏性变更时抬高 `SUPPORTED_MIN_API`，旧插件自然淘汰，而不是行为异常。
* `minManagerVersion` 只作为**用户可见的提示**（版本偏低时给出警告），不参与硬校验。
* 兼容：写成字符串 `"1"` 仍能加载，但会提示改成整数；示例插件已改为整数写法。
* `mcsm-cli plugin api` 现在输出 `apiVersion`（整数）、`supportedMinApi`、`supportedMaxApi`、
  `managerVersion`、`apiVersionPolicy` 与 `security` 策略块。

### 安全：插件只能装在管理器目录里

* 安装目标必须位于 `<数据目录>/plugins/` 之内，越界直接拒绝（`UNSAFE_PLUGIN_PATH`）。
* 解压前扫描压缩包条目：**绝对路径 / 盘符 / UNC / `..` 跳出目录**全部拒绝（zip-slip 防护）。
* 解压后逐个校验落盘路径仍在插件目录内，并拒绝符号链接。
* `frontend` / `backend` / `web` 入口与 `web.service` 必须是包内相对路径；
  后端入口与前端 `mcsm.include()` 都会展开真实路径再校验，防止借助 `..` 或链接执行外部程序。

### 界面性能与"不互相拖死"

* 页面切换不再对整页做 `grab()` 快照，连点菜单时直接瞬切（不再逐帧动画）——这是卡顿的主因。
* 窗口背景（渐变 + 两团柔光）改为缓存位图，只在尺寸/主题变化时重绘。
* 页面激活时的刷新全部**节流**：`doctor`（会调用 docker CLI）4 秒内不重复执行，
  各页面列表/详情 1.5–2.5 秒内不重复拉取；后台页面不再因轮询而重建控件。
* 修复信号连接泄漏：设置页每次进入都会再连一次 `environmentChanged`，环境更新被重复执行 N 次。
* 服务器列表在内容未变化时不再触发模型信号（轮询不再引起全界面重建与重绘）。
* 隐藏页面会释放资源：控制台页离开 5 秒后停止 `docker logs --follow`；服务器页隐藏时不重建列表。
* 插件前端脚本加**看门狗**：加载 2500ms / 单次事件 1000ms 预算，超时强制中断并临时停用该插件；
  插件拿到的服务器列表改为缓存快照，消除"插件一调用就卡住整个窗口"的同步等待。
* 后端异步请求加看门狗（15 分钟兜底），杜绝"一条命令卡住 → 回调永不返回 → 该功能永久卡死"。
* 定时备份守护进程带 `--parent-pid`：管理器被强杀后守护进程自动退出，不再残留孤儿子进程。

### 实测（12 逻辑核，快速轮切 7 个页面）

| 场景 | 1.1.0 | 1.1.1 |
| --- | --- | --- |
| 空闲 | 0.29% | **0.03%** |
| 120ms 间隔轮切（53 次） | 2.20% | **1.15%** |
| 60ms 间隔轮切（95 次） | 2.91% | **1.76%** |

新增 `tools/ui-perf.ps1` 复现上述数据；`tools/smoke-test.ps1` 增加 10 项安全 / apiVersion 回归（共 67 项）。

## 1.1.0

### 新增：管理器插件包（Plugin SDK）

* **插件导入**：设置 → 插件扩展 → 添加插件，支持**本地 zip** 与 **URL** 两种来源，
  导入前先校验并展示识别到的作用域。命令行等价入口为 `mcsm-cli plugin package install|inspect`。
* **内置 7-Zip**：解压使用随程序发布的 `third_party/7zip/7za.exe`，目标机器不需要安装任何压缩软件
  （缺失时回退系统 7-Zip / tar）。7-Zip 的 LGPL 许可文本随包分发。
* **作用域自动识别**：按 `plugin.json` 的 `scope` 或目录结构自动判定
  `frontend` / `backend` / `web` / `global`，识别失败会拒绝导入并给出原因。
* **前端扩展接口**：`QJSEngine` 宿主 + `mcsm.*` API
  （`ui.registerPage` / `ui.setPageContent` / `toast` / `storage` / `settings` / `servers` /
  `backend.invoke` / `events.on` / `include`），页面由
  `heading / text / keyvalue / table / buttons / log / html / divider / progress` 区块描述，
  自动跟随主题、字体与配色；插件页面会出现在左侧主菜单中。
* **后端扩展接口**：独立进程 + **JSON-Line** 协议，支持 `node` / `python` / `java` / `exec` /
  `auto` 运行时与超时保护；钩子覆盖 `plugin.install|enable|disable|uninstall`、
  `server.beforeStart|afterStart|beforeStop|afterStop|beforeBackup|afterBackup|configApplied`、
  `scheduler.tick`，并支持 `server.*` 通配。
* **性能优化类插件**：`server.beforeStart` 可返回启动补丁
  （`jvmArgs` / `env` / `dockerArgs` / `note`，或用 `cancel` + `reason` 阻止启动），
  合并结果写入 `<服务器目录>/.mcsm/start-patch.json` 并在容器参数与生成的启动脚本中生效；
  停用插件后补丁自动清除。
* **支持库 / Web 面板类插件**：`plugin service start|stop|status` 管理插件自带的本地 HTTP 服务，
  注入 `MCSM_PLUGIN_ID` / `MCSM_PLUGIN_DIR` / `MCSM_PLUGIN_DATA` / `MCSM_PLUGIN_PORT`，
  界面上的「打开面板」按钮可一键启动并打开浏览器。
* **接口文档**：新增 `docs/PLUGIN-SDK.md`（包结构、`plugin.json` 全字段、前后端 API、钩子与补丁、
  权限说明、版本兼容、调试方法、命令速查），并可随时用 `mcsm-cli plugin api` 导出机器可读清单。
* **示例插件**：`examples/plugins/hello-panel`（前端）、`perf-tuner`（后端）、`ops-console`（全局 + Web 面板），
  以及打包脚本 `examples/plugins/build-examples.ps1`。

### 改进

* 数据根目录（`--home` / `MCSM_HOME`）现在始终解析为绝对路径，注册表与插件路径不再依赖当前工作目录。
* `Json::parseObject` 兼容带 UTF-8 BOM 的 JSON（Windows 工具与 PowerShell 写出的 `plugin.json` 可直接使用）。
* 设置页新增「插件扩展」分类（非实验性功能）。
* 界面深链接增加 `--page settings-plugins` / `extensions` / `settings-runtime`，并支持直接写插件页面 id。

### 测试

* `tools/smoke-test.ps1` 增加插件包回归：现场打包前端 / 后端 / 全局三种插件，
  覆盖「校验识别 → 安装 → 重复安装拒绝 → --force 覆盖 → 列表 → 后端 JSON-Line 调用 → 启停 → 卸载 → 非法包拒绝」。
* GUI 冒烟测试新增插件页面验证（`--page hello-panel`、`--page settings-plugins`）。

## 1.0.0

* 首个版本：Docker 化 JDK 运行环境、一键自动配置（Paper / Purpur / 原版 / Fabric）、
  控制台（日志 + RCON）、配置双模式与回滚、定时备份、Minecraft 插件市场、
  暗黑 / 亮色与渐变 / 纯色主题、贝塞尔过渡动画、字体预设、实验性本机 JDK 模式。
