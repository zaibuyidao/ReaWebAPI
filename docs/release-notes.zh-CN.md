# ReaWebAPI

- 演示页面将 CSS、HTML、JavaScript 和 SVG 标志分区放在 `index.html` 中。Vite 模板在构建时内嵌编译后的脚本。
- [External Clients](external-clients.zh-CN.md) 新增局域网接入和 HTTP，两项默认关闭。通过 Token 认证后即可用 WebSocket 或 HTTP 直接调用 C++ Native API Bridge，包括文件操作和动作。SDK 包含[通信协议](external-native-protocol.zh-CN.md)、Rust/WASM 浏览器示例和 C++ 无界面客户端。
- Runtime 统一管理应用身份。保留有效原安装时，完整复制的应用首次启动会获得独立 ID 和存储。移动目录时保留身份标记即可继续使用新版本保存的窗口布局。
- 弃用 `app.json`。应用名称、版本、作者与描述改用主入口 HTML 中的 `application-name`、`reawebapi-version`、`author`、`description` 元数据。新增 `reaper.app.getInfo()`。
- 普通应用将 `crossOriginIsolation`、`dawKeyboard` 和 `videoHighRefreshRate` 移至 `ReaWeb_OpenEx` 或 `reaper.window.open` 的启动选项。依赖这些设置的应用需要更新启动器。
- JSFX Web UI 在[关联 JSON](jsfx-webui.zh-CN.md#启动设置) 的 `JSFX_WebUI` 中配置以上三项，无需启动脚本。SDK 新增 `JSFXWebUIAssociation` 类型并更新示例。
- 移动后保留仍有效的主入口。多个副本共用实例键时，缺失路径不会误聚焦其他副本。重新打开 JSFX 编辑器后使用关联文件中的新 `entry`。SDK 预检与运行时统一 HTML 名称解析规则，离线手册补充关联 JSON 示例。
- 修复 Linux 上普通应用和 JSFX Web UI 开启跨源隔离后可能启动超时的问题。同一次加载中 WebKitGTK 发出的重复通知不再触发刷新，页面主动刷新仍需宿主批准。
- 升级时请先在原目录启动应用。能唯一匹配旧安装绑定时，Runtime 可沿用原 ID 与存储。请保留原来的应用数据与浏览器配置备份。
