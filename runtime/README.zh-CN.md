# ReaWebAPI SDK

[English](README.md) | **简体中文**

配合当前 ReaWebAPI 扩展使用的 TypeScript 类型声明、开发模板和示例。从 [Releases](https://github.com/zaibuyidao/ReaWebAPI/releases) 下载 SDK。仓库源码中，`runtime/` 存放 SDK，`examples/` 按用途分类存放应用模板和演示，参见[源码结构](../docs/source-layout.md#app-examples--应用示例)。SDK 安装包保留下表中的路径。

| SDK 包内入口 | 用途 |
| --- | --- |
| `reaper.d.ts` | 网页 SDK 类型入口，引用 `runtime-api.d.ts` |
| `runtime-api.d.ts` | Runtime 命名空间和数据类型 |
| `native-transport/` | [Realtime 播放状态](../docs/realtime.zh-CN.md)，演示普通 Web 的 60/120 Hz 订阅、原始位置变化统计和 CSV 导出 |
| `jsfx-webui.d.mts` | `JSFXWebUIAssociation` 描述 JSFX 同名关联 JSON。在离线 API 手册中搜索该类型可查看完整示例。 |
| `jsfx-webui.mjs` | [JSFX Web UI](../docs/jsfx-webui.zh-CN.md) 的共享 `editor` 尺寸、`params` 参数绑定、Promise 合并写入、参数组手势、DSP 流、状态、命令和二进制资源。 |
| `browser-files.mjs` | 可选的 Blob/data URL 原生保存模块，附带 `browser-files.d.mts` 类型声明。参见[浏览器媒体接入](../docs/browser-media.md)。 |
| [Native Service Demo](../examples/integrations/native-service/README.md) | 原生事件、服务与 Lua 共存。SDK 包含 `native/reaweb_service.h` 和 `native/test_extension.cpp`，参见 [接入文档](../docs/native-services.zh-CN.md)。 |
| `starter/` | Lua、HTML 和 JavaScript 模板，附带编辑器类型检查 |
| `modern/` | Vite 与 TypeScript 模板 |
| `runtime-demo/` | Runtime Studio，演示窗口、事件、音频和应用服务 |
| `web-runtime/` | 模块、资源、存储和浏览器能力检查 |
| `tools/validate_app.py` | 校验 HTML 入口和元数据 |

将 SDK 复制到工作目录，在 REAPER 的 Action List 运行 `starter/reawebapi-starter.lua`。整合现有项目时，在 `jsconfig.json` 或 `tsconfig.json` 中包含 `reaper.d.ts`，并将两个声明文件保存在同一目录。

修改 `starter/index.html` 的 `<title>` 即可自定义模板的原生窗口名称。动态标题和显式覆盖见[窗口标题](../docs/runtime-api.zh-CN.md#窗口标题)。

在 `index.html` 的 `<head>` 设置 `application-name`、`reawebapi-version`、`author` 和 `description` 元数据。省略应用名称时采用静态标题或目录名。Lua 用 `reaper.ReaWeb_Open(path, instanceKey)` 打开页面，传入 `debug.getinfo(1, "S").source` 可复用启动器的窗口。无需填写 App ID。更新时保留 `.reawebapi/`，分发时排除它。扩展自动注入 JS 运行时，`await reaper.lifecycle.ready` 后可通过 `await reaper.app.getInfo()` 获取应用信息。详见[身份与存储](../docs/frontend.zh-CN.md#资源来源与存储)。

已认证的外部 WebSocket 客户端可通过 `system.getCapabilities` 查询具名服务、事件和流。

[开发指南](../docs/development.zh-CN.md) · [Runtime API](../docs/runtime-api.zh-CN.md) · [接口清单](../docs/runtime-api-inventory.md) · [DevTools](../docs/devtools.zh-CN.md)

纯 JavaScript 应用使用 REAPER Runtime API。需要由 Lua 管理工程逻辑时，参见 [Lua 后端 + WebView 示例](../examples/backends/lua-backend/README.md)。平台安装包将其放在 `Scripts/ReaWebAPI/Example/lua-backend`，SDK 提供 `lua-backend/`。

EEL2 后端使用同一消息桥。SDK 提供[最简示例](../examples/backends/eel-backend/README.zh-CN.md)和[双向轨道混音示例](../examples/backends/eel-mixer/README.zh-CN.md)，分别安装于 `eel-backend/` 和 `eel-mixer/`。

[Native Stream 示例](../examples/integrations/native-stream/README.md) · [Native Stream ABI 与平台契约](../docs/native-streams.zh-CN.md)。SDK 包含 `native/reaweb_stream.h`, `native/reaweb_tasks.h` 和 `native/stream_extension.cpp`。

[Hidden startup / 隐藏启动示例](../examples/runtime-features/hidden-start/README.md)

[无边框窗口示例](../examples/windows/frameless/README.md)提供可缩放和固定尺寸 Lua 启动脚本及原生 HTML 拖动区。SDK 安装包将此示例放在 `frameless/` 目录。

[透明窗口示例](../examples/windows/transparent/README.md)演示桌面 Alpha、半透明面板、圆角和阴影，SDK 将其放在 `transparent/`。

JSFX helper 在 Windows、macOS 和 Linux 共用初始化路径。能力握手后并发注册订阅，再并发读取初始尺寸与参数。初始读取遇到 `STALE_SESSION` 时刷新能力并最多重试两次快照，不重试写入。请随 UI 分发更新后的 `jsfx-webui.mjs`。参见[连接语义](../docs/jsfx-webui.zh-CN.md#参数服务)与[启动计时](../docs/devtools.zh-CN.md#启动计时)。

[SVG 覆盖层示例](../examples/windows/overlay/README.zh-CN.md) 为中英文单文件 HTML，演示原生层级、SVG 参数控件、鼠标路由和 REAPER Main 快捷键。窗口交互模式支持背景拖动与边缘缩放。

普通应用通过 `ReaWeb_OpenEx` 的 `crossOriginIsolation` 设置跨源隔离。JSFX 直接在[同名 JSON](../docs/jsfx-webui.zh-CN.md#启动设置) 的 `JSFX_WebUI` 中设置 `dawKeyboard`、`crossOriginIsolation` 和 `videoHighRefreshRate`。SDK 提供 `JSFXWebUIAssociation` 类型及 `jsfx/examples/` 示例。参见[前端指南](../docs/frontend.zh-CN.md)。

## 工程视频

`reaper.video` 提供共享工程视频帧，支持 Windows 工作线程直收、Windows D3D11 与 macOS Metal 原生共享呈现，以及 Windows x64、macOS ARM64 和 Linux x86_64 已验证转换器的可选原生 I420。仅支持已验证的 REAPER 构建。安装、API、绘制和平台限制见[视频预览](../docs/video-preview.zh-CN.md)。

通过 [顺序分块导出](../docs/file-export.zh-CN.md) 写入大文件，并兼容原有 `saveBlob()` 调用。
