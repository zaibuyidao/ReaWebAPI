# Native source layout / 原生源码结构

v0.1.8 groups native code by responsibility. The root `runtime/` directory remains the JavaScript/TypeScript SDK; `src/runtime/` contains the C++ session implementation and portable host services.

v0.1.8 按职责组织原生代码。根目录 `runtime/` 是浏览器 SDK，`src/runtime/` 是 C++ 会话实现和通用宿主服务，两者不是同一个目录。

```text
src/
├─ core/
│  ├─ core.cpp / core.hpp
│  ├─ runtime_calls.cpp / binary.cpp
│  ├─ worker.cpp / worker.hpp
│  ├─ token.cpp
│  └─ file_time.hpp
├─ external_clients/
│  ├─ CMakeLists.txt
│  ├─ external_client.cpp
│  ├─ external_transport.cpp / external_transport.hpp
│  ├─ http.cpp / http.hpp
│  ├─ lan.cpp / lan.hpp
│  ├─ native.cpp / native.hpp
│  ├─ protocol.hpp
│  ├─ settings.cpp / settings.hpp
│  └─ controls.inc / preferences.inc
├─ runtime/
│  ├─ runtime.cpp / runtime.hpp
│  ├─ external_settings.hpp
│  ├─ events.cpp
│  ├─ native_bridge.cpp
│  ├─ native_api.cpp / native_api.hpp / native_run.cpp
│  ├─ native_registration.cpp / native_menu_adapter.cpp / native_peak_adapter.cpp
│  ├─ native_monitor.cpp / native_monitor.hpp
│  ├─ host_service.cpp / host_service.hpp
│  ├─ native_stream.cpp / native_stream.hpp
│  ├─ stream_transport.cpp / stream_transport.hpp
│  ├─ native_producers.cpp / native_producers.hpp
│  ├─ realtime.cpp / realtime.hpp / realtime_scheduler.cpp
│  ├─ audio_analysis.cpp / audio_analysis.hpp
│  ├─ native_tasks.cpp / native_tasks.hpp
│  ├─ service_router.cpp
│  ├─ lifecycle.cpp
│  ├─ services.cpp / services.hpp
│  ├─ jsfx_webui.cpp / jsfx_webui.hpp / jsfx_runtime.cpp
│  ├─ window.cpp
│  ├─ theme.cpp
│  ├─ debug.cpp
│  ├─ fs.cpp / fs.hpp
│  ├─ audio.cpp
│  ├─ drag_drop.cpp
│  ├─ app.cpp
│  ├─ system.cpp
│  └─ transaction.cpp
├─ public/reaweb_service.h / reaweb_stream.h / reaweb_tasks.h
├─ platform/
│  ├─ platform.hpp
│  ├─ windows/platform_win.cpp
│  ├─ macos/platform_mac.mm
│  ├─ linux/platform_linux.cpp
│  ├─ linux/linux_webkit.cpp
│  ├─ linux/linux_channel.hpp
│  ├─ linux/linux_alpha.hpp
│  ├─ linux/gtk_drag.hpp
│  ├─ shared/drag_regions.hpp
│  ├─ shared/transparency.hpp
│  ├─ shared/startup.hpp
│  ├─ shared/jsfx_editor.cpp / jsfx_editor.hpp
│  └─ shared/swell_window.cpp / swell_window.hpp
├─ web/
│  └─ web_resources.cpp / web_resources.hpp
└─ plugin/
   └─ plugin.cpp
```

## App examples / 应用示例

App examples live under `examples/`, separate from the SDK in `runtime/` and the native implementation in `src/`. Launchers use `reawebapi-<example>[-purpose].lua` or `.eel`; the main Demo keeps `ReaWebAPI_Demo.lua`.

应用示例统一放在 `examples/`，与 `runtime/` 中的 SDK 和 `src/` 中的原生实现分开。启动文件采用 `reawebapi-<示例名>[-用途].lua` 或 `.eel`，主 Demo 保留 `ReaWebAPI_Demo.lua`。

| Source directory / 源码目录 | Examples and purpose / 示例与用途 |
| --- | --- |
| `examples/main-demo/` | Main Demo / 完整体验入口 |
| `examples/templates/` | `starter`, `modern`: development templates / 开发模板 |
| `examples/runtime-features/` | `runtime-demo`, `web-runtime`, `hidden-start`: runtime APIs, browser capabilities and hidden startup / 运行时接口、浏览器能力和隐藏启动 |
| `examples/backends/` | `lua-backend`, `eel-backend`, `eel-mixer`: Lua/EEL integration / Lua 与 EEL 后端接入 |
| `examples/integrations/` | `native-service`, `native-stream`, `native-transport`, `external-client`, `browser-rust-wasm`, `native-http-client`: native services, high-rate subscriptions and external clients / 原生服务、高频订阅及外部客户端接入 |
| `examples/windows/` | `frameless`, `transparent`: window appearance and behavior / 窗口样式和行为 |

Release installation paths remain unchanged. ReaPack packages only the six main Demo files under `web/`. SDK examples retain their individual directories under `ReaWebAPI/SDK/`; platform packages retain `Scripts/ReaWebAPI/Example/`. The JSFX helper examples remain with the helper under `runtime/jsfx/examples/`.

发布包安装路径保持不变：ReaPack 的 `web/` 只包含主 Demo 的六个文件；SDK 示例保留在 `ReaWebAPI/SDK/` 下各自的目录；平台安装包保留 `Scripts/ReaWebAPI/Example/`。JSFX helper 配套示例继续随 helper 放在 `runtime/jsfx/examples/`。

## Responsibilities / 职责

| Directory | Responsibility / 职责 |
| --- | --- |
| `core/` | Bridge registration and dispatch, dedicated host commands and binary encoding, worker queues, lossless file-time conversion / 桥接与专用宿主命令、二进制编码、工作队列、时间戳基础工具 |
| `runtime/` | Session scheduling and host-call routing in `runtime.cpp`; window ownership/state in `window.cpp`; events, lifecycle, logs, managed Undo and portable App/audio/theme/file/system/drag services in their matching files / 会话与各功能域实现 |
| `platform/` | Abstract host window interface and OS/WebView implementations; SWELL window support shared by macOS and Linux / 平台抽象、系统窗口、WebView 和共享 SWELL 窗口代码 |
| `web/` | Read-only virtual App resources, stable identity and resource-path validation / 虚拟本地资源、稳定身份和路径校验 |
| `plugin/` | REAPER entry point, native host API registration and host callbacks / REAPER 入口、Lua 宿主 API 注册和回调接线 |

These are source responsibility groups, not five independent libraries. `reaweb_core` builds the portable bridge and services, `reaweb_runtime` builds session/window/event/lifecycle orchestration, and `reawebapi` adds the plugin entry and selected OS backend. Runtime tests and the Windows native-drag test link the same `reaweb_runtime` library as the extension. The Linux WebKit helper remains a separate executable.

这五层是源码职责划分，不强行对应五个独立库。`reaweb_core` 构建通用桥接和可移植服务，`reaweb_runtime` 构建会话、窗口、事件和生命周期调度，`reawebapi` 加入插件入口与选定的平台后端。Runtime 测试和 Windows 原生拖放测试与扩展共用同一份 `reaweb_runtime`；Linux WebKit helper 仍是独立进程。

## API boundaries / API 边界

`native_bridge.cpp` owns Native SDK dispatch, per-entry grants, window credentials and handle cleanup. `native_run.cpp` recognizes equivalent single calls and executes other bodies in QuickJS. Both paths use the SDK registry and type adapters in `native_api.cpp`. The shared Runtime schedules requests and supplies project, window and Undo operations to the bridge.

`native_bridge.cpp` 管理 Native SDK 请求、入口权限、窗口凭据和句柄清理。`native_run.cpp` 识别可等价直调的单次调用，其余函数体通过 QuickJS 执行。两条路径共用 `native_api.cpp` 中的 SDK 注册表和类型适配。共享 Runtime 调度请求，并为桥接提供工程、窗口和 Undo 操作。

`shared/startup.hpp` owns first-presentation visibility intent and navigation generations on Windows and macOS. Windows keeps the HWND cloaked while WebView2 prepares a capture, using an empty window region when docking before the first frame. macOS waits for a WKWebView snapshot before ordering the window. On these platforms, document loading requests a native capture, independently of the Runtime handshake. Linux retains its v0.3.8.10 display, resize and docking paths without startup snapshots. These are internal hooks and add no public creation options.

Windows uses JPEG for Hosted JSFX readiness captures and PNG for ordinary Apps. The encoded image is never displayed. Capture completion and navigation-generation checks remain prerequisites for automatic first presentation.

`shared/startup.hpp` 管理 Windows 和 macOS 首次展示的可见意图和导航代次。Windows 在 WebView2 准备快照时通过 DWM 隐藏 HWND，首帧前进入 Docker 时改用空窗口区域。macOS 取得 WKWebView 快照后显示窗口。这两个平台在文档加载完成后触发原生快照，与 Runtime 握手独立。Linux 保留 v0.3.8.10 的显示、缩放和停靠流程，不使用启动快照。这些内部钩子不增加公开创建选项。

Windows 的托管 JSFX 就绪截图使用 JPEG，普通 App 使用 PNG。编码图像不用于显示，自动首次展示仍需等待截图完成并通过导航代次校验。

The optional `src/external_clients/` module owns preferences, listeners, WebSocket and HTTP protocols, SDK access, sessions and LAN stream forwarding. `Runtime` schedules the module through `ClientModule` and releases it when the server is disabled. The service registry, monitors, stream hub and token generator remain available in builds with `-DREAWEB_EXTERNAL_CLIENTS=OFF`. See [External Clients](external-clients.md).

可选模块 `src/external_clients/` 集中管理设置、监听、WebSocket 与 HTTP 协议、SDK 接入、会话和局域网流转发。`Runtime` 通过 `ClientModule` 调度，关闭服务时释放模块。构建时指定 `-DREAWEB_EXTERNAL_CLIENTS=OFF` 即可移除该模块，共用的服务注册表、监视器、流服务和令牌生成器仍可使用。参见 [External Client](external-clients.zh-CN.md)。

The WebView exposes runtime namespaces. External WebSocket sessions use named services, events and streams.

网页公开运行时命名空间。外部 WebSocket 会话通过具名服务、事件和流访问宿主。

`reaper.dialog.*` dispatches a dedicated host command to the official SDK function `GetUserFileName`.

`reaper.dialog.*` 通过专用宿主命令调用官方 SDK 函数 `GetUserFileName`。

## Maintenance / 维护

- Use includes relative to the `src/` root, such as `core/core.hpp`, `runtime/runtime.hpp` and `platform/platform.hpp`; do not add every subdirectory to the include search path.
- Register new translation units explicitly in `CMakeLists.txt`.
- Keep build-generated `bridge_script.hpp` in the build directory.
- Run the existing API, native ABI, Runtime, Python/SDK and packaging checks after structural changes. Keep validation records locally; see the [developer guide](development.md) for build instructions.

Native Streams and platform additions: [English](native-streams.md) · [中文](native-streams.zh-CN.md).

`src/runtime/window.cpp` validates OpenEx options, reuses instances and defers saved Docker attachment during hidden startup. Platform windows receive the initial hidden intent before native presentation. Windows/macOS reuse `shared/startup.hpp` for first-frame gating and explicit Show/Focus.

`src/runtime/window.cpp` 校验 OpenEx 选项、复用实例并延迟隐藏启动的 Docker 接入。平台窗口在原生展示前接收隐藏意图，Windows/macOS 复用 `shared/startup.hpp` 处理首帧门控和主动 Show/Focus。
