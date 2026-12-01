# 玩家管理 2.0.1（McServerManager 官方插件）

为管理器中**当前选中的服务器**提供玩家管理页面：在线玩家、白名单、OP 与
封禁名单，以及踢出、封禁、标题、私信、游戏模式和全服广播。

> 插件版本 **2.0.1**，使用插件接口 **API 2**，需要 McServerManager **1.3.0 或更高**。
> 作用域为 `global`（原生页面 + Node.js 后端）。

## 功能

| 分类 | 能力 |
| --- | --- |
| 在线玩家 | 通过 RCON `list` 读取；勾选后批量踢出、封禁、标题、私信、击杀、切换游戏模式 |
| 白名单 | 查看、加入、移出、开启、关闭与重载；停止时可写 `whitelist.json` |
| 封禁名单 | 查看、封禁与解封；停止时可写 `banned-players.json` |
| OP 名单 | 查看、设为 OP 与取消 OP；停止时可写 `ops.json` |
| 已知玩家 | 从 `usercache.json` 读取，勾选离线玩家后执行白名单、OP、封禁等名单操作 |
| 提示文案 | 标题、副标题、踢出理由、封禁理由、私信和全服提醒都可在 `texts.json` 中修改 |

页面使用可勾选表格，不再为每位玩家生成一整行按钮。勾选「在线玩家」或
「已知玩家」后，再点击对应的批量操作按钮；名单类操作分别使用各自表格的勾选。

## 权限

| 权限 | 用途 |
| --- | --- |
| `ui.pages` | 注册玩家管理页面 |
| `servers.read` | 读取当前服务器记录及生命周期事件 |
| `filesystem.server.read` | 读取 `server.properties`、名单与玩家缓存 |
| `filesystem.server.write` | 在服务器停止时原子更新名单和 `server.properties` |
| `network.outbound` | 连接本机 RCON，并在正版模式下查询 Mojang 档案以解析 UUID |

安装时默认不授予任何权限，需要在管理器安装页或「插件管理」中逐项授权。
关闭文件权限后，离线名单管理不可用；关闭 `network.outbound` 后，插件会拒绝连接
RCON，并在正版模式下退回离线 UUID，因此运行中的服务器无法执行在线操作。

## 运行方式

1. 前端从 `mcsm.servers.list()` 缓存取得当前服务器记录，并随请求传给插件后端。
2. 后端只从 API 2 请求的 `pluginsDir` 推导数据根目录，服务器目录必须位于
   `<数据根>/servers` 内；越界记录和文件名会被拒绝。
3. 服务器运行时，插件读取 `server.properties` 中的 `enable-rcon`、`rcon.password`
   和 `rcon.port`，用原生 Node TCP 实现 Source RCON，不启动 `mcsm-cli`，也不申请
   `process.spawn`。
4. 服务器停止时，可离线完成的名单操作直接写入 JSON 文件；写入使用临时文件后
   原子替换。
5. 如果管理器记录显示服务器正在运行、但 RCON 连接失败，插件会拒绝直接改名单文件，
   避免与运行中的服务器互相覆盖。请启用 `enable-rcon=true` 并配置密码后重启。

本版本不读取全局 `servers.json`，也不依赖旧 API 注入的 `MCSM_BACKEND` /
`MCSM_HOME`。RCON 密码只从对应服务器的 `server.properties` 读取，不写入插件数据。

## 自定义文案

原生插件页面没有文本输入框，所以文案放在插件私有数据目录：

```text
<数据管理器目录>/plugins/.data/com.mcsm.player-admin/texts.json
```

首次打开页面时自动生成。修改后回到页面点击「刷新数据」即可生效：

```json
{
  "title": "欢迎回来",
  "subtitle": "",
  "kickReason": "违反服务器规则",
  "banReason": "违反服务器规则",
  "tell": "请注意服务器规则",
  "broadcast": "请遵守服务器规则，共同维护良好的游戏环境。"
}
```

玩家名只接受 `A-Za-z0-9_`（1–16 位）；标题、理由和消息会去除换行与控制字符，
并限制为 256 个字符，避免通过命令拼接执行额外指令。

## 安装与测试

在仓库根目录执行：

```powershell
powershell -File plugins\build-plugins.ps1
build\bin\mcsm-cli.exe plugin package inspect --zip dist\plugins\com.mcsm.player-admin-2.0.1.zip
build\bin\mcsm-cli.exe plugin package install --zip dist\plugins\com.mcsm.player-admin-2.0.1.zip `
  --grant ui.pages,servers.read,filesystem.server.read,filesystem.server.write,network.outbound
```

后端单元测试使用 Node.js 内置测试运行器，不需要服务器或 Docker：

```powershell
node --test plugins\official\player-admin\tests\*.test.js
```

测试覆盖清单版本与作用域、目录穿越拒绝、离线白名单 UUID、网络权限门禁、损坏名单不覆盖、
运行中无 RCON 时拒绝改文件、成功探测后的在线操作、原生 RCON 认证与分片响应、JSON-Line
后端入口，以及前端保留命令返回的具体错误文案。

## 目录

```text
plugins/official/player-admin/
├── plugin.json              API 2 清单（scope=global）
├── frontend/index.js        管理器原生页面
├── backend/index.js         JSON-Line 后端入口
├── backend/lib/mcsm.js      路径校验、RCON、名单与玩家操作
├── tests/backend.test.js    后端与 RCON 回归测试
├── tests/frontend.test.js   前端错误呈现回归测试
└── README.md
```
