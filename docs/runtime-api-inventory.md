# Runtime API 完整清单 / Complete API inventory

JavaScript Runtime 公开以下 **18 个命名空间、110 个方法和 1 个 Promise 属性**。Host Service 代理另提供 `invoke/send/on/off`。

The JavaScript Runtime exposes eighteen namespaces: 110 methods and one Promise property, plus `invoke/send/on/off` on named service proxies. Exact types: [runtime-api.d.ts](../runtime/runtime-api.d.ts). Contracts: [中文](runtime-api.zh-CN.md) · [English](runtime-api.md) · [Native Services](native-services.md).

Lua bootstrap is separate: `reaper.ReaWeb_Open(path)` runs before the browser exists. Lua-only native entry points remain documented in [Host API](host-api.md#lua-entry-points). They are not JavaScript aliases. Native transport command names in `capabilities.methods` are diagnostic wire identifiers, not callable JavaScript property paths; use `capabilities.runtime.namespaces` and this inventory for the public SDK surface.

Lua 通过原生函数 `reaper.ReaWeb_Open(path)` 启动页面。JavaScript 使用本清单中的 Runtime 命名空间。内部通信命令是桥接协议的一部分。

全部 18 个命名空间已有具体能力。`capabilities.runtime.reservedNamespaces` 现在为空数组。`app` 提供当前应用信息，`dragDrop` 提供原生文件／文本拖放。大小写统一为 `dragDrop`，没有 `dragdrop` 别名。

All eighteen namespaces have implemented members. App identity is shared with browser storage. The Runtime reads the main HTML header when creating an App.

## reaper.host

Lua 后端与 WebView UI 之间的消息。Text messages between a Lua backend and the current WebView document.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.host.send(message)` | `Promise<boolean>` | Queue a string or JSON-serialized value for Lua `ReaWeb_Receive`. Receive Lua text through `events.on('message', callback)` |
| `reaper.host.service(name)` | `ReaWebHostService` | Named native service with invoke, send, on and off |

自带示例通过 `reaper.host.service('runtime').invoke(method)` 读取下列宿主信息。外部客户端使用 `service.invoke`，指定 `service: "runtime"` 和相同的方法名。这三个只读方法均省略 payload。

| 方法 | 返回 |
| --- | --- |
| `getHostVersion` | REAPER 版本字符串 |
| `getProjectSummary` | 当前工程的 `name`、`trackCount` 和 `playState` |
| `getTransportSnapshot` | 一次采样的 `state`、`position`、`cursor` 和 `tempo`，位置单位为秒 |

## reaper.window

窗口的创建、几何、停靠、可见性、焦点和键盘策略。Window creation and presentation; external OS links belong to system.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.window.open(path, options?)` | `Promise<number>` | 打开本地 HTML，返回新窗口 ID |
| `reaper.window.openDev(url)` | `Promise<number>` | 打开受信任的本机 HTTP 开发服务器 |
| `reaper.window.getSize()` | `Promise<Size>` | 读取当前窗口外部尺寸及模式、单位 |
| `reaper.window.setSize(width, height)` | `Promise<ReaWebBounds>` | 设置浮动窗口外部尺寸 |
| `reaper.window.getMaxRefreshRate()` | `Promise<number \| null>` | 当前窗口所在屏幕在所有可用显示模式中的最高刷新率（Hz），未知时返回 `null` |
| `reaper.window.getPosition()` | `Promise<Position>` | 读取当前窗口位置及模式、单位 |
| `reaper.window.setPosition(x, y)` | `Promise<ReaWebBounds>` | 设置浮动窗口位置 |
| `reaper.window.show()` | `Promise<ReaWebWindowState>` | 显示当前窗口 |
| `reaper.window.hide()` | `Promise<ReaWebWindowState>` | 隐藏当前窗口 |
| `reaper.window.getState()` | `Promise<ReaWebWindowState>` | 读取 ID、标题、停靠、可见、焦点、键盘策略和 `iconVisible` |
| `reaper.window.setTitle(title)` | `Promise<boolean>` | 显式覆盖 HTML 标题，重载后仍保留 |
| `reaper.window.setIcon(path)` | `Promise<boolean>` | 显式设置当前窗口会话图标，覆盖 favicon 自动同步，重载后保留。支持 PNG、ICO、SVG，相对路径基于 App 根目录 |
| `reaper.window.setIconVisible(visible)` | `Promise<boolean>` | 控制标题栏图标及占位，保留图标数据，默认显示。停靠切换、原生窗口重建和重载后保留，Linux 效果取决于窗口管理器 |
| `reaper.window.setFrameless(value)` | `Promise<ReaWebWindowState>` | 动态切换原生标题栏，保留窗口和文档 |
| `reaper.window.setCornerRadius(radius)` | `Promise<ReaWebWindowState>` | 设置 `0..64` 原生圆角，停靠和最大化时暂停 |
| `reaper.window.focus()` | `Promise<boolean>` | 聚焦当前窗口 |
| `reaper.window.setDocked(docked)` | `Promise<boolean>` | true 停靠、false 取消停靠；返回实际停靠状态，取消停靠成功返回 false |
| `reaper.window.isDocked()` | `Promise<boolean>` | 读取停靠状态 |
| `reaper.window.setMouseMode(mode)` | `Promise<boolean>` | 设置 normal、passthrough 或 regions 原生鼠标策略 |
| `reaper.window.setMouseRegions(regions)` | `Promise<boolean>` | 原子替换视口 CSS 像素交互区域 |
| `reaper.window.setKeyboardCapture(capture)` | `Promise<boolean>` | 设置键盘捕获策略 |
| `reaper.window.setDawKeyboard(enabled)` | `Promise<boolean>` | Current-window Space routing for ordinary Apps and JSFX Web UI |
| `reaper.window.setShortcutRouting(enabled)` | `Promise<boolean>` | 显式启用 REAPER Main 快捷键路由，文本和 IME 输入保留在页面内。默认关闭，重载复位 |
| `reaper.window.close()` | `Promise<boolean>` | 请求清理并关闭当前窗口 |
| `reaper.window.reload()` | `Promise<boolean>` | 请求清理并重新加载当前页面 |

## reaper.theme

REAPER 主题语义颜色、CSS 变量和跟随。REAPER theme colors and following.

订阅主题变化使用 `reaper.events.on('theme-changed', callback)`。Subscribe to theme changes through this event.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.theme.getColors()` | `Promise<ReaWebTheme>` | 读取语义颜色及 CSS 变量 |
| `reaper.theme.apply(element?)` | `Promise<ReaWebDispose>` | 应用并跟随主题；取消时恢复原有内联值 |

## reaper.dialog

原生选择对话框。Native selection dialogs; selected files are read/written through fs.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.dialog.openFile(options?)` | `Promise<string or null>` | 原生打开文件对话框 |
| `reaper.dialog.saveFile(options?)` | `Promise<string or null>` | 选择保存路径，不执行写入 |
| `reaper.dialog.selectFolder(options?)` | `Promise<string or null>` | 原生目录选择；取消统一返回 null |

## reaper.events

REAPER 工程、对象、播放及窗口状态通知。Host state notifications; document teardown is handled by lifecycle.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.events.on(name, callback)` | `Promise<ReaWebDispose>` | 订阅宿主事件，返回异步取消订阅函数 |
| `reaper.events.off(name, callback)` | `Promise<void>` | 按原回调引用取消该事件的全部匹配订阅；不存在时无操作 |

## reaper.lifecycle

文档就绪、关闭、重载与资源清理通知。Document readiness and cleanup; edit grouping belongs to transaction.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.lifecycle.ready` | `Promise<Readonly<Capabilities>>` | 就绪属性，不能当函数调用；API 调用自动等待握手 |
| `reaper.lifecycle.on(name, callback)` | `Promise<ReaWebDispose>` | 订阅 `before-close`、`before-reload` 或 `cleanup`，均在文档销毁前运行 |

## reaper.debug

日志、错误诊断、开发工具和原生输出缓冲区调试设置。Logging, diagnostics, inspector and native output-buffer tuning.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.debug.log(...values)` | `Promise<boolean>` | 记录信息日志 |
| `reaper.debug.warn(...values)` | `Promise<boolean>` | 记录警告日志 |
| `reaper.debug.error(...values)` | `Promise<boolean>` | 记录错误日志 |
| `reaper.debug.inspect(value)` | `Promise<boolean>` | 记录支持循环引用的调试预览 |
| `reaper.debug.getLogs()` | `Promise<ReaWebLogEntry[]>` | 读取当前窗口最近日志 |
| `reaper.debug.getDiagnostics()` | `Promise<ReaWebDiagnostics>` | 读取后端、状态、错误和队列诊断 |
| `reaper.debug.openDevTools()` | `Promise<boolean>` | 请求显示 [DevTools](devtools.zh-CN.md)，macOS 原生控制不可用时返回 `DEVTOOLS_UNAVAILABLE` 错误 |

## reaper.fs

本地文件及目录数据读写。Local file/directory I/O; no clipboard methods.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.fs.openMedia(path)` | `Promise<{url, size, type, close}>` | 当前文档的只读媒体 URL，支持 GET、HEAD、Range 和释放 |
| `reaper.fs.readText(path)` | `Promise<string>` | 读取 UTF-8 文本 |
| `reaper.fs.writeText(path, text, options?)` | `Promise<{ path, bytes }>` | 写入 UTF-8 文本 |
| `reaper.fs.readBinary(path)` | `Promise<Uint8Array>` | 读取二进制字节 |
| `reaper.fs.openWrite(path, options?)` | `Promise<ReaWebFileWriter>` | Sequential chunked export with commit, abort and status |
| `reaper.fs.writeBinary(path, bytes, options?)` | `Promise<{ path, bytes }>` | 写入二进制字节 |
| `reaper.fs.readFile(path, options?)` | `Promise<string or Uint8Array>` | 按 encoding 读取；默认 utf8 |
| `reaper.fs.writeFile(path, data, options?)` | `Promise<{ path, bytes }>` | 按 encoding 写入；Uint8Array 必须指定 binary |
| `reaper.fs.getKnownFolder(name)` | `Promise<string \| null>` | 获取指定系统用户目录的绝对路径 |
| `reaper.fs.getKnownFolders(names?)` | `Promise<Record<string, string \| null>>` | 批量查询指定目录，默认返回全部 11 项 |
| `reaper.fs.moveFile(source, destination, options?)` | `Promise<{source,path,bytes}>` | 工作线程移动文件，默认不覆盖，支持跨卷 |
| `reaper.fs.stat(path)` | `Promise<ReaWebFileInfo>` | 查询文件或目录属性 |
| `reaper.fs.readDirectory(path, options?)` | `Promise<ReaWebDirectoryEntry[]>` | 列举目录，传入 `{versions:true}` 可获取文件变更标记 |
| `reaper.fs.readTextBatch(directory, names)` | `Promise<ReaWebTextResult[]>` | 同一目录批量读取 UTF-8 文件，最多 128 项，合计 4 MiB |
| `reaper.fs.makeDirectory(path, options?)` | `Promise<boolean>` | 创建目录，可设置 recursive |

## reaper.audio

音频元数据、波形、轨道电平及连续混音控制。Host audio helpers.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.audio.openSource(path)` | `Promise<ReaWebAudioSource>` | 打开可复用的原生音频源，按时间或输出帧位置分块读取 PCM |
| `reaper.audio.getFileInfo(path)` | `Promise<ReaWebAudioFileInfo>` | 读取音频元数据 |
| `reaper.audio.getWaveform(path, options?)` | `Promise<ReaWebWaveform>` | 读取各声道 min/max 波形包络 |
| `reaper.audio.getSelectedTrackRef()` | `Promise<ReaWebTrackRef \| null>` | 获取当前工程第一条选中轨道的 GUID 和工程 epoch，未选中时返回 null |
| `reaper.audio.getTrackMix(track)` | `Promise<{ name, volume }>` | 通过工程轨道引用读取名称和线性增益 |
| `reaper.audio.applyTrackGain(track, volume, undoLabel)` | `Promise<{ name, volume }>` | 通过当前工程的轨道引用设置线性增益，记录一步撤销并回读结果 |
| `reaper.audio.controlTransport(action)` | `Promise<null>` | 操作当前工程的走带，仅接受 `play`、`pause`、`stop` |
| `reaper.audio.getTrackMeter(track)` | `Promise<ReaWebTrackMeter>` | 接受上述工程轨道引用，读取各声道瞬时峰值及 dBFS |
| `reaper.audio.getFxRef(target)` | `Promise<ReaWebFxRef>` | 按轨道、FX 和可选 Take GUID 解析当前工程内的 FX |
| `reaper.audio.setFxParameterLatest(ref, index, normalized)` | `Promise<{ applied, superseded }>` | 合并同一 FX 参数的待写入值，支持 0–1 标准化值和托管撤销 |
| `reaper.audio.setTrackValueLatest(track, key, value)` | `Promise<{ applied, superseded }>` | 合并连续音量、声像、静音、Solo 写入；不会自动创建 Undo |

## reaper.clipboard

系统剪贴板数据读写，目前仅文本。OS clipboard I/O; text only at present.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.clipboard.readText()` | `Promise<string>` | 读取系统剪贴板文本 |
| `reaper.clipboard.writeText(text)` | `Promise<boolean>` | 写入系统剪贴板文本 |

## reaper.dragDrop

系统级文件／文本复制拖放。Native copy drag/drop; starting a drag requires holding the left mouse button.

接收原生 Drop 使用 `reaper.events.on('native-drop', callback)`，payload 为 files/text/x/y。Receive native drops through this event.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.dragDrop.startFiles(paths)` | `Promise<boolean>` | 发起 1–256 个本地文件的原生复制拖拽；取消返回 false |
| `reaper.dragDrop.startText(text)` | `Promise<boolean>` | 发起原生文本复制拖拽；取消返回 false |

## reaper.app

当前应用的身份、HTML 元数据和数据目录。Current App identity, metadata and data paths.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.app.getInfo()` | `Promise<ReaWebAppInfo>` | 一次获取应用身份、元数据、主入口与路径 |
| `reaper.app.getId()` | `Promise<string>` | 与现有存储隔离相同的稳定 App ID |
| `reaper.app.getName()` | `Promise<string>` | 主入口 application-name、标题或 JSFX desc，最后回退到目录名 |
| `reaper.app.getVersion()` | `Promise<string or null>` | HTML 的 reawebapi-version，缺省为 null |
| `reaper.app.getRootPath()` | `Promise<string>` | 本地入口／资源根目录的绝对路径 |
| `reaper.app.getDataPath()` | `Promise<string>` | 当前 App 专属数据目录，位于 REAPER 资源目录内 |

## reaper.system

运行环境能力发现及操作系统集成。Runtime capability discovery and OS integration.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.system.openExternal(url)` | `Promise<boolean>` | 由系统默认程序打开 http/https/mailto |
| `reaper.system.getCapabilities()` | `Promise<ReaWebCapabilities>` | 查询版本、命名空间和限制 |

| `reaper.system.getPlatform()` | `Promise<ReaWebPlatform>` | windows、macos 或 linux |
| `reaper.system.getArchitecture()` | `Promise<ReaWebArchitecture>` | 扩展进程架构：x64、arm64、x86、arm、unknown |
| `reaper.system.revealInFileManager(path)` | `Promise<boolean>` | 在文件管理器定位已有本地文件／目录；Linux 可能退回打开父目录 |

## reaper.transaction

托管 Undo 编辑分组。Managed Undo grouping; no database-style atomicity, rollback or isolation guarantee.

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.transaction.beginUndo(label)` | `Promise<string>` | 开始托管编辑手势，返回本页 token |
| `reaper.transaction.endUndo(token)` | `Promise<boolean>` | 结束托管编辑手势 |
| `reaper.transaction.withUndo(label, callback)` | `Promise<T>` | 执行回调并在 finally 结束 Undo，保留回调返回值 |

## 使用 / Usage

JavaScript 通过 `reaper.lifecycle.ready` 等待就绪，再调用标准 REAPER API 和 Runtime 接口。

Await `reaper.lifecycle.ready` before using REAPER APIs and Runtime services.

```js
await reaper.lifecycle.ready;
const track = await reaper.audio.getSelectedTrackRef();
if (track) {
  await reaper.transaction.withUndo("Set volume", async () => {
    await reaper.audio.setTrackValueLatest(track, "D_VOL", 0.5);
  });
}
await reaper.fs.writeText("settings.json", "{}", { overwrite: true });
const childId = await reaper.window.open("other/index.html");
```

`Size` / `Position` are the relevant fields of `ReaWebBounds` plus `mode` and `units`; `Capabilities` is `ReaWebCapabilities` plus `windowId` and `projectEpoch`. `string or null` / `string or Uint8Array` in the table denote unions; the declarations enforce overload-specific results. Except `reaper.lifecycle.ready`, every member is a method returning a Promise. Returned disposer functions also return Promises.

## reaper.stream

| API | 返回 / Result | 用途 |
| --- | --- | --- |
| `reaper.stream.open(name)` | `Promise<ReaWebStream>` | Attach a binary consumer. `latest()` reads local cached data |
| `reaper.stream.getDiagnostics()` | `Promise<object>` | Stream allocations, consumers and producer counters |
| `reaper.audio.openStream(kind, options)` | `Promise<ReaWebStream>` | PCM, FFT, Peak/RMS/LUFS or realtime waveform |
| `reaper.audio.resetMeter(name)` | `Promise<boolean>` | Queue reset of an owned built-in loudness analyzer |
| `reaper.audio.decodeMeter(data, channels)` | Object | Decode built-in Meter measurements with exact `bigint` clip counts |
| `reaper.fs.watch(path, callback, options)` | `Promise<ReaWebDispose>` | Native coalesced file/directory notifications |
| `reaper.clipboard.readBinary(format)` | `Promise<Uint8Array>` | Read a custom binary clipboard format |
| `reaper.clipboard.writeBinary(format, bytes)` | `Promise<boolean>` | Write a custom binary clipboard format |
| `reaper.system.getDevices()` | `Promise<ReaWebDevices>` | Active audio hardware and MIDI devices |
| `reaper.system.getDisplays()` | `Promise<ReaWebDisplay[]>` | Monitor bounds, work areas and effective DPI |
| `reaper.system.openMIDIInput(device)` | `Promise<ReaWebStream>` | Selected input or all inputs (-1) |
| `reaper.system.schedule(callback, options)` | `Promise<ReaWebDispose>` | One-shot or repeating native timer |

See [Native Streams](native-streams.md) for buffer layouts, limits and lifecycle.

`window.open` accepts `{hidden?: boolean}` since v0.3.8.15, defaults to visible startup, and still returns `Promise<number>`. Check `capabilities.runtime.window?.hiddenStart`. Lua adds `ReaWeb_OpenEx(path, optionsJson)` and `ReaWeb_Show(windowId)`. See [Hidden startup](host-api.md#hidden-startup) / [隐藏启动](host-api.zh-CN.md#隐藏启动).

v0.3.8.16 adds initial `{frameless?:boolean, resizable?:boolean}` to `window.open`. `getState()` / `windowstatechange` add `frameless`, `resizable`, `framelessActive`. Native drag regions use `data-reaweb-drag` / `data-reaweb-no-drag`. Public method counts are unchanged. See [Frameless windows](host-api.md#frameless-windows) / [无边框窗口](host-api.zh-CN.md#无边框窗口).

v0.3.8.18 adds creation-only `transparent?:boolean`, window state fields `transparent` / `transparentActive`, and `capabilities.runtime.window.transparency`. Transparent windows reject docking. Public method counts and the legacy native ABI are unchanged. See [Transparent windows](host-api.md#transparent-windows) / [透明窗口](host-api.zh-CN.md#透明窗口)。

Since v0.3.9.2, `window.setFrameless`, `window.setCornerRadius` and `fs.moveFile` are available. See the [appearance contract](host-api.md#runtime-appearance) and [file-move contract](runtime-api.md#file-moves).

## reaper.realtime

| Method | Returns | Purpose |
| --- | --- | --- |
| `reaper.realtime.subscribe(source, options?)` | `Promise<ReaWebRealtimeSubscription>` | Subscribe to transport, controls on 1–16 tracks, or 1–32 normalized parameters of one FX instance |
| `reaper.realtime.getCapabilities()` | `Promise<ReaWebRealtimeCapabilities>` | Query supported sources and rates; no sampling starts |
| `reaper.realtime.getDiagnostics()` | `Promise<ReaWebRealtimeDiagnostics>` | This window's subscriptions and shared sampling counters |

See [Realtime sources](realtime.md). This additive namespace does not change JSFX streams or frame events.

## reaper.native

| Method | Contract |
|---|---|
| `reaper.native.has(name)` | Current-document access and host availability. |
| `reaper.native.describe(name)` | SDK signature, parameter directions and restrictions. |
| `reaper.native.run(source, input?)` | Execute a JavaScript function body that calls SDK functions by name. The host invokes equivalent single calls directly. |
| `reaper.native.read(handle)` | Snapshot a readable document registration. |
| `reaper.native.release(handle)` | Release a document-owned resource or registration. |

## reaper.video

Project video through Native Frame Streams or native presentation surfaces. [English](video-preview.md) · [中文](video-preview.zh-CN.md).

| API | Result | Purpose |
| --- | --- | --- |
| `reaper.video.getCapabilities()` | `Promise<ReaWebVideoCapabilities>` | Backend compatibility, platform and profile limits |
| `reaper.video.getSourceInfo()` | `Promise<ReaWebVideoSourceInfo>` | Final frame dimensions, host format, project FPS, drop-frame timecode flag, color metadata and original-output budget |
| `reaper.video.openStream(options?)` | `Promise<ReaWebStream>` | Shared current-project RGBA8 or verified source-resolution I420 video |
| `reaper.video.openWorkerStream(worker, options?)` | `Promise<ReaWebWorkerVideoStream>` | WebView2 video with pixel ownership in a dedicated rendering worker |
| `reaper.video.openSurface(options?)` | `Promise<ReaWebVideoSurface>` | Shared D3D11 presentation on Windows and Metal presentation on macOS, without JavaScript pixel delivery |
| `reaper.video.getState()` | `Promise<ReaWebVideoState>` | Source, position, resolution and availability |
| `reaper.video.getDiagnostics()` | `Promise<ReaWebVideoDiagnostics>` | Frames, capture timing, drops and subscriptions |
