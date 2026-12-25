# ReaWebAPI 文档

[English](README.md) | **简体中文**

面向 REAPER WebView 工具开发者的接口与开发参考。

| 文档 | 内容 |
| --- | --- |
| [开发指南](development.zh-CN.md) | 项目配置、调用约定、资源管理和分发 |
| [Runtime Diagnostics](diagnostics.zh-CN.md) | 持久化日志、App/Runtime 筛选及可观测生命周期事件 |
| [DevTools](devtools.zh-CN.md) | 快捷键、检查器布局、状态保存及平台降级 |
| [SDK](../runtime/README.zh-CN.md) | 类型声明、模板和示例 |
| [Runtime API](runtime-api.zh-CN.md) | 窗口、事件、文件、音频和应用服务 |
| [Native Service](native-services.zh-CN.md) | 原生事件、监测数据与 C/C++ 服务接入 |
| [Native SDK 验收](https://github.com/zaibuyidao/ReaWebAPI/tree/main/docs/native-api/validation) | Windows、macOS 和 Linux 验收结果、宿主行为及桥接限制 |
| [JSFX Web UI](jsfx-webui.md) | Native JSFX editor hosting and bound parameter service / 原生 JSFX 编辑器托管与参数服务 |
| [External Client](external-clients.zh-CN.md) | 通过本机或局域网认证接入服务、事件和流，示例通过 SDK 实现播放、切歌、轨道及 FX 控制 |
| [外部 SDK 与 HTTP 协议](external-native-protocol.zh-CN.md) | WebSocket 和 HTTP 请求、会话句柄、批处理、脚本、Rust/WASM 与 C++ 示例 |
| [接口清单](runtime-api-inventory.md) | Runtime 命名空间和方法索引 |
| [EEL2 后端](eel-backend-compatibility.zh-CN.md) | 调用约定、可选参数、限制和示例 |
| [宿主 API](host-api.zh-CN.md) | Lua 入口、原生桥接行为和错误码 |
| [画面刷新验证](frame-timer-verification.zh-CN.md) | 怎么确认刷新节奏由扩展控制、内容由 Lua 提供 |
| [Web 运行环境](frontend.zh-CN.md) | 资源、存储、Worker 和平台要求 |
| [源码结构](source-layout.md) | 原生模块与构建目标 |
| [版本更新](release-notes.md) | 当前版本说明 |


[Native Streams](native-streams.md) · [Native Stream 中文](native-streams.zh-CN.md)

- [覆盖层与原生鼠标穿透](window-overlay.zh-CN.md)
