# Runtime API

`reaper.host` 保留 Lua Backend 路由。`reaper.host.service(name)` 访问具名原生服务。`reaper.events` 新增选轨、轨道、Transport、工程和时间线状态源。载荷、线程与生命周期契约见 [Native Service](native-services.zh-CN.md)。现有 Clipboard、Drag & Drop、Window/Dock/Focus、System 接口保持不变。

[Runtime API 完整清单 / Complete inventory](runtime-api-inventory.md) · [TypeScript](../runtime/runtime-api.d.ts)

[English](runtime-api.md) | **简体中文**

网页通过 `window.reaper` 的运行时命名空间访问宿主。 分发 `reaper.d.ts` 和 `runtime-api.d.ts`。

`capabilities.runtime.contract` 为 2，`capabilities.webRuntime.contract` 为 1。

等待 `reaper.lifecycle.ready` 完成握手，再调用运行时服务。

SDK 调用、原生 JavaScript 控制流和授权规则见 [Native API Bridge](native-api.zh-CN.md)。

18 个命名空间共 110 个方法和 1 个 Promise 属性，Host Service 代理另提供 `invoke/send/on/off`。`capabilities.runtime.reservedNamespaces` 为空数组。完整方法和类型见 [API 清单](runtime-api-inventory.md)。

使用 `transaction.withUndo` 为相关编辑创建一个撤销步骤。

`system.getCapabilities()` 与 `debug.getDiagnostics()` 新增 `webRuntime.crossOriginIsolation` 和 `webRuntime.browser`，等待当前文档缓存的能力探针。握手快照仍可能包含未检测的 `null` 字段。详见 [字段、错误与生命周期约定](frontend.zh-CN.md#app-级跨源隔离)。

## FS

`reaper.fs` 提供 `readText`、`writeText`、`readBinary`、`writeBinary`，以及支持 encoding 重载的 `readFile` / `writeFile`、`stat`、`readDirectory`、`makeDirectory`。文本使用 UTF-8，二进制使用 `Uint8Array`。写入可传 `{overwrite:true}`，默认拒绝覆盖已有文件；继续采用 worker 文件操作和 16 MiB 上限。剪贴板文本使用 `reaper.clipboard.readText()` / `reaper.clipboard.writeText(text)`。可通过 `reaper.system.openExternal(url)` 显式打开外部链接，普通外部导航同样交给系统默认程序。参见[导航行为](frontend.zh-CN.md#导航行为)。

v0.3.8.21 新增 `reaper.fs.openMedia(path)`，返回 `{url, size, type, close()}`，用于本地音频或视频的只读播放与跳转。文件通过有界流式读取提供，不经过二进制桥接复制。使用前检查 `capabilities.runtime.fs.mediaURLs`，不再使用时调用 `close()`。授权随文档导航、重载或关闭失效。限制与平台覆盖见[媒体访问文档](browser-media.md#native-media-paths-v03821)。

### 批量读取文本与检测文件变更

可用 `typeof reaper.fs.readTextBatch === 'function'` 判断宿主是否支持。单次最多读取同一目录下的 128 个 UTF-8 文件，文件名中不能包含路径分隔符或冒号。Windows 上以句点或空格结尾的文件名会返回 `INVALID_PATH`。多个目录请分组请求。有效目录传空数组会返回空数组。

```js
const names = ['config.json', 'cues.csv', 'subtitles.srt']
const results = await reaper.fs.readTextBatch('assets', names)
results.forEach((result, i) => {
  if (result.error !== undefined) console.warn(names[i], result.error)
  else console.log(names[i], result.text.length)
})
```

目录无效、名单类型错误或超过 128 项会导致整个请求失败。结果保留原始顺序和重复项。单个文件可返回 `INVALID_PATH`（包括符号链接）、`FILE_NOT_FOUND`、`FILE_ENCODING`、`FILE_IO` 或 `BUFFER_LIMIT`。工作线程按输入顺序预留最多 4 MiB 的源文件字节数。某一项超限后，后面较小的文件仍有机会读到。可用 `readText` 单独重试不超过 16 MiB 的文件。二进制文件请用 `readBinary`。

增量刷新可调用 `readDirectory(path, {versions:true})`。普通文件可能附带字符串 `version`，仅用于判断同一路径的标记是否相等。标记缺失或变化时重新读取文件，目录中已消失的条目应移出缓存。标记来自文件系统元数据，时间戳精度较低时可能漏掉变化。列目录和读文件之间仍可能发生修改，覆盖前请核对实际内容。

## Window

无边框 Linux 覆盖层允许边界超出显示器，以支持整屏覆盖时的边缘扩展。普通窗口保留原有边界限制。

Windows 和 macOS 新窗口在原生首帧准备完成后自动显示。等待期间 `getState().visible` 为 false，与 `reaper.lifecycle.ready` 独立。此时调用 `hide()` 会阻止自动显示，直到调用 `show()` 或 `focus()`。关闭窗口会取消待显示状态，包括生命周期清理期间。最终可见状态变化通过 `window-state-changed` 事件报告。Linux 保留 v0.3.8.10 的窗口显示行为，不设首帧等待阶段。

```js
await reaper.window.setSize(900, 700);
await reaper.window.setPosition(100, 100);
const size = await reaper.window.getSize();
const position = await reaper.window.getPosition();
await reaper.window.show();
await reaper.window.hide();
```

另有 `open(path)`、`openDev(url)`、`getState`、`setTitle`、`setIcon`、`setIconVisible`、`focus`、`setDocked`、`isDocked`、`setKeyboardCapture`、`setDawKeyboard`、`close`、`reload`。使用 `setDocked(true)` 停靠、`setDocked(false)` 取消停靠；返回实际停靠状态，取消停靠成功返回 false。创建新窗口返回窗口 ID，其余窗口控制针对当前调用页，不接收 ID。尺寸是包含边框的原生桌面窗口尺寸，坐标是屏幕坐标，返回 `units: 'native'`；不要当作网页 CSS 像素。后端和桌面缩放可能影响它们与 CSS 像素的比例。宽高允许 100–16384，位置允许 -1000000–1000000，系统会将窗口限制到可用屏幕区域。

使用 `await reaper.window.getMaxRefreshRate()` 查询窗口所在显示器在所有可用显示模式中的最高刷新率，单位为 Hz。系统无法提供显示模式时返回 `null`，包括 XWayland 环境。

返回的 `mode` 区分 `floating` 与 `docked`。Docker 布局由 REAPER 控制，停靠时 `setSize/setPosition` 报 `WINDOW_DOCKED`，不会修改 REAPER 主窗口。隐藏只作用于本页容器，显示时激活对应 Docker 标签。窗口支持标题、聚焦、停靠和位置保存。

Windows、macOS、Linux 的 WebView 右键菜单包含 **Dock <App> in Docker**（停靠时勾选）、**Reload**、**Find**、**Open DevTools** / **Hide DevTools**、**Float DevTools** / **Embed DevTools**、**Open HTML Folder** 和 **Close <App>**。DevTools 隐藏时禁用模式切换。包括 Inspect 在内的浏览器默认菜单项被隐藏，底层能力保持启用。页面的 `contextmenu` 处理和 `preventDefault()` 仍然有效。标题栏与 Docker 页签菜单使用相同操作和停靠状态。菜单使用窗口标题，无标题时使用应用名称。刷新和关闭沿用现有生命周期。Windows 标题栏系统菜单使用相同的应用名称和停靠状态。所有停靠入口与 `setDocked()` 共用逻辑，切换时保留当前文档。

**Open HTML Folder** 打开当前窗口所显示的本地 HTML 所在目录，包括通过 `reaper.window.open(path)` 打开的子页面。开发服务器 URL 没有本地目录映射。Windows/Linux 使用 Ctrl+R 刷新、Ctrl+F 查找，macOS 使用 Command+R、Command+F。DevTools 显示和隐藏菜单项标注 Ctrl+Shift+I，macOS 标注 Option+Command+I。macOS 也支持上述 Ctrl 组合键。Windows 的 Find 菜单项需要支持 Find API 的 WebView2 运行时。

### 窗口标题

原生窗口自动采用顶层页面的 HTML `<title>`，并跟随 `document.title` 的后续变化：

```html
<title>SendFlow</title>
```

```js
document.title = 'SendFlow — Mixer';
await reaper.window.setTitle('SendFlow'); // 显式覆盖原生窗口标题。
```

优先级为 `setTitle()` 显式设置、非空网页标题、应用名称。`instanceKey` 和命名窗口 `id` 不参与标题生成。网页标题缺失、移除或为空白时恢复回退名称。自动标题会移除 NUL 和首尾空白，超过 256 UTF-8 字节时在完整字符边界截断。

`setTitle()` 保留现有约定，接受 1–256 UTF-8 字节且不含 NUL 的字符串，返回 `Promise<boolean>`。显式设置在窗口存续期间优先于自动同步，重载和实例复用后仍保留，不修改 `document.title`。无效调用不改变标题或自动同步状态。关闭后重新打开会创建新的标题状态。自动更新为异步操作，适用于浮动窗口、Docker 标签和单标签浮动 Docker 标题栏，包括页面加载前已恢复保存的停靠状态的情况。后台标题更新不会切换当前标签。

### 窗口图标

在 `<head>` 中声明 favicon，Runtime 会自动同步到原生宿主窗口：

```html
<link rel="icon" type="image/svg+xml" href="logo.svg" sizes="any">
```

选择最后一个格式受支持且 `media` 匹配的 `rel="icon"` 声明，兼容 `rel="shortcut icon"`。声明、`<base href>` 或媒体查询变化时自动更新。移除所有有效声明后恢复默认窗口图标。页面初始没有声明时保留当前 Runtime 图标，不会自动探测 `/favicon.ico`。

支持 PNG、ICO、SVG。URL 没有对应扩展名时需声明 `type`。相对 URL 按 `document.baseURI` 解析，包括 `<base href>` 的影响。App 的 `reaweb:` URL、HTTP(S)、data 和 blob URL 通过浏览器 `fetch` 加载，遵循 CSP `connect-src` 和 CORS。加载失败保留当前图标，并在 Console 中报告警告。

需要显式覆盖时使用 `setIcon()`：

```js
await reaper.lifecycle.ready;
await reaper.window.setIcon('logo.svg');
```

`setIcon(path)` 设置当前宿主窗口的图标，成功返回 `true`。支持本地 `.png`、`.ico` 和 `.svg` 文件及绝对路径。相对路径按当前 App 根目录解析，即 `reaper.app.getRootPath()`。不接受 URL。文件上限为 4 MiB，解码后的位图尺寸上限为 4096 × 4096。

有效的 `setIcon()` 请求进入队列后，当前文档停止自动同步，即使随后文件加载失败也是如此。成功设置的覆盖在当前窗口会话中持续有效，包括重载和导航。没有成功的显式覆盖时，新文档恢复自动同步。无效文件不替换已应用的图标。较新的请求会取代尚未完成的旧请求，旧请求以 `ICON_SUPERSEDED` 拒绝。

两种方式共用相同的大小限制和原生渲染流程。Runtime 在窗口会话中保存源数据、渲染结果和显示状态，在 Dock/Undock、原生宿主或浮动窗口重建、页面重载后重新应用。图像在后台线程解码，SVG 按原生图标尺寸在内存中栅格化，DPI 变化时使用保留的源数据重新渲染，不生成临时图片。SVG 应自包含，文字需转换为路径。

```js
await reaper.window.setIconVisible(false);
await reaper.window.setIconVisible(true);
const { iconVisible } = await reaper.window.getState();
```

`setIconVisible(boolean)` 默认为 `true`，成功返回 `true`。隐藏时立即移除标题栏图标及其占位，包括默认启动图标，保留当前图标数据，无需 Dock/Undock。隐藏期间仍可更新图标，重新显示时恢复当前图标。显示设置在同一窗口会话的停靠切换、原生窗口重建和重载后保留。Windows 上退出全屏后会恢复标题栏图标及其显示设置。

Windows、macOS 和 Linux 的浮动 Docker 标题栏跟随当前 WebView 的图标和显示设置。切换到其他标签、取消停靠或关闭后，还原容器原有图标状态。嵌入 REAPER 主窗口的 Docker 保留 WebView 的图标配置，不更改 REAPER 主窗口图标。Windows 设置窗口大小图标。macOS 使用窗口的文档代理图标，不更改 REAPER 的应用或 Dock 图标。Linux 设置窗口图标，通过窗口装饰提示请求移除标题栏图标，图标及占位是否移除取决于桌面主题和窗口管理器。停靠标签文字的显示由 REAPER 控制。这些 API 不修改 HTML 中的 favicon 声明。

## Lifecycle

```js
const stop = await reaper.lifecycle.on('before-close', async () => {
  await reaper.fs.writeFile('settings.json', JSON.stringify(settings), {overwrite:true});
});
await reaper.lifecycle.on('cleanup', () => worker.terminate());
// 不再需要时：await stop();
```

支持 `before-close`、`before-reload`、`cleanup`，均在文档销毁前运行。回调收到 `{reason, timeoutMs}`，可以返回 Promise；相关 before-* 和 cleanup 回调会一起调用并并发等待，总等待上限 2000 ms；需要顺序执行的保存与释放应放在同一回调内。异常或超时不阻止宿主原有关闭/重载及原生资源清理。未注册生命周期监听器的应用直接关闭。

扩展关闭 API、窗口关闭按钮、同页原生导航/重载均接入通知。清理期间桥接仍可用于保存设置；完成或超时后，旧文档的请求、句柄、事件和音频任务失效。普通关闭和重载不能被应用否决。不要在清理回调内再次调用关闭或重载。

进程退出、崩溃或外部强制销毁无法保证异步保存。未经过正常通知的 `pagehide` 只尽力调用同步 cleanup，`reason` 为 `unload`、`timeoutMs` 为 0。重要状态应在正常操作过程中持续保存。宿主继续负责托管 Undo 和原生对象兜底清理。

## Events

事件名称依据握手返回的 `capabilities.events` 校验。未公布的名称返回 `UNKNOWN_EVENT`，缺少事件列表返回 `SCHEMA_MISMATCH`。`frame` 事件不提供初始快照或回放。参见[帧通道约定](host-api.zh-CN.md)。

```js
const stop = await reaper.events.on('track-added', event => console.log(event.guids));
await stop();
```

JavaScript 通过 `reaper.events.on` 订阅宿主事件。事件只用于更新界面，不是完整编辑历史；忙碌时同名通知可能合并，不能把 GUID 列表当作无遗漏的增量日志。

从 v0.3.9.63 起推荐使用小写连字符命名。兼容名称仍可用，并保留原有返回字段和行为。每个已订阅名称独立触发回调，也可独立取消。

| 事件 | 含义 |
| --- | --- |
| `track-added` / `track-deleted` | 当前工程轨道 GUID 集合的增减；初次扫描建立基线，不把已有轨道当作新增 |
| `track-selection-changed` | WebUI 收到工程代次、选中轨道数和修订号。`selectionchange` 和 `track-selected` 继续可用。外部客户端可用同名订阅 Native Monitor 数据。WebUI 的兼容名称 `trackSelectionChanged` 仍返回这份数据。 |
| `project-changed` | 当前工程变化时按需刷新 Item 或 Take 数据。回调返回工程代次和变更计数，不区分具体编辑的对象。 |
| `playback-state-changed` | 播放状态位变化，独立于连续播放位置更新 |
| `tempo-changed` | 当前主速度值变化；不表示整个速度图的逐标记差异 |
| `marker-changed` | REAPER 标记/区域原生通知，提示重新读取列表 |
| `fx-changed` | REAPER FX 链、参数等原生通知，提示刷新；不保证捕获每个插件内部状态变化 |
| `project-loaded` | 当前宿主检测到工程加载后的代次通知；普通标签切换继续使用 `project-changed` |
| `project-saved` | 观察到当前工程文件更新且工程变为已保存状态；排除仅 Undo 序列化及自动备份文件，不承诺每次保存恰好一条 |
| `theme-changed` | 当前主题颜色和 CSS 变量快照 |

原生通知只记录线程安全计数；读取 REAPER 状态和向页面分发均在主线程。没有可靠通知的部分使用按需、分段扫描。原生轨道选择通知和工程变更计数在每个主线程调度周期检查。轨道选择保留 100 ms 兜底检查，以覆盖没有原生通知的修改。其他状态扫描约 100 ms，主题约 500 ms。事件异步送达，实际延迟取决于宿主调度、扫描预算和 WebView 响应。轨道、工程加载和保存是变化通知，没有历史回放；其他事件可提供初始快照。页面关闭/重载会取消订阅，异步回调异常不会破坏其他监听器。

## Dialog and theme

```js
const path = await reaper.dialog.openFile({
  title: '选择音频', filters: [{name:'Audio', extensions:['wav','flac']}]
});
const destination = await reaper.dialog.saveFile({initialPath:'result.json'});
const directory = await reaper.dialog.selectFolder();
const restoreTheme = await reaper.theme.apply();
```

对话框复用官方 C++ SDK 的 `GetUserFileName`，使用 REAPER 提供的原生对话框。取消返回 `null`，错误拒绝 Promise；保存对话框只选择路径，不写文件。`initialPath` 交由 REAPER 对话框解释，建议使用绝对路径。筛选扩展名不带点，`*` 表示所有文件。旧宿主缺少该 API 时返回 `API_UNAVAILABLE`。

`reaper.theme.getColors()` 返回 `{available, colors, cssVariables}`，包括 background/text/highlight/panel/border。`reaper.theme.apply(element?)` 默认作用于根元素，跟随主题变化，取消函数恢复先前的内联 CSS 值。`reaper.events.on('theme-changed', callback)` 仅订阅，不应用样式；缺少主题 API 时提供可用的默认配色并标记 `available:false`。不会修改 REAPER 主题。

```css
body { background:var(--reaper-background); color:var(--reaper-text); }
button { border-color:var(--reaper-highlight); }
```

## Debug

`reaper.debug.log/warn/error(...values)` 写入 REAPER 控制台及本窗口日志，`inspect(object)` 记录有长度限制的对象快照，可处理循环引用。`getLogs()` 返回最近 200 项；`getDiagnostics()` 包含原生错误、请求 ID、文档代次、当前清理阶段和音频任务数。自动记录页面未捕获异常和未处理的 Promise 拒绝，不替换 `console`。

日志不上传到任何服务，也不默认记录全部 API 参数或音频数据。

`reaper.debug.openDevTools()` 在 Windows、macOS 和 Linux 上请求显示检查器。macOS 原生检查器控制不可用时以 `DEVTOOLS_UNAVAILABLE` 错误拒绝 Promise。快捷键、布局及 `getDiagnostics()` 的 `devtools` 字段见 [DevTools](devtools.zh-CN.md)。`startup` 计时点与仅供 JSFX 的 `jsfxObserver` 累计计数见[启动计时](devtools.zh-CN.md#启动计时)。

## Audio

```js
const info = await reaper.audio.getFileInfo('/path/to/audio.wav');
const waveform = await reaper.audio.getWaveform(info.path, {points:1024});
const track = await reaper.audio.getSelectedTrackRef();
const meter = track ? await reaper.audio.getTrackMeter(track) : null;
```

`getFileInfo` 返回 path、sampleRate、channels、bitDepth、duration、format。duration 单位是秒；压缩或其他无法可靠表达位深的格式返回 `bitDepth:null`。解码能力由运行中的 REAPER 决定，仅接受 1–32 声道的音频，不将 MIDI 文件当作音频。

`getWaveform` 支持 `{points, start, duration}`。points 为 1–8192，默认 1024；start 和 duration 单位为秒，默认覆盖全文件。返回完整文件信息及 start、rangeDuration、points、requestedPoints、peaksPerSecond、data。data 的每项是一条声道，含等长 `min/max` 数组，数值为线性幅度。

横坐标为 `start + i / peaksPerSecond`，依据返回的实际 `points` 绘制，不能假定总能返回请求数量。文件顶层 duration 仍是整个文件长度，rangeDuration 才是请求区间。空文件或越界区间报错。

音频任务持有独立 PCM source，不创建临时轨道或 Item，不编辑工程。所有 REAPER 调用留在主线程，峰值构建按 tick 分步推进，JSON 编码通过现有工作线程完成。同一运行时最多 8 个待处理音频任务，波形任务超时 120 秒；关闭/重载会释放 source 并结束峰值构建。单个 REAPER 解码/峰值调用不可抢占，慢磁盘或解码器仍可能影响主线程。

波形使用 REAPER 的峰值设施，宿主可能生成自己的 `.reapeaks` 文件。本版没有额外的 ReaWebAPI 波形缓存、LUFS、频谱、实时流、DSP 或批量分析系统。峰值不可用时明确报 `AUDIO_PEAKS_UNAVAILABLE`，不返回伪造的静音波形。

`getTrackMeter` 返回 channels、peak、peakDb；每声道为 REAPER 当前峰值，静音的 dB 值为 null。它不是 RMS/LUFS，也不是实时音频流。输入必须是本页有效轨道句柄，删除轨道后返回 `STALE_HANDLE`。错误还包括 `AUDIO_UNSUPPORTED`、`AUDIO_INVALID_DATA`、`AUDIO_TIMEOUT`、`FILE_NOT_FOUND`、`QUEUE_LIMIT`。

### 读取音频文件

`reaper.audio.openSource(path)` 打开本地音频文件，不创建轨道或媒体项。使用前检查 `capabilities.runtime.audio.fileSources`。返回的句柄包含与 `getFileInfo` 相同的文件信息。每个页面最多同时打开 4 个音频源，同一运行时最多 16 个。可用格式取决于 REAPER 已安装的解码器。解码在宿主主线程分步执行，取消操作在两次解码调用之间生效。定位精度、声道映射和重采样取决于解码器。这些方法适用于文件分析和处理。实时 FX 输入请继续使用已有音频流。

```js
const source = await reaper.audio.openSource('reference.wav');
try {
  const first = await source.readSamples({start: 1, frames: 1024, sampleRate: 48000, channels: 2});
  console.log(first.startFrame, first.frames, first.samples);

  let peak = 0;
  for await (const block of source.readChunks({startFrame: 0, chunkFrames: 4096})) {
    for (const sample of block.samples) peak = Math.max(peak, Math.abs(sample));
  }
  console.log(peak);
} finally {
  await source.close();
}
```

`source.readSamples(options)` 返回一个 `ReaWebAudioBlock`。起点可用 `start` 指定秒数，或用 `startFrame` 指定从 0 开始的输出帧位置，默认为第 0 帧。输出默认沿用源文件的采样率和声道数。可用 `sampleRate` 指定采样率（1–768000 的整数，单位为 Hz），用 `channels` 指定声道数（1–32）。每次默认读取一个最大块，最多包含 262144 个交错采样，立体声对应 131072 帧。请按返回的 `frames` 读取实际帧数。到达文件末尾时，返回的帧数可能少于请求值或为 0，且 `eof` 为 true。

`source.readChunks(options)` 返回异步迭代器。`frames` 限定总帧数，`chunkFrames` 限定每块的帧数。省略 `frames` 时读取至文件末尾。每次迭代请求一块，退出循环后句柄保持打开。每块包含独立的 `Float32Array`。用 `block.samples[i * block.channels + c]` 读取第 i 帧第 c 声道的采样。

`source.close()` 取消未完成的读取并释放解码器，可重复调用。重载或关闭页面也会释放该页面的句柄。向 `signal` 传入 `AbortSignal` 可单独取消读取，继续使用原句柄。取消时抛出 `AbortError`，错误码为 `AUDIO_ABORTED`。同一句柄同时发起第二次读取会返回 `AUDIO_BUSY`。独立读取多个位置时，请分别打开句柄。

## App 与系统信息

v0.3.10.19 新增 `reaper.app.getInfo()`，一次返回整个应用的元数据和路径。`getName()`、`getVersion()`、`getId()`、`getRootPath()` 和 `getDataPath()` 仍可单独调用，均返回 Promise。HTML 头部的所有字段均可省略。

```html
<head>
  <meta charset="utf-8">
  <meta name="application-name" content="My Mixer">
  <meta name="reawebapi-version" content="1.2.0">
  <meta name="author" content="Ada">
  <meta name="description" content="Track controls">
  <title>My Mixer · Tracks</title>
</head>
```

```js
await reaper.lifecycle.ready
const { id, name, version, author, description, type, entry, rootPath, dataPath } =
  await reaper.app.getInfo()
```

普通应用的 `name` 依次取主入口 `application-name`、静态 `<title>`、目录名。JSFX 使用文件头首条 `desc:` 或目录名。Runtime 读取 UTF-8 文件前 64 KiB，单个文本字段最多 1024 字节。`version` 采用 `N.N.N[-后缀]` 格式，最多 128 字节。缺失或无效的可选字段为 `null`。同一应用的窗口共享创建时的快照，全部关闭再打开后刷新。动态 `document.title` 只更新对应窗口的标题。

`type` 为 `ordinary`、`jsfx` 或 `dev`。`entry` 是相对主入口，开发服务器模式为 `null`。`rootPath` 是本地资源根目录的绝对路径，开发模式使用本地启动目录。Runtime 自动分配 `id`，开发模式按 URL 识别。详见[复制、移动和升级](frontend.zh-CN.md#资源来源与存储)。

`getDataPath()` 返回自动创建的 `<REAPER resource>/ReaWebAPI/Apps/<appId>/Data`，用于配置、缓存和状态，不放在资源目录或浏览器缓存内。返回本机绝对路径，不保证末尾分隔符。例如：`await reaper.fs.writeText((await reaper.app.getDataPath()) + '/settings.json', '{}', {overwrite:true})`。创建目录失败报 `APP_DATA_UNAVAILABLE`，后续读写沿用文件 API 错误。可信 App 仍可访问其他本地路径，这不是权限沙箱。

`system.getPlatform()` 返回 windows、macos、linux；`getArchitecture()` 返回运行扩展的进程架构 x64、arm64、x86、arm 或 unknown，包括模拟运行时的进程架构。`revealInFileManager(path)` 接受已有本地文件或目录，相对路径基于入口目录。Windows Explorer／macOS Finder 定位目标；Linux 使用 FileManager1 ShowItems，不可用时退回打开父目录。系统接受请求返回 true，不代表文件管理器界面已加载完成。错误包括 `INVALID_PATH`、`FILE_NOT_FOUND`、`REVEAL_FAILED`。

## 原生拖放与取消订阅

统一使用大小写明确的 **`reaper.dragDrop`**，不提供 `dragdrop` 别名。`startFiles(paths)` 发起 1–256 个已有普通文件的原生复制拖拽，相对路径基于入口目录，重复路径去重。`startText(text)` 发起非空文本拖拽，上限 16 MiB UTF-8，不允许 NUL。两者返回 Promise：目标接受复制为 true，取消／拒绝为 false；接受不等于目标已导入或解码成功。不会移动或删除源文件，也不自动向 REAPER 工程插入 Item。

应在 pointerdown／mousedown 中调用，且左键仍按住；预先完成文件选择，不要等到 click 后才调用。没有手势报 `DRAG_GESTURE_REQUIRED`；同一运行时一次只允许一个原生拖拽（`DRAG_BUSY`）。关闭销毁拖拽源，重载使旧页面的 Promise 失效。后端失败报 `DRAG_FAILED`／`HOST_UNAVAILABLE`。

```js
button.addEventListener('pointerdown', event => {
  if (event.button !== 0) return;
  event.preventDefault();
  reaper.dragDrop.startFiles([selectedAudioPath]).catch(error => reaper.debug.error(error));
});
const dropped = payload => console.log(payload.files, payload.text, payload.x, payload.y);
const dispose = await reaper.events.on('native-drop', dropped);
await reaper.events.off('native-drop', dropped);
await dispose(); // off 后仍可安全调用
```

`reaper.events.on('native-drop', callback)` 返回异步 disposer。统一 payload 为 `{files:string[], text:string, x:number, y:number}`；files 是绝对本机路径，接收时允许目录；text 无文本时为空字符串；x/y 是视口 CSS 坐标。不读取文件内容。系统／REAPER 拖拽源必须提供标准文件或文本数据，不解析 REAPER 专有对象格式。有订阅时捕获原生 Drop，无订阅时保留普通 WebView DOM 拖放。Drop 不合并、不提供初始快照、不回放；关闭／重载清理订阅。Windows 需要支持原生附加文件对象的 WebView2，旧版不支持时订阅报 `HOST_UNAVAILABLE`。

`events.off(name, callback)` 返回 `Promise<void>`，移除该事件名下原回调引用的全部匹配订阅，包括尚未注册完成的订阅；其他回调不受影响。未订阅时无操作，已在执行的回调不会被中断。`events.on()` 返回的 disposer 可单独取消订阅。`debug.log` 使用 info 日志级别。

## HTML 入口校验与示例

在源码目录运行 `python tools/validate_app.py examples/runtime-features/runtime-demo/index.html`，或在 SDK 内运行 `python tools/validate_app.py runtime-demo/index.html`。工具只读检查本地 HTML 或 HTM 入口与静态元数据，不启动应用。每个字段取首个有效值，合并连续的 ASCII 空白，保留 `&nbsp;` 表示的不间断空格。可选元数据无效时，命令行给出警告并按运行时规则回退。入口无效时检查失败。请只运行可信代码。

运行 [Runtime Studio](../examples/runtime-features/runtime-demo/index.html) 对应目录的 `reawebapi-runtime-demo.lua` 可体验窗口、事件、主题、对话框、音频波形、手动电平、诊断和清理状态保存。示例不需要构建。

## Host 消息

`reaper.host.send(message)` 返回 `Promise<boolean>`。字符串原样发送，其他 JSON 值先序列化，再进入当前窗口的 Lua 接收队列。原生错误和队列溢出会拒绝 Promise。Lua 发来的文本通过现有事件 API 接收：

```js
await reaper.events.on('message', text => {
  const state = JSON.parse(text);
  render(state);
});
await reaper.host.send({ type: 'setVolume', value: 0.5 });
```

消息保持 FIFO，不合并、不提供初始快照、不回放。队列归当前文档所有，关闭或重载时清空。单条消息最多 1 MiB UTF-8，每方向最多 256 条，窗口双向合计最多 16 MiB。参见 [Lua 契约](host-api.zh-CN.md#lua-消息桥接)与 [Lua 后端示例](../examples/backends/lua-backend/README.md)。纯 JavaScript 的 Runtime 开发方式保持可用。

Native Streams and platform additions: [English](native-streams.md) · [中文](native-streams.zh-CN.md).

`reaper.window.open(path, {hidden:true})` 预加载新的子窗口。`show()` 显示但不强制聚焦，`focus()` 显示并聚焦，返回类型保持不变。能力检测、Dock 恢复和就绪语义参见[隐藏启动](host-api.zh-CN.md#隐藏启动)。

`window.open(path, options?)` 还接受初始 `frameless` 和 `resizable` 配置。`getState()` 与 `window-state-changed` 返回这两个配置及 `framelessActive`，原生拖动区、能力检测和 Docker 行为见[无边框窗口](host-api.zh-CN.md#无边框窗口)。

`window.open(path, {transparent:true})` 请求仅在创建时生效的桌面 Alpha。窗口状态包含 `transparent` 与 `transparentActive`。创建前可检查 `capabilities.runtime.window.transparency`，原生要求、失败处理及 Dock 持久化规则见[透明窗口](host-api.zh-CN.md#透明窗口)。

## 系统用户目录

从 v0.3.10.18 起，`reaper.fs` 可在文件工作线程查询用户目录。每项返回绝对路径，未配置、已禁用或不可用的目录返回 `null`。查询不会创建目录，也不保证有写入权限。

```javascript
const desktop = await reaper.fs.getKnownFolder('desktop');
const { documents, downloads } = await reaper.fs.getKnownFolders(['documents', 'downloads']);
const all = await reaper.fs.getKnownFolders();
```

支持 `desktop`、`documents`、`downloads`、`music`、`pictures`、`videos`、`home`、`temp`、`appData`、`localAppData` 和 `cache`，名称区分大小写。批量查询只发送一次请求，重复项自动合并，空数组返回 `{}`。参数格式错误或目录名未知时返回 `INVALID_ARGUMENT` 错误。

Windows 遵循系统目录重定向，`appData` 为漫游数据目录，`localAppData` 和 `cache` 共用本地数据目录。macOS 的两个数据目录均指向 Application Support，缓存指向 Caches。Linux 从 XDG 的 `user-dirs.dirs` 读取前六个用户目录，两个数据目录均使用 `XDG_DATA_HOME`，缓存使用 `XDG_CACHE_HOME`，未设置时采用 XDG 默认值。

## 移动文件

v0.3.9.2 起，`fs.moveFile(source, destination, {overwrite?:boolean})` 在文件工作线程执行，返回 `{source, path, bytes}`。源与目标路径均可独立使用相对入口目录的路径或绝对本地文件路径。目标必须包含文件名，父目录必须存在。不接受目录、URL、NUL 或末级符号链接。目标已存在时需显式设置 `overwrite:true`。源与目标为同一文件时不执行移动。

同卷使用原生重命名或链接后删除，不复制文件内容。跨卷先在目标卷暂存完整副本，再发布目标并删除源文件，整个过程不保证原子性。发布后删除源文件失败时返回 `FILE_MOVE_PARTIAL`，此时可能保留两份文件。不受桥接读写的 16 MiB 限制。移动过程中调用方应避免并发写入源文件。

```javascript
const source = await reaper.dialog.openFile();
const destination = source && await reaper.dialog.saveFile();
if (source && destination) await reaper.fs.moveFile(source, destination);
```

## Space 路由

普通 App 和 JSFX Web UI 均使用 `reaper.window.setDawKeyboard(boolean)` 动态设置当前窗口，通过 `getState().dawKeyboard` 读取当前状态。无需为控件分别设置，不影响其他窗口，也不修改 `setKeyboardCapture`。

| 页面类型 | 初始配置 | 未配置默认值 |
| --- | --- | --- |
| 普通 App | 启动选项 `dawKeyboard` | `false` |
| JSFX Web UI | 关联 JSON 的 `JSFX_WebUI.dawKeyboard` | `true` |

普通窗口通过 `ReaWeb_OpenEx` 或 `reaper.window.open` 传入 `dawKeyboard: true`。仅接受布尔值。JSFX 在[关联 JSON](jsfx-webui.zh-CN.md#启动设置) 的 `JSFX_WebUI` 下设置 `dawKeyboard`、`crossOriginIsolation` 和 `videoHighRefreshRate`。

```js
await reaper.lifecycle.ready;
// 可选：覆盖启动时的初始值，仅影响当前页面。
await reaper.window.setDawKeyboard(true);
const enabled = (await reaper.window.getState()).dawKeyboard;
```

普通窗口导航或重载时恢复启动选项，JSFX 重新读取关联 JSON。初始状态在 `lifecycle.ready` 完成前生效。运行时覆盖不回写配置。JSFX 编辑器缓存复用同一页面时保留当前覆盖，页面重载才恢复配置。关联缺失或无效时，JSFX 重载握手返回 `JSFX_ASSOCIATION_INVALID`。

启用后，非编辑区域的无修饰 Space 使用 REAPER 主区当前快捷键绑定。输入框、textarea、contenteditable、开放或封闭 Shadow DOM 中的编辑控件及 IME 组合输入保留网页行为。其他按键和带修饰键的新按键保持原有处理。按住 Space 时保持首次按下的归属，失焦或关闭开关会释放宿主按键。

## Realtime 订阅

`reaper.realtime` 提供播放状态、轨道控制和 FX 参数的只读订阅，请求频率最高 120 Hz。调度、时间戳和清理约定见 [Realtime 数据源](realtime.zh-CN.md)。 网页可用 `reaper.audio.getFxRef()` 和 `reaper.audio.setFxParameterLatest()` 写入 FX 参数。

创建选项 `layer`、`mouseMode`、`mouseRegions` 及当前窗口接口 `setMouseMode`、`setMouseRegions` 控制[覆盖层与原生鼠标穿透](window-overlay.zh-CN.md)。

独立 App 可通过 `window.setShortcutRouting(true)` 启用 Main 快捷键路由。Lua 使用 `ReaWeb_SetShortcutRouting(id, enabled)`。默认状态和文本／IME 规则见[覆盖层键盘路由](window-overlay.zh-CN.md)。

## 工程视频

`reaper.video` 通过 Native Streams 提供共享工程视频帧。仅支持已验证的 REAPER 构建。安装、API、绘制和平台限制见[视频预览](video-preview.zh-CN.md)。

## 分块文件导出

`fs.openWrite(path, options?)` 提供顺序写入、提交、取消和状态查询，每块最多 1 MiB，每文件最多 64 GiB。现有整值文件接口仍为 16 MiB。参见[文件导出契约](file-export.zh-CN.md)。
