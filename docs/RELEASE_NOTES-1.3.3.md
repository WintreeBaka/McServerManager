# McServerManager 1.3.3

1.3.3 是插件 API 2.1 兼容版本，并修复容器搬运工导出到用户目录时的文件落地问题。

## 插件 API 2.1

* 清单主级别继续使用整数 `apiVersion: 2`，兼容接口次版本通过 `apiRevision: "2.1"` 区分。
* 后端请求新增脱敏服务器快照、`serversDir`，并提供 `registerServer`、`exportFile` 和
  `exportFiles` 宿主桥接动作。
* 新增 `server.import`、`filesystem.export` 权限，均需在插件管理中单独授权。

## 修复

* 容器搬运工选择保存文件或目录后，生成的容器包现在会实际复制到用户选择的位置。
* 多服务器导出目录时会提交全部导出操作，不再只保留最后一个目标。
* 服务器导入暂存目录严格限制在插件私有 `tmp/` 的子目录内，`tmp/` 本身和外部路径均会拒绝。

## 兼容性

* API 2.0 插件无需修改；不使用 API 2.1 能力的插件仍可将 `minManagerVersion` 设为 `1.3.0`。
* 使用 API 2.1 宿主导入/导出能力的插件应将 `minManagerVersion` 设为 `1.3.3` 或更高。
* 发行包目录结构、命令行参数和配置文件格式保持不变。
