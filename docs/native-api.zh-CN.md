# Native API Bridge

从 REAPER 调用 `reaper.ReaWeb_Open(path)` 打开本地 HTML。本地 Web 和 JSFX WebUI 默认获得全部 Native 权限，包括宿主文件和动作权限。页面通过 `reaper.native.run()` 调用 SDK。

`ReaWeb_GrantNative(path, access)` 可限制规范路径对应的本地入口，设置持续至 REAPER 退出。读取、写入和执行 JavaScript 的权限位分别为 1、2、4。非零授权必须包含读取。传 0 禁用 Native，传 32767 恢复默认权限。页面打开的新窗口以调用方当时的权限为上限。重载保留窗口权限，旧文档的句柄失效。开发服务器页面无法使用页面内的 Native 接口。外部客户端通过 Token 认证后，通过独立的 [WebSocket 或 HTTP 协议](external-native-protocol.zh-CN.md) 调用同一个 C++ Bridge。

本地 Web 和 JSFX WebUI 支持通过 `iframe` 和 `object` 嵌入同一应用内的文件。同源子页面可通过 `parent.reaper.native` 调用接口，共用父窗口的权限和句柄。跨源 HTTP(S) 子页面无法访问桥接。能否显示嵌入内容仍取决于页面自身的内容安全策略、目标站点的嵌入政策和平台 WebView。PDF 等文档需要 WebView 提供对应的渲染能力。

```html
<iframe src="./settings.html" title="轨道设置"></iframe>
<object data="./signal-flow.svg" type="image/svg+xml"></object>
```

可选授权位为工程序列化状态读取（8）、宿主界面设置（16）、摇杆输入（32）、入口目录内的媒体快照（64）、硬件 MIDI 音符（128）、宿主动作（256）、共享设备与配置（512）、工程文件 I/O（1024）、共享脚本与渲染诊断（2048）、宿主文件路径和媒体解码器（4096）、完整 MIDI 消息（8192）、共享扩展命名空间与配置字符串（16384）。修改界面和发送硬件音符还需要写权限。缩减授权会使现有文档资源失效。`describe()` 的 `extraGrant`、`constraint`、`sdkLine` 分别给出额外授权、支持的调用模式和头文件声明行号。

宿主 UI 授权允许直接打开 REAPER 原生对话框。`GetUserInputs` 的第 4 个参数为初始值，第 5 个参数为缓冲容量，返回的文本位于 `out.retvals_csv`。动作授权允许执行已安装的动作、脚本和自定义命令。工程文件 I/O 授权允许导入媒体、保存工程和替换对象状态块。工程变更会使已排队的旧请求和现有对象句柄失效。等待交互期间保留取消和撤权检查，每次交互会计入最多 1 ms 的同步宿主时间，其余等待时长单独处理。`reaper.native.release(handle)` 和 `run()` 内的 `release(handle)` 可提前释放文档拥有的资源。

旧版 `GetSetTrackState*`、`GetSetItemState*` 和 `GetSetEnvelopeState*` 可将状态读入以 NUL 字节开头的文档缓冲区。输入非空状态块需要写权限和工程文件 I/O 授权。

`SetItemStateChunk` 使用宿主交互时限加载媒体项状态，宿主完成后返回 SDK 结果。
`DeleteTrackMediaItem` 同样使用宿主交互时限同步删除媒体项，包括含嵌套媒体源的媒体项。

`GetSetMediaTrackInfo` 接受 `C_LANEPLAYS:0` 等带编号的固定分轨播放属性，以及布尔属性 `B_HEIGHTLOCK`。锁定轨道高度前先设置 `I_HEIGHTOVERRIDE`。

`GetSetProjectNotes` 读取时使用字节容量，写入时忽略该值。写入可传 UTF-8 文本或以 NUL 结尾的文档缓冲区。读取至少 256 KiB 的备注时返回缓冲区句柄。

没有宿主文件授权时，`image_resolve_fn`、`resolve_fn` 和 `resolve_fn2` 先验证完整路径位于入口目录，再按指定容量写入。容量包含结尾的 NUL 字节。`resolve_fn2` 使用可选搜索目录时需要宿主文件授权。

原生回调在 C++ 中执行。音频钩子提供音频块统计，OSC 回调收集有界数据包，screenset 回调保存和恢复字节数据。使用 `reaper.native.read(handle)` 或在 `run()` 内使用 `read(handle)` 读取回调数据与试听状态。宿主确认停止试听后才释放相应的源引用。

`DuplicateCustomizableMenu` 在 `out.destmenu` 返回文档持有的菜单。用 `read(handle)` 读取嵌套结构，普通项包含 `command`，子菜单包含 `children`。用完后释放副本。

`AddCustomizableMenu(id, null, null, false)` 用文档范围内的标识符注册上下文菜单。拥有共享状态权限时，传入 `{id, scope:'host'}` 可保留 SDK 标识并使用宿主的注册容量。`kbd_reprocessMenu(menu, section)` 按指定动作分区刷新菜单命令的快捷键文字，包括子菜单中的命令。

通过 `GetSetMediaItemTakeInfo` 写入带类型的频谱属性时，返回写入后的 SDK 值。布尔属性接收并返回布尔值。读取即执行的频谱命令每次调用只执行一次。

`plugin_register('csurf_inst', 'stats')` 注册文档持有的控制面。向 `CSurf_Set*` 广播的 `ignoresurf` 传入此句柄可排除该控制面，传 `null` 则通知所有控制面。`read(handle)` 返回各事件的次数和最近值。`playstate` 的位值 1、2、4 分别表示播放、暂停和录音。可用 `plugin_register('-csurf_inst', handle)` 或 `reaper.native.release(handle)` 移除控制面。用 `{nativeSurface: id}` 也可注册已按 `REAWEB_NATIVE_CONTROL_SURFACE` 发布的空闲 `IReaperControlSurface`。注销前会保留对提供者的引用。

已安装的原生扩展可通过 `reaweb_native_objects.h` 中的 `ReaWeb_PublishNativeObject` 发布自身已注册的控制面、可停靠窗口或字体。拥有原生注册权限时，`ignoresurf` 可传入 `{nativeSurface:id}`。拥有原生 UI 权限时，`DockWindowAdd`、`DockWindowAddEx` 和 `DockWindowRemove` 可传入 `{nativeWindow:id}`。对象由扩展持有，注销或销毁前须在 REAPER 主线程撤销发布。

`CreateLocalOscHandler(null, 'queue')` 创建文档持有的处理器，可向 REAPER 发送 OSC 并接收宿主反馈。`read(handle)` 最多读取并清空 16 个数据包，每包最多 1024 字节。`DestroyLocalOscHandler(handle)` 关闭处理器，原句柄随即失效。

`CreateLocalOscHandler(null, {nativeOscReceiver:id})` 安装原生扩展发布的 C++ 回调及其上下文。`Audio_RegHardwareHook(true, {nativeAudioHook:id})` 安装已发布的 SDK 音频钩子，回调在 REAPER 实时音频线程执行。用 `Audio_RegHardwareHook(false, handle)` 移除。

`screenset_registerNew` 和 `screenset_register` 都接受 `(id, {nativeScreenset:provider}, null)`，通过类型化 ABI 调用已发布的 C++ 回调。文档释放注册后，原生扩展可撤销发布。

`plugin_register('hookpostcommand', {nativePostCommand:id})` 注册原生动作完成回调。用 `plugin_register('-hookpostcommand', handle)` 注销，或释放注册句柄。拥有宿主配置权限时，`plugin_getapi({name, mode:'present'})` 返回宿主或原生扩展是否仍导出指定符号。

`plugin_getapi({name, mode: 'invoke', args})` 调用已绑定的 SDK 函数或当前文档注册且仍有效的导出。调用 SDK 函数的别名时，通过 `sdkName` 指定已绑定的函数名，两个名称必须解析到同一有效地址。调用其他导出时，传入已发布 `ReaWeb_NativeApi` 的 `provider`，声明地址须与当前符号一致。查询和调用均原样传递 UTF-8 符号名称。调用需要宿主配置、原生注册和 Native 写权限。已发布的提供者使用同步 UTF-8 JSON，单方向上限为 64 KiB。

用 `plugin_register('API_' + name, {nativeApi:id})` 注册已发布的声明。该操作需要宿主配置、原生注册和 Native 写权限。名称须尚未使用，按原样传递 UTF-8，最长 128 字节。用 `plugin_register('-API_' + name, handle)` 注销，或释放注册句柄。桥接在注册期间保留原生发布者。

拥有共享状态权限时，可用 `plugin_register('command_id', {id, scope:'host'})` 按原样注册字母数字 ID。查询时使用 `'command_id_lookup'` 和同一描述符。标识在 REAPER 会话内有效。

`plugin_register('hookpostcommand2', {nativePostCommand2:id})` 注册已发布的 `ReaWeb_NativePostCommand2` 回调。原生回调接收 SDK 动作上下文，动作分区、窗口和工程指针只在回调期间借用。用 `plugin_register('-hookpostcommand2', handle)` 注销，或释放注册句柄。

`plugin_register('timer', {nativeTimer:id})` 在 REAPER 主线程注册已发布的 `ReaWeb_NativeTimer`。用 `plugin_register('-timer', handle)` 注销，或释放注册句柄。注销后，提供方可以撤回发布。

`project_config_extension_t` 可按 `REAWEB_NATIVE_PROJECT_CONFIG` 发布。用 `plugin_register('projectconfig', {nativeProjectConfig:id})` 注册 REAPER 的原生工程状态回调。撤回前先用 `plugin_register('-projectconfig', handle)` 注销，或释放注册句柄。

`plugin_register('hookcommand', {nativeActionHook:id})` 在主动作分区执行动作前调用已发布的 `ReaWeb_NativeActionHook`。回调接收 SDK 动作编号和标志，返回 true 消费动作，返回 false 继续正常派发。用 `plugin_register('-hookcommand', handle)` 注销，或释放注册句柄。

用 `'<hookcommand'` 注册可将回调置于宿主动作钩子列表首位。注销仍使用 `'-hookcommand'`。

`plugin_register('hookcommand2', {nativeActionHook2:id})` 注册已发布的 `ReaWeb_NativeActionHook2`。回调接收 SDK 动作分区、动作编号、数值、硬件值、相对模式和窗口参数。返回 true 消费动作。用 `'<hookcommand2'` 可注册到列表首位。用 `plugin_register('-hookcommand2', handle)` 注销，或释放注册句柄。

`plugin_register('toggleaction', {nativeToggleAction:id})` 注册已发布的 `ReaWeb_NativeToggleAction`。未处理的动作返回 `-1`，关闭返回 `0`，开启返回 `1`。用 `plugin_register('-toggleaction', handle)` 注销，或释放注册句柄。

原生扩展可将 `ReaWeb_NativeCustomMenuHook` 按 `REAWEB_NATIVE_CUSTOM_MENU_HOOK` 发布。具备 Native 注册和宿主界面权限时，用 `plugin_register('hookcustommenu', {nativeCustomMenuHook:id})` 注册。REAPER 在菜单初始化时传入标志 `0`，显示前传入标志 `1`。菜单指针仅在回调期间有效。用 `plugin_register('-hookcustommenu', handle)` 注销，或在撤回提供者前释放注册句柄。

原生扩展可将 `ReaWeb_NativeToolbarIconMap` 按 `REAWEB_NATIVE_TOOLBAR_ICON_MAP` 发布。具备 Native 注册和宿主界面权限时，用 `plugin_register('toolbar_icon_map', {nativeToolbarIconMap:id})` 注册。回调接收工具栏名称、动作 ID 和状态，返回生命周期稳定的图标名，或返回 null 保留默认图标。撤回提供者前，用 `plugin_register('-toolbar_icon_map', handle)` 注销或释放注册句柄。

原生扩展可将 `ReaWeb_NativeUpdateHook` 按 `REAWEB_NATIVE_UPDATE_HOOK` 发布，再用 `plugin_register('on_update_hooks', {nativeUpdateHook:id})` 注册。REAPER 在主线程更新时间线时调用原生回调。撤回提供者前，用 `plugin_register('-on_update_hooks', handle)` 注销或释放注册句柄。

原生扩展可将 `ReaWeb_NativeWindowInfo` 按 `REAWEB_NATIVE_WINDOW_INFO` 发布，再用 `plugin_register('hwnd_info', {nativeWindowInfo:id})` 注册。回调采用 SDK 的双参数 ABI。撤回提供者前，用 `plugin_register('-hwnd_info', handle)` 注销或释放句柄。

`plugin_register('gaccel', {nativeAccelerator:id})` 安装已发布的 SDK `gaccel_register_t`。全局快捷键使用 `gaccel_global` 或 `gaccel_globaltext`。用 `plugin_register('-gaccel', handle)` 注销，或释放注册句柄。

具备 Native 注册和宿主文件权限时，`plugin_register('file_in_project_ex', {path, project})` 可在指定的已打开工程中添加文件引用。`project` 须为显式句柄，路径写法和分隔符应与 REAPER 使用的一致。结果包含 SDK 的 `returnValue` 和 `out.registration`。每次成功调用持有一条引用。用 `plugin_register('-file_in_project_ex', registration)` 注销或释放句柄。关闭或重载工程后，该工程的引用失效。

`SendLocalOscMessage(handler, packet, length)` 可传字节数组、包含 NUL 分隔符的 UTF-8 字符串，或 `{buffer, offset}` 指定的范围。`length` 按字节计。没有参数的 OSC 消息可省略类型标签。字符串的 NUL 终止字节之后至下一个四字节边界为填充。完整消息的参数之后可带按四字节对齐的尾部数据。调用受通用消息大小和 16 MiB 文档缓冲区预算约束。报文是否生效由 REAPER 决定。

发送嵌套的即时 bundle 时，可把第二个参数设为 `{mode: 'immediateBundle', data: packet}`。各层 bundle 的 OSC 时间标签必须为 1。桥接先校验完整报文，再按报文顺序发送其中的消息。每条消息占用一次任务 SDK 调用额度。默认模式无独立嵌套层数限制，报文最多 16 MiB，保留报文和时间标签，并一次交给 REAPER。

使用 `CreateMIDIInput(device)` 或 `CreateMIDIOutput(device, streamMode, delay)` 打开设备。输入或输出设备编号越界时返回 `null`。REAPER 建议使用未在 MIDI 首选项中打开的设备。流式输出打开时传入非空延迟后，可用 `method(output, 'SetStreamDelay', delay)` 更新延迟并取得原值，单位为 0.01 毫秒。使用 `BeginBlock` 和 `EndBlock` 执行定时发送。用完后释放设备句柄。

桥接将已分配的延迟槽保留到进程结束，以兼容驱动异步销毁。每次加载扩展最多分配 4,096 个槽。

未授予宿主文件访问时，文件型 PCM 源接受最大 64 MiB 的 RIFF/WAVE 文件，支持 8、16、24、32 位整数 PCM 及 32、64 位 IEEE 浮点，包括对应的可扩展 WAV 子格式。浮点采样必须是有限数。私有快照保留音频格式并跳过附加 RIFF 数据块。PNG 快照接受最多 2 MiB、512 × 512 像素的 8 位 RGB/RGBA 图像数据。快照模式下读取高分辨率峰值要求 WAV 不超过 250 ms。

`reaper.native.has(name)` 检查宿主导出和该 SDK 函数所需的权限。`describe(name)` 返回 SDK 签名、参数方向、属性键、数值写入范围和不可用原因。`runAvailable` 还检查 `run()` 所需的执行权限。离线手册按名称列出全部 SDK 函数及排除依据，平台包中的 `ReaWebAPI/native-api.json` 包含生成的 SDK 清单。

在 `run()` 函数体内使用官方 SDK 函数名和参数顺序。无参函数使用 `()`，工程参数 0 表示当前工程。对象返回值为当前文档持有的不透明句柄或 null。切换工程、删除对象或更换文档后，原句柄失效。每个文档在当前工程中最多保留 4096 个对象身份。`EnumProjects(-1, null, capacity)` 可取得当前工程句柄。`inout` 参数传对应 SDK 类型的初值，`out` 指针传 null，字符串输出缓冲区的下一参数为包含结尾 NUL 的字节容量，文本容量最多为 262144 字节。标量直接返回，void 返回 null，含输出参数的结果为 `{returnValue, out}`。64 位有符号整数表示为 `{int64: "十进制字符串"}`。

`ValidatePtr` 和 `ValidatePtr2` 对空值、失效的对象句柄或类型不符的对象句柄返回 `false`。`ValidatePtr2` 的工程参数可传 `0`、`null` 或有效的工程句柄。前两者表示当前工程。对从 take 借用的 `PCM_source*`，桥接在所属工程校验源的有效期，SDK 按调用参数指定的工程执行查询。

`GetMediaItemInfo_Value`、`GetMediaItemTakeInfo_Value`、`GetMediaTrackInfo_Value` 和 `GetTrackSendInfo_Value` 读取 `P_TRACK`、`P_SOURCE`、`P_DESTTRACK` 等官方对象属性时返回对应类型的句柄或 `null`。数值属性仍返回数字。`P_SOURCE` 返回从 take 借用的源。

SDK 注册表从官方头文件生成，按宿主导出和语义约束决定能否调用。`exclusionCode` 和 `exclusionDetail` 给出静态排除依据。`writeWhen` 表示切换到写模式的布尔参数索引，从 0 起算。

`describe()` 中标记 `omitOutput` 的参数可传 `{omit: true}`，向 SDK 转发空指针，该字段返回 `null`。单独传 `null` 仍会分配输出位置。`CountProjectMarkers` 可分别省略标记数和区域数，返回值仍为两者总数。传 `null` 和容量 `0` 可省略 `EnumProjExtState` 的任一文本输出，或省略 `EnumProjects` 的文件名。`EnumProjExtState` 的键和值也可写入与指定容量一致的文档缓冲区。`CountTracks(null)` 也可读取当前工程的轨道数。

`EnumProjectMarkers`、`EnumProjectMarkers2`、`EnumProjectMarkers3`、`GetLastMarkerAndCurRegion`、`GetTempoTimeSigMarker`、`Envelope_Evaluate`、`Envelope_GetParentTake`、`Envelope_GetParentTrack`、`GetEnvelopePoint`、`GetEnvelopePointEx`、`GetMediaSourceLength`、`GetTCPFXParm`、`GetTrackState`、`GetTrackUIPan`、`GetTrackUIVolPan`、`GetTrackSendUIVolPan` 和 `GetTrackReceiveUIVolPan` 的输出均可独立省略。

`MIDI_CountEvts`、`MIDI_GetCC`、`MIDI_GetCCShape` 和 `MIDI_GetNote` 的输出可用 `{omit: true}` 独立省略。即使省略全部输出，仍保留 SDK 返回值。

`TakeFX_` 和 `TrackFX_` 的 `GetIOSize`、`GetParam`、`GetParamEx`、`GetParameterStepSizes`、`GetPinMappings`、`GetPresetIndex` 也适用此规则。另支持 `TrackFX_GetEQParam`、`TimeMap_curFrameRate`、`TimeMap_GetMeasureInfo` 和 `TimeMap_GetTimeSigAtTime`。

`GetEnvelopeInfo_Value` 查询 `P_TRACK`、`P_DESTTRACK`、`P_ITEM` 和 `P_TAKE` 时返回对应类型的句柄或 `null`，数值属性仍返回数字。`GetDisplayedMediaItemColor2(item, null)` 使用当前活动 take。

`EnumPitchShiftModes(mode, null)` 必须提供输出位置。返回 `true` 且 `out.strOut` 为 `null` 表示该模式不可用，返回 `false` 表示枚举结束。`EnumPitchShiftSubModes` 返回 `null` 只表示该索引没有名称，后续索引仍可能有效。

`GetTakeMarker(take, index, null, 0, null)` 可读取源位置和颜色，省略名称缓冲区。末参传 `{omit: true}` 时只读取位置。

`GetArmedCommand(null, 0)` 可查询当前准备触发的动作 ID，省略分区名称缓冲区。

在 Windows 上，`GetTrackName`、`GetTrackSendName` 和 `GetTrackReceiveName` 的名称缓冲区传 `null, 0` 时返回 `false`，轨道或路由存在时也一样。固定 UTF‑8 文本缓冲区若截断末尾字符，文本只返回完整字符。文档缓冲区保留 SDK 写入的原始字节。

`EnsureNotCompletelyOffscreen` 支持 32 位有符号坐标。任一坐标超出 ±65536 时，矩形边界须按顺序排列，宽高须能用 32 位有符号整数表示。

`GetTakeStretchMarker(take, -1, position, null)` 按媒体项内位置查找下一个拉伸标记。按源位置查找时使用 `GetTakeStretchMarker(take, -1, -1, sourcePosition)`。按索引读取时，两个位置参数均可传 `null`。`GetTrackInfo(track, {omit: true})` 可省略标志位输出。

`GetPlayLoopCnt(project, {omit: true})` 只读取播放循环计数。第二个参数传 `null` 时，`out.render_skip_loopcnt` 返回跳过的渲染轮次，无跳过时为 `-1`。两个计数均使用 `int64` 对象。

`GetItemEditingTime2` 的两个输出均可传 `{omit: true}` 省略。返回的源句柄只在当前编辑和工程修订内有效。

`GetCurrentProjectInLoadSave()` 返回宿主正在加载或保存的工程。在该上下文之外返回 `null`。工程代次切换期间，请通过单独的 `run()` 查询，再在后续请求中使用返回的句柄。

`GetTrackMIDILyrics` 的输出参数可传 `null` 或初始容量大于零的文档缓冲区。REAPER 可按需扩容，文档缓冲区沿用原句柄。使用 SDK 模式的缓冲区时，后续调整容量会保留已初始化的前缀。SDK 报告的长度从 `out` 读取。至少 256 KiB 的歌词须使用文档缓冲区，并以句柄返回。

`PeakBuild_Create` 和 `PeakBuild_CreateEx` 成功后接管未共享且空闲的 PCM 源，原句柄随即失效。传入 `null` 可通过 `method(builder, 'ProcessSamples', planes, frames, channels, offset, stride)` 写入分离声道采样。构建完成后先释放 builder 以落盘，再打开读取器。两个构建器与 `PeakGet_Create` 接受最高 64 声道、768 kHz。

`CalculateNormalization` 接受有限的 dBFS 或 LUFS 目标值。入口内媒体访问支持自有 WAV 快照或托管不可变 PCM 源。可指定源内时段或用 `(0, 0)` 扫描全源。`AdvancePlaybackPosition` 接受正采样率和正的 SDK `int` 帧数。预计步进须能用有符号 SDK 采样数表示。更新后的块长度从 `out.max_spls` 读取。

`CalculatePeaks` 和 `CalculatePeaksFloatSrcPtr` 接收 `{channels, rate, samples, start?}` 和 `{channels, rate, points, start?}`，声道数和时间区间须一致。峰值率可以是小数。`samples` 可传最多 8192 个内联数值，或用 `{buffer, frames}` 传入已分配缓冲区内的交错 PCM。`CalculatePeaks` 使用小端 float64，`CalculatePeaksFloatSrcPtr` 使用小端 float32。

`ClearPeakCache()` 使 REAPER 全局峰值缓存失效。已打开的读者可能继续读到旧峰值，直至最后一个读者释放对应缓存。

`Dock_UpdateDockID`、`GetConfigWantsDock` 和 `DockWindowAddEx` 默认按入口解析停靠标识。拥有共享状态权限时，传入 `{id, scope:'host'}` 可直接使用 REAPER 保存的标识。先设置偏好，再打开命名窗口。`DockWindowAdd` 和 `DockWindowAddEx` 在 `allowShow` 为 `false` 时仍会注册窗口。`DockWindowActivate` 和 `DockWindowRefreshForHWND` 接收 `'self'` 或有效的宿主窗口句柄。宿主窗口关闭再打开后，需重新获取句柄。

行内 MIDI 数据使用 0–255 的整数数组，输入长度须与 SDK 字节数一致。行内音频输出每次最多返回 8,192 个交错采样值。GUID 使用带花括号的字符串。音频访问器、位图等由文档持有，最多同时保留 16 个，可调用 SDK 对应的销毁函数提前释放。借用的媒体源由父对象及工程修订号校验。窗口句柄按宿主角色复验，活动 MIDI 编辑器还需匹配原 take。以 `SET:` 开头的节拍器模式需要写权限。完全授权可访问宿主共享扩展状态。权限位 16384 未启用时，扩展状态按 HTML 入口隔离，section 与键名限 96 个 ASCII 字母、数字、下划线、点或连字符。切换工程、撤销授权或关闭文档会回收资源。

`TimeMap_GetMetronomePattern` 的 `SET:` 模式支持用 `.` 表示静音拍，每拍一个字符，拍数与当前拍号一致。

```js
const trackCount = await reaper.native.run('return CountTracks(0);');
```

`run(source, input = null)` 接收 JavaScript 函数体字符串与可选的普通 JSON 数据。像上面的单次调用，宿主确认语义等价后直接执行 SDK。其余函数体在 REAPER 主线程通过 QuickJS-NG 执行。两条路径使用相同的权限检查、SDK 参数转换和结果格式。SDK 调用同步返回，可用于循环、条件和后续调用。局部声明遵循 JavaScript 作用域规则。外部数据通过 `input` 传递。执行器不提供浏览器对象、系统模块或定时器。

```js
const result = await reaper.native.run(`
  const count_tracks = CountSelectedTracks(0);
  const tracks = [];
  for (let i = 0; i < count_tracks; i++) {
    const track = GetSelectedTrack(0, i);
    const volume = GetMediaTrackInfo_Value(track, "D_VOL");
    if (volume < input.threshold) continue;
    const fx = [];
    const n = TrackFX_GetCount(track);
    for (let j = 0; j < n; j++) fx.push(TrackFX_GetEnabled(track, j));
    tracks.push({volume, fx});
  }
  return {count_tracks, tracks};
`, {threshold: 0.5});
```

工程标签可按索引枚举，−1 表示当前工程。取得授权位 4096 后，文件路径和工程前缀直接交给宿主，相对路径按宿主规则解析。`GetSet_ArrangeView2` 接受 SDK 屏幕坐标和有限时间值。轨道与 take 的 FX 添加接口支持按 SDK 插入位置添加。

`SelectProjectInstance` 成功切换工程后，当前 `run()` 的后续 SDK 调用访问新工程，旧工程句柄随即失效。将 `Main_openProject` 作为 `run()` 的最后一个 SDK 调用，在下次请求中获取新句柄。切换或打开工程前先结束托管 Undo。

原生 Undo 可在多个有效工程标签页中交错开启并分别嵌套。不同文档可同时持有不同工程的撤销块，期间可继续执行 Undo 和支持并行的工程内轨道操作。撤销块须由发起文档在原工程内结束。`Undo_BeginBlock` 和 `Undo_EndBlock` 使用活动工程，带 `2` 的形式接受显式工程句柄。文档退出时关闭尚未结束的层级。`PreventUIRefresh` 接受 SDK 的有符号计数增量，须由发起文档配对释放。文档退出时释放剩余计数。

`Undo_SetCurPos(project, index, direction)` 加载指定撤销条目。REAPER 保有备用重做路径时，`direction` 的正值和负值分别选择下一条和上一条路径。

拥有宿主文件权限时，`GetProjectName`、`GetProjectPathEx`、`GetProjExtState`、`SetProjExtState` 和 `GetSetProjectAuthor` 接受有效的非活动工程句柄。调用后仍保留当前工程。

`AnyTrackSolo`、`CountMediaItems`、`CountProjectMarkers`、`CountSelectedMediaItems`、`CountSelectedTracks`、`CountSelectedTracks2`、`CountTempoTimeSigMarkers`、`EnumProjectMarkers2` 和 `EnumProjectMarkers3` 也可在同一权限下查询后台工程。`0` 始终指向当前工程。

在相同权限下，速度图和撤销历史查询中由 `describe()` 标记为 `inactiveProject: true` 的 `proj` 参数也接受显式后台工程句柄。

`GetSubProjectFromSource` 返回子工程媒体源所关联的已打开工程句柄。先把该句柄传给 `SelectProjectInstance`，再访问子工程内的对象。移除原媒体源会使句柄失效。

`RecursiveCreateDirectory` 的 SDK 保留参数类型为 `size_t`，可传非负安全整数或 `{uint64: "十进制字符串"}`。

`MIDI_GetTextSysexEvt` 最后两个参数传 `null, 0` 可省略消息缓冲区并保留长度输出，传 `null, null` 可同时省略两者。在 Windows REAPER 7.86 上，本轮测试的文本事件在省略缓冲区后返回类型 `-2`。传入正容量可同时读取事件类型和字节。

`MIDI_GetAllEvts`、`MIDI_GetEvt`、`MIDI_GetTextSysexEvt` 和 `MIDI_GetRecentInputEvent` 可传文档缓冲区及其已分配范围内的容量。读取成功时，`out` 返回同一句柄与 SDK 写入的字节数。只有实际返回的范围会被覆盖，可通过 `ReadBytes` 分段读取。在 Windows REAPER 7.86 上，`MIDI_GetAllEvts` 使用过小的缓冲区时仍可能返回成功和截断数据。

`MIDI_GetHash` 和 `MIDI_GetTrackHash` 在 `out.hashOut` 返回哈希。将 `notesonly` 设为 `true` 时，修改 CC 不会改变哈希。在 MIDI 编辑器的事件列表视图中，向 `MIDIEditor_GetSetting_int` 传 `list_cnt` 可查询行数，向 `MIDIEditor_GetSetting_str` 传 `list_X` 可查询第 `X` 行的描述，行号从 0 开始。

没有可用的 MIDI 编辑器时，可向 `MIDIEditor_GetMode`、`MIDIEditor_GetTake` 或 `MIDIEditor_OnCommand` 传入 `null`，分别取得 SDK 的 `-1`、`null` 或 `false` 返回值。

`MIDI_InsertEvt`、`MIDI_SetEvt`、`MIDI_InsertTextSysexEvt` 和 `MIDI_SetTextSysexEvt` 也可传文档缓冲区及其已分配范围内的字节数。MIDI 内联缓冲区上限为 64 KiB。

`OpenMediaExplorer(file, play)` 返回窗口是否打开。可传入 `{file, returnWindow:true}` 获取借用的媒体浏览器窗口句柄或 `null`。窗口关闭后句柄失效。`release(handle)` 仅释放句柄，宿主窗口保持打开。文件须位于入口目录内，或使用已授权的宿主路径。

`MediaExplorerGetLastPlayedFileInfo` 可用 `{omit: true}` 省略任意输出指针。省略文本缓冲区时，容量传 `0`。

`LICE__SetFromHFont` 接受 `{family,height,weight?,italic?}`。拥有原生 UI 权限时，`{nativeFont:id}` 在 Windows 上复制已发布字体，在 macOS 和 Linux 上保留独立的 SWELL 引用。赋值后发布者可撤销原字体。`{borrowNativeFont:id}` 由 LICE 使用原字体，所有权仍归原生扩展。替换或销毁 LICE 字体会结束借用。`GetColorTheme(-1, fallback)` 和 `GetColorTheme(-2, fallback)` 返回时间线或媒体项的 `LOGFONT` 字段副本，或返回 SDK 回退值。macOS 和 Linux 在复制前核对字体地址与当前主题缓冲区的布局。`kbd_getCommandName` 将首个快捷键写入 `out.s`。自定义菜单由宿主持有至退出。

可用 `{takeNativeFont:id}` 和 SDK 所有权标志 `512`，一次性接收由 `REAWEB_NATIVE_OWNED_FONT` 发布的 HFONT。替换或销毁 LICE 字体时释放原句柄。

`Dock_UpdateDockID(id, -1)` 重置当前入口标识的停靠偏好。`my_getViewport(null, null, wantWorkArea)` 查询默认显示器。参考矩形可使用 32 位有符号坐标。

`GetPreferredDiskWriteMode` 在 `out.nb` 返回初始写缓冲数，在 `out.nbMax` 返回最大写缓冲数。SDK 模式和块大小分别位于 `out.mode` 和 `out.bs`。

`kbd_RunCommandThroughHooks` 的第二个参数传 `{value: commandId}` 时，可从 `out.actionCommandID` 读取 SDK 调用完成后的动作 ID，从 `returnValue` 读取钩子结果。传入整数时直接返回钩子结果。

`MarkTrackItemsDirty` 转发 SDK 的两个参数。传入轨道时，REAPER 使用轨道。在 Windows REAPER 7.86 上，两个参数都传 `null` 时不改变工程状态。

`InsertMediaSection` 将有限的源比例交给 REAPER 处理。`RenderFileSection` 接受 -0.5 到 1.5 的源比例及 0.00125 到 512 倍速，调用时须停止播放。

具备宿主文件权限时，`SetMediaItemTake_Source(take, null)` 将空源传给 SDK。Windows REAPER 7.86 会返回成功并保留现有源。

`GetSetProjectInfo_String` 写入设置或执行渲染统计动作时，单独计算 REAPER 的处理耗时。写入需要 Native 写入权限。执行渲染统计动作还需要动作权限。

用 `realloc_cmd_register_buf(initial, capacity)` 从文档共享的 16 MiB 预算内分配缓冲区。传 `null` 创建零填充缓冲区，传数组时最多可提供 64 KiB 初始字节，传 `{buffer, offset}` 时从已有缓冲区复制 `capacity` 字节。零容量缓冲区可用 `realloc_cmd_ptr(handle, capacity, newSize)` 扩容。`WriteBytes` 和 `ReadBytes` 每次最多处理 16,384 字节。`native.read(handle)` 整体读取最多 64 KiB。`realloc_cmd_clear(handle)` 释放缓冲区。宿主注册在操作返回前配平。

将初始值包在 `{scope: 'sdk', data: initial}` 中可采用宿主的 NeedBig 调整尺寸规则。`data: {buffer, offset}` 复制指定区间。用 `method(handle, 'Size')` 查询实际容量。新存储区域会零填充。清除该模式的句柄时，同一文档内随后注册的同模式句柄一并释放。

用 `method(buffer, 'WriteDoubles', byteOffset, values)` 写入有限的双精度值，偏移须为 8 的倍数，每次最多 8,192 个值。

`GetColorTheme(index, defaultValue)` 接收 SDK 中的整数颜色索引，包括 MIDI 钢琴键和视图外音符颜色。`GetColorThemeStruct(null)` 按名称返回可枚举的整数颜色，并在 `out.szOut` 中给出原生结构大小。

`GetColorThemeStruct('fonts')` 返回 `{colors, fonts}`，其中 `fonts` 包含宿主的时间线和媒体项字体字段。通过对应布局校验后，还会返回 `label`、`label2` 和播放状态栏字体 `transport`。`GetColorThemeStruct('fields')` 返回由 SDK 旧索引验证的结构字段，包括框选、MIDI 静音音符、绘制模式、标尺轨道颜色，以及其他轨道、媒体项、MIDI 和布局字段。全部 32 个编组颜色索引均通过校验时会返回 `group_colors`。传入 `{indices}` 可按请求顺序读取最多 668 个槽位。索引 244 起仅返回结构值、SDK 索引值和具名颜色值三者一致的颜色。字体槽和未核实项返回 `null`。

宿主确认索引后还会返回 `docker`、`mcp_fx`、`mcp_sends`、`trackpanel_text` 和 `env_item`。

Windows 已验证字段还包括播放控制栏、VU 指示、路由窗口和列表视图的颜色，以及缩放框选绘制模式。

`GetIconThemeStruct(null)` 返回经验证的位图尺寸和原生结构大小。`GetIconThemePointer(name)` 查询图标是否存在，并可预览已识别的工具栏、播放控制和轨道图标，例如 `transport_stop` 和 `track_io`。按名称查询时将 UTF-8 名称交给 SDK。`GetIconThemePointerForDPI(name, scale)` 将 32 位有符号整数传给 SDK，`256` 表示 1:1。实际图片尺寸由宿主选择。名称传 `null` 时返回该缩放下的图标快照。

`projectconfig_var_addr` 按经校验的 SDK 偏移和字段宽度读取工程时间、网格、采样率、选择锁定、交叉淡化、录音、节拍器和速度包络设置。用 `projectconfig_var_getoffs` 查询偏移。网格与采样率字段包括 `projgriddiv`、`projgridframe`、`projgridmin` 和 `projsrate`，选择锁定使用 `projsellock`。有写权限时，可用 `{offset, value}` 更新已校验的 `projmetroen` 偏移处的低五位标志，其他位保持原值。写入 `projtimeoffs` 时，`value` 为以秒计的有符号偏移，桥接用 `GetProjectTimeOffset` 核对。

有 Native 写入和动作权限时，向 `autoxfade` 或 `projshowgrid` 偏移写入 `0` 或 `1`，分别控制自动交叉淡化和网格线显示。`projgroupover` 写 `1` 暂停媒体项分组，写 `0` 恢复。`projsellock` 传入完整掩码，可同时修改总开关 `0x4000` 和第 0 至 12 位锁定选项，其余位须保持原值。`projgridframe` 传入完整掩码。普通网格 `0`、帧网格 `1` 和小节网格 `64` 均可叠加摇摆位 `8`，支持直接切换。显式指定后台工程还需宿主文件权限。返回完整标志值，其他位保持原值。

写入 `projrenderstems` 时，`{offset, value}` 接收 SDK 定义的 `RENDER_SETTINGS` 位掩码，并返回工程中的实际值。

写入 `projrenderaddtoproj` 时，`{offset, value}` 接收 SDK 定义的 `RENDER_ADDTOPROJ` 标志，范围为 0 至 3。标志值 1 将渲染文件加入工程，标志值 2 跳过宿主判定可能静音的文件。

通过 `{offset, value}` 写入 `projmaxlen` 可设置工程长度限制，范围为 0 至 86,400,000 秒。向 `projmaxlenuse` 写入 `1` 启用限制，写入 `0` 关闭限制。切换开关会保留已设置的时长。

通过 `{offset, value}` 写入 `projmeasoffs` 可设置工程小节编号的整数偏移，范围为 −1,000,000 至 1,000,000 小节。写入后刷新活动工程的标尺。

无速度标记的工程可通过 `{offset, value}` 写入 `projbpm`，基础速度范围为 1 至 960 BPM。有速度标记时须停止播放，首个标记须位于零秒且与基础速度一致。此时若编辑光标不在零秒，桥接通过 `SetTempoTimeSigMarker` 修改首个标记，保留拍号和渐变。其他情况调用 `SetCurrentBPM`。两种路径均通过 `GetProjectTimeSignature2` 核对结果。

工程时码字段 `projfrbase` 和 `projfrdrop` 支持用 `{offset, value}` 写入。基准帧率接受 1 至 10000 的整数。REAPER 7.86 能保存更大的基数，但实际帧率按最高 10000 计算。模式 `0` 使用该整数帧率，`1` 使用基准帧率 × 1000/1001 和丢帧时码，`2` 使用相同的分数帧率和非丢帧时码。桥接通过 `TimeMap_curFrameRate` 核对应用后的帧率和丢帧标志。

工程编辑字段包括 `projripedit`、`projtakelane`、`projgroupsel` 和 `projgroupover`。有写入和 Native 动作权限时，可用 `{offset, value}` 写入已校验的 `projripedit` 偏移。0 为关闭，1 为逐轨，2 为全部轨道。

同样的权限可写入已校验的 `projrecmode` 偏移。0 为所选媒体项自动穿插录音，1 为普通录音，2 为时间选区自动穿插录音。

具有 Native 写权限时，可用 `{offset, value}` 代替数字偏移设置 `projgriddiv`。值采用工程字段的四分音符单位，例如 `1` 对应 `GetSetProjectGrid` 的 `0.25`。调用由 REAPER 的网格设置处理，并返回实际存储值。

同一写法可经 `GetSetProjectInfo` 设置 `projsrate`，单位为整数 Hz。传入零时由 REAPER 决定存储值。是否启用工程采样率由独立设置控制。

用 `{offset, value}` 写入 `projsrateuse` 可启停工程采样率，值为 `0` 或 `1`。写入 `projgridswing` 可调整摇摆量，范围为 `−1` 到 `1`，并保留网格分割与摇摆模式。类型化读取还包括渲染、工程长度限制和存储的速度设置。

同一写法适用于已验证的渲染采样率、声道数和抖动偏移。桥接在写入前用 `GetSetProjectInfo` 核对偏移实际指向的设置，无法区分时拒绝写入。

两个按名称查询的函数都可用 `{name, mode:'bitmap'}` 复制已识别的完整位图。使用 `bitmap.handle` 作为文档 LICE 句柄。显式缩放范围为 0–8,192。

`GetIconThemeStruct('buttons')` 按状态返回已验证的按钮位图尺寸。REAPER 确认布局后，还包括轨道、混音器和媒体项控件。两个按名称查询的接口均可用 `{button, state}` 预览状态。三个图标接口都可用 `{button, state, mode: 'bitmap'}` 取得托管的完整位图。状态索引从 0 开始，无图像时返回 `null`。

`toolbar_save` 等单态按钮使用状态 `0`。传 `mode: 'skin'` 可读皮肤元数据，传 `mode: 'skinPreview'` 可读预览像素。

`GetIconThemeStruct('skins')` 按按钮状态返回皮肤字段。两个图标查询均可传 `{name, mode: 'skin'}` 或 `{button, state, mode: 'skin'}`，读取主图和叠加图尺寸、单图标记、绘制标志和两组内边距。

`mode: 'skinPreview'` 额外返回每张图最多 32×32 个采样像素。`GetIconThemeStruct` 可传 `{button, state, mode: 'skinPreview'}` 查询单个状态，并同时返回原生结构字节数。缺少主图或叠加图时对应值为 `null`。

`GetIconThemePointerForDPI({name: null, mode: 'skins'}, scale)` 返回指定 SDK 缩放下已验证的按钮皮肤分组。

两个指针查询可用 `{name, mode: 'background'}` 复制经验证的主题背景，`GetIconThemeStruct` 则使用 `{background: name}`。结果包含 `bitmap`、`margins`、`outside` 和 `alphaFlags`。支持 `tcp_bg`、`mcp_bgsel`、`envcp_bg`、`envcp_bgsel` 和 `envcp_namebg` 等名称。宿主确认布局后，还可复制 `tcp_namebg`、`mcp_namebg`、`item_bg`、`folder_start`、`folder_indent`、`folder_end`、`piano_white_key` 和 `piano_black_key`。播放栏 BPM 背景使用 `transport_bpm_bg`。经验证的 FX 和发送列表背景包括 `tcp_fxparm_bg`、`mcp_fxlist_bg` 和 `mcp_sendlist_bg`。符合布局的背景项可返回空 `bitmap`。SDK 无法查询指定名称时返回 `null`。宿主确认布局后，三个图标查询均可用 `{name, mode: 'bitmap'}` 复制 `scrollbar` 和 `midi_note_colormap` 等独立位图。内联 MIDI 编辑器的 `midi_inline_close` 和 `midi_inline_scroll` 为位图，`midi_inline_scrollbar` 和 `midi_inline_scrollthumb` 为背景。

三个图标查询也可用 `{name, mode: 'bitmap'}` 获取经验证的主题背景的独立位图副本。需要边距和透明度标志时使用背景查询。

背景查询还支持 `tab_up`、`tab_up_sel`、`tab_down`、`tab_down_sel`、`transport_edit_bg`、`transport_status_bg`、`transport_status_bg_err`、`mcp_sendlist_midihw`，以及主轨发送列表的 `mcp_master_sendlist_bg`、`mcp_master_sendlist_norm`、`mcp_master_sendlist_mute` 和 `mcp_master_sendlist_empty`。切换主题后，托管副本仍可读取。

当前主题提供主轨发送列表旋钮时，三个图标查询均可用 `{name: 'mcp_master_sendlist_knob', mode: 'bitmap'}` 复制其位图。

轨道面板背景的查询名称为 `tcp_recinput`、`mcp_recinput`、`tcp_idxbg`、`tcp_idxbg_sel`、`mcp_idxbg`、`mcp_idxbg_sel`、`tcp_main_namebg_sel` 和 `mcp_main_namebg_sel`。位图由当前主题提供。

使用 `mode: 'skinBitmap'` 并指定 `layer: 'image'` 或 `layer: 'overlay'`，可将所选图层复制为自有 LICE 位图。三个图标接口均可指定已验证的按钮状态，两个指针查询也可按已知名称查询。对应图层为空时，`bitmap` 返回 `null`。

`TimeMap_GetMetronomePattern` 用 `EXTENDED` 读取完整节拍模式。拥有写权限时，可用 `SET:` 写入与当前拍号匹配的模式。`A`–`D` 和 `.` 各占一拍，括号内的三个点击声占两拍。例如，7/8 拍可传 `SET:A(BCD)BCAB`。

`__mergesort(base, count, recordSize, comparator, scratch)` 对定宽记录进行稳定排序。`base` 传字节数组时最多排序 64 KiB，从 `out.base` 读取副本。文档缓冲区句柄或 `{buffer, offset}` 可在已分配范围内原地排序，`out.base` 返回原句柄或区间。`scratch` 传 `null` 由 REAPER 分配，或提供至少 `count * recordSize` 字节的托管区间。两个区间互不重叠时可共用一个缓冲区。

```javascript
const sorted = await reaper.native.run('return __mergesort(...input)', [
  [0, 3, 255, 254, 0, 1], 3, 2,
  { fields: [{ offset: 0, type: 'i16', endian: 'big' }] }, null
]);
// sorted.out.base 为 [255, 254, 0, 1, 0, 3]。
```

传 `'asc'` 或 `'desc'` 按整条记录的字节比较。`fields` 按优先级填写，最多 16 项。类型包括 `i8`、`i16`、`i32`、`i64`、`u8`、`u16`、`u32`、`u64`、`f32`、`f64` 和 `bytes`。`bytes` 要填写 `width`。数值字段默认 `endian: 'little'`，各字段默认 `order: 'asc'`。正零与负零视为相等。NaN 之间视为相等，升序时排在末尾。比较在桥接层同步执行。

在 `run()` 内可传同步 JavaScript 比较函数。两个参数是当前记录的字节数组副本。返回有限的负数、零或正数，分别表示排在前面、相等或排在后面。比较规则须一致，且不可调用 SDK。抛错、返回无效结果或执行超时时，托管 `base` 和 `scratch` 的排序写入均被丢弃。比较函数可访问 `input`，并受 `run()` 的执行预算约束。

具有宿主动作权限时，可传 `{nativeComparator:id}` 使用通过 `reaweb_native_objects.h` 发布的 C++ 比较器。REAPER 在主线程同步调用它。

```javascript
const sorted = await reaper.native.run(`
  return __mergesort(input.records, 3, 2,
    (a, b) => (a[0] % input.mod) - (b[0] % input.mod), null)
`, { records: [5, 10, 4, 20, 1, 30], mod: 4 });
// sorted.out.base 为 [4, 20, 5, 10, 1, 30]。
```

`MIDI_SetAllEvts` 也接受文档缓冲区和已分配范围内的准确打包字节数。分段填充后一次提交完整 MIDI 记录。

`GetAudioAccessorSamples`、`GetMediaItemTake_Peaks` 和 `PCM_Source_GetPeaks` 的最后一个参数可传能容纳完整输出的文档缓冲区，对应的 `out` 字段返回同一句柄。使用 `method(buffer, 'ReadDoubles', byteOffset, valueCount)` 分段读取，偏移须为 8 的倍数，每次最多读取 8,192 个值。传 `null` 可直接返回最多 8,192 个值。峰值按 SDK 顺序排列为交错的最大值块、最小值块和可选频谱块。

原生峰值块接受 `{channels, rate, points, start?, sampleRate?, includeMin?, extras?}`。`sampleRate` 是显示提示，`includeMin: false` 省略最小值缓冲区。`extras` 最多接收两个 `{type, buffer}`，各用独立文档缓冲区。用 `null` 留空槽，例如 `[null, {type, buffer}]`。每个请求声道每点预留的字节数分别为 `s`（频谱峰值）4、`r`（原始响度）8、`g`（频谱图）192、`G`（高分辨率频谱图）1,536、`m`（MIDI 显示）1。频谱图按点交错排列各声道。返回的 `extras` 保留槽位，元素为 `null` 或 `{type, buffer, points, bytes}`。用 `ReadBytes` 读取原始字节。只请求 `s` 时可用 `spectral` 简写，结果为 `spectral: {buffer, points, bytes}`。频谱值采用小端格式，低 15 位为频率，接下来的 14 位为音调性。

各槽的输出取决于媒体源。Windows REAPER 7.86 实测重建缓存后，以 40 或 80 点/秒可单独读取双声道 `g`，也可将 `g` 与 `G` 配对请求。实测内置 MIDI 源在第一槽返回 `m` 显示字节，第二槽返回 0 点，包括保留两轨数据的单个 SMF Format 1 源。注册的原生测试源通过同一适配器写入了第二槽。完整 MIDI 文本事件可用 `MIDI_GetTextSysexEvt` 读取。

在该宿主上，`HiresPeaksFromSource` 对实测单声道 WAV 的第一槽 `g` 和 `G` 请求返回了实际频谱图字节。同一用例中的 `s`、`r` 和第二槽请求均未返回附加点。实测 AAC 的峰值缓存通过 FFmpeg 和 VLC 解码均可返回 16 个 `s` 点。

`GetPeaksBitmap` 接受 `{channels, rate, points, max, min?, sampleRate?, mode?}`，可绘制到最大 1024 × 1024 的文档自有位图。默认宽度不能超过 `points`。模式 `0`、`1` 分别绘制峰值、波形，模式 `2`、`3`、`4` 分别绘制 MIDI 音符、鼓点、三角鼓点。MIDI 绘图接受单声道，数值范围为 0–127。可选的 `min` 数组提供 MIDI 绘图数据，其值可以大于同位置的 `max`。Windows REAPER 7.86 上，实测三种 MIDI 模式省略 `min` 时仍可绘制，所测音频峰值与波形模式则返回空值且像素保持原值。矩形像素读写每次最多传输 8,192 个像素。

目标位图参数传 `null` 时由文档分配托管位图。Windows 实测的像素与 SDK 默认位图一致。

显式音频数组可用 `upsample: true` 绘制到宽于 `points` 的位图。桥接按时间区间复制各声道峰值并同比例提高峰值率，扩展后最多 8,192 个声道采样值。`minFromMax: 'mirror'` 从非负最大值生成对称下包络，可与扩展组合使用，`min` 须省略或为 `null`。

传入 `{source, channels, rate, points, start?, sampleRate?, mode?, includeMin?, minFromMax?}` 可在同一个宿主任务中读取并绘制峰值。使用有效的 PCM 源句柄并指定声道数，默认要求有效点数覆盖位图宽度。音频默认使用源提供的最小值。可设 `minFromMax: 'mirror'`，用非负最大值生成下包络，适用于只返回最大值的源。此选项要求省略 `includeMin` 或设为 `true`，可与 `resample: 'envelope'` 组合。点数不足或缺少所需最小值时返回 `null`，位图不变。

在有效音频源上设置 `extrema: 'decoded'`，通过独立 PCM 解码器按源采样率计算真实最大值和最小值。声道数须与源一致，起点以非负秒数表示，峰值率不得超过源采样率。一次绘图最多解码 131,072 个交错采样值。尾部不满一桶时使用实际读到的样本。此模式需要最小值，可与 `resample: 'envelope'` 组合。

较长区间可用 `extrema: 'paged'` 取得扫描句柄。反复调用 `method(scan, 'Step')`，完成时返回 `{status: 'ready', frames, bitmap}`，处理中返回 `{status: 'pending', frames}`。`frames` 为累计读取的帧数。每步最多处理 32,768 个交错采样值，单次扫描最多 8,388,608 个。源和指定的目标位图须保持有效，位图在完成时才绘制。设置 `verifySource: true` 会要求源支持 `PCM_SOURCE_EXT_GETHASH` 数据哈希。每步读取前后均校验，数据变化会在绘制前使扫描失效。释放扫描句柄可取消或回收。

设置 `verifySource: 'revision'` 可要求源支持 `reaweb_pcm_source.h` 定义的单调内容修订号。每次内容变化都须递增修订号，恢复原字节也一样。源缺少所需的校验选择器时返回 `NATIVE_UNAVAILABLE`。更长的扫描可在修订号模式下设置 `segments` 为 2 至 16。每段最多处理 8,388,608 个交错值，边界以完整采样帧计。每步额外返回 `completedSegments`。所有分段使用同一套峰值区间，仅在最终修订号校验通过后绘制一次。释放扫描、自有源或目标位图时会释放扫描解码器。

具备宿主文件权限时，可用 `verifySource: 'snapshot'` 扫描 WAVE 或 AIFF 文件，默认上限为 256 MiB。Windows 也支持本地固定磁盘上的 FLAC、MP3、Ogg Vorbis 和 WavPack，`snapshotMaxBytes` 最高可设为 `1073741824`。后台复制前检查可用空间，复制期间锁定原文件，`Step` 可返回 `{status: 'pending', stage: 'snapshot', frames: 0}`。Windows 复制写入失败时，`Step` 报 `NATIVE_RESOURCE`，原文件解锁，未写完的快照被删除，目标位图保持原样。重试需重新发起扫描。释放扫描、自有源或目标位图可取消后续工作。macOS 和 Linux 要求文件系统支持原子克隆，上限为 256 MiB。

传入 `resample: 'envelope'` 可把有效音频峰值映射到位图宽度。缩窄时逐声道保留每个区间的最大值和最小值，扩展时重复原区间。使用源句柄时只覆盖 REAPER 实际返回的采样点，源尾短读时同样按有效点计算。没有有效点时返回 `null`。

从有效的 PCM 源直接绘制 MIDI 时，传入 `{source, channels: 1, rate, points, mode, start?, sampleRate?, includeMin?}`。桥接在同一宿主任务中读取源并绘制，保留 REAPER 的 MIDI 绘图上下文。`includeMin` 默认为 `true`。绘图宽度不能超过源实际返回的点数。

`LICE_GetPixel` 和 `LICE_PutPixel` 接受 SDK 的有符号整数坐标。坐标越界或位图为 `null` 时，读取返回 0，写入不改变位图。

`LICE_CreateBitmap` 和 `LICE__resize` 支持用零尺寸保留空位图。内存位图也可传入符合 WDL 运算范围的负尺寸。Windows 下，系统位图调整为负尺寸后可保留原分配。绘制或读取保留的像素前须恢复正尺寸。文档内托管 LICE 位图共享 64 MiB 像素分配预算，权限位 512 可提高到 256 MiB。预算计入行尾填充和保留的像素存储。创建大型系统位图或调用 `SetDrawingScale` 时，宿主分配耗时单独计时。每次 Native 执行中享受该计时方式的累计分配量以文档位图预算为限。

`LICE_SimpleFill`、`LICE_ClearRect` 和 `LICE_MultiplyAddRect` 接受 SDK 有符号整数坐标及空位图。填充起点在位图外或矩形为空时，像素保持原值。缩放后的矩形尺寸须能用 SDK 有符号整数表示。`LICE_MultiplyAddRect` 校验实际绘制区域，确保 WDL 的系数转换和像素运算可用有符号整数表示。

`LICE_FillRect` 支持 SDK 有符号矩形整数和空位图。宽或高为非正值时，像素保持原值。`LICE_DrawRect` 和 `LICE_BorderedRect` 在未缩放位图上支持有符号矩形，端点和裁剪差值须能用 SDK 整数表示。在缩放位图上，两个函数的坐标范围分别为 ±1024 和 ±512，正尺寸也受对应上限约束。这三个矩形函数的 alpha 范围为 0 到 1。

持有的系统位图可启用缩放后调用 `LICE_PutPixel`、`LICE_Line`、`LICE_LineInt`、`LICE_DrawRect`、`LICE_BorderedRect`、`LICE_Circle`、`LICE_FillCircle`、`LICE_DrawCBezier`、`LICE_FillCBezier`、`LICE_FillTrapezoid` 和 `LICE_FillTriangle`。设定 `LICE_BLIT_IGNORE_SCALING` 时使用物理坐标。缩放后的几何须符合 WDL 光栅运算范围。

`LICE_CombinePixels` 在加法混合模式下支持负 alpha 和大于 1 的 alpha，也可结合源 alpha。SDK 定点中间值须能用有符号整数表示。其他混合模式的 alpha 范围为 0 到 1。

`LICE__DrawText` 接受 UTF-8 字节计数、WDL 布局和透明度标志，以及持有的缩放系统位图。用 `DT_CALCRECT` 测量时可传空位图。`LICE__SetTextCombineMode` 设置该字体后续绘制的混合方式。

`LICE_Blit` 在未缩放位图上支持 SDK 有符号整数几何，并按源和目标位图裁剪。复制区域为空或位图为 `null` 时，像素保持原值。缩放后的系统位图可用 `LICE_ScaledBlit`。

`LICE_Line`、`LICE_LineInt` 和 `LICE_RotatedBlit` 支持绝对值不超过 1024 的坐标。`LICE_ScaledBlit` 接受有符号目标尺寸和小数源几何，取值须符合 WDL 定点运算范围。源尺寸或目标尺寸为负时沿对应轴翻转。

`LICE_ScaledBlit` 支持宽幅源坐标，以及源或目标跨度反向时的裁剪。可见区域的采样跨度须符合 WDL 定点范围。裁剪后轴上只剩一个采样点时可使用接近定点上限的源步幅。反向采样在各采样点均位于有效区域且最后一次定点游标递进可表示时，也支持多个采样点。未启用位图缩放时，单像素源可以通过 WDL 的纯色填充分支支持更宽的目标。通道模式 `0xf0`–`0xff` 使用 WDL 整数复制分支。有限的非零增益执行复制，增益为零时目标像素保持原值。传物理坐标时使用 `LICE_BLIT_IGNORE_SCALING`。按逻辑坐标复制时，两张位图可使用相同或不同倍率。矩形须具有相同的正物理尺寸。裁剪并换算后的整数矩形须在像素存储范围内，已缩放的翻转源按逻辑高度计算行偏移。双线性模式下，物理源原点与整数坐标的距离须小于 0.03 像素。`WDL_VirtualWnd_ScaledBlitBG` 支持带内外边距的宽幅源位图。持有系统位图时，可用 `method(bitmap, 'SetAdvisoryScaling', scale)` 设置边距缩放，`256` 表示默认值。该设置不改变像素存储。

`LICE_ScaledBlit` 将已支持混合和通道复制操作的标志位传给 SDK。使用两个存储互不重叠的位图（未缩放的软件位图和物理像素范围有效的托管系统位图可混用）时，复制、加法和减淡可在最近邻采样或双线性采样时按源像素最大透明通道值放宽增益，仍须符合混合运算范围。

缩放复制的透明度为零，或粗线透明度量化后为零时，位图像素保持原值。分区背景启用源透明度时，只要 `alphaFlags` 设置了该分区的透明标志，WDL 就跳过该分区，即使同时设置了不透明标志。

`LICE_ScaledBlit` 在任一位图为空、目标宽高之一为零或矩形完全位于目标边界之外时直接返回，像素保持原值，无需校验混合增益。两张位图均未缩放，或用 `LICE_BLIT_IGNORE_SCALING` 指定物理坐标时，仅贴住目标边缘且未覆盖像素的矩形也按空绘制处理。`LICE_FillConvexPolygon` 和 `LICE_ThickFLine` 接收空目标位图时保持像素原值。`WDL_VirtualWnd_ScaledBlitBG` 接收空背景或 `{bitmap: null}` 时保持像素原值并返回 `false`。

在 REAPER 7.86 中，`WDL_VirtualWnd_ScaledBlitBG` 可能在像素未变时给出不同的布尔值。SDK 声明返回 `bool`，WDL 实现返回 `void`。可用 `ReadPixels` 确认绘制结果。

大尺寸九宫格背景可裁剪中心、边缘、角落和外边带。内边距之和超出目标尺寸时，WDL 先按比例重新分配，再应用建议缩放倍率。缩放后边距重叠时，WDL 分别裁剪两侧，并跳过该方向上的空中心分块。绘制坐标须符合有符号整数运算范围。

`LICE_FillConvexPolygon` 将坐标、`alpha` 和 `mode` 直接传给 SDK。`x` 和 `y` 可传数组或文档缓冲区，每组包含 `npoints` 个有符号整数。缩放、选边、裁剪和混合由 REAPER 处理。

`LICE_ThickFLine` 按 1/256 量化 `alpha`。复制支持 −32895.5 至 32896.5。宽度大于 1 的水平或垂直线在实际边缘权重未越界时，复制增益可达 32897.5。加法可按实际边缘权重和颜色通道乘积放宽增益。加法和减淡支持 ±32896.5，乘法支持 −127.5 至 129.5，叠加支持 ±257.00390625，HSV 调整支持 −174.01171875 至 174.0078125。设置 `LICE_BLIT_USE_ALPHA` 时仍使用恒定透明度。增益量化为零时，像素保持原值。

`WDL_VirtualWnd_ScaledBlitBG` 的各混合模式沿用 `LICE_ScaledBlit` 的增益边界。设置 `LICE_BLIT_USE_ALPHA` 且 `alphaFlags` 的低 16 位未全部置位时，复制、加法和减淡支持 −32768 至 32767.99609375。存储互不重叠的位图（未缩放的软件位图和物理像素范围有效的托管系统位图可混用）在整图双线性采样时还可按源透明度放宽增益。低 16 位均为 1 时，整图和分块背景均按恒定透明度校验。

`LICE_ThickFLine` 的有限坐标超出 JSON 安全整数范围时，可用 `'2e19'` 等十进制字符串传值。宽度大于 1 的水平线和垂直线支持更远的端点，仍须满足 SDK 双精度缩放和减法范围。单像素线先将坐标转为 `float`，再截断为 SDK 整数，最后按位图缩放并裁剪。未缩放软件位图在 SDK 裁剪步骤满足整数范围时，可传入接近有符号整数边界的端点。完全位于目标外的图形不改变像素。

宽度大于 1 的远端点斜线沿用 SDK 的原步进轴。裁剪坐标、定点游标和抗锯齿权重须在有效范围内。模式整数交给 SDK。Windows 软件绘制路径在已验证的未识别混合编号下保持像素原值。

`method(bitmap, 'SetDrawingScale', scale)` 调整自有系统位图的物理分配。使用 SDK 缩放单位，`128` 表示半尺寸，`0` 或 `256` 恢复默认值。物理尺寸须为正且符合位图预算。调整缩放需要 Native 写权限，现有像素视图随之失效。`LICE__GetBits`、`ReadPixels` 和 `WritePixels` 使用物理尺寸，宽高查询仍返回逻辑尺寸。缩放绘制支持 `LICE_Clear`、`LICE_FillRect`、`LICE_ThickFLine`、`LICE_FillConvexPolygon`、`LICE_ScaledBlit` 和 `WDL_VirtualWnd_ScaledBlitBG`。

`LICE_Clear` 清除超过 4,194,304 个存储像素时，宿主绘制耗时单独计量。单次 Native 执行内此类清除的累计工作量受文档位图分配上限约束，按含行尾填充的像素计算。

缩放系统位图也支持 `LICE_Arc`、`LICE_RoundRect`、`LICE_DrawChar`、`LICE_DrawText`、`LICE_DrawGlyph`、`LICE_GradRect`、`LICE_Blit` 和 `LICE_RotatedBlit`。圆弧和圆角矩形使用 WDL 的物理裁剪。默认文字和渐变按逻辑尺寸裁剪。缩小位图时，这两类绘制的裁剪区域须位于物理存储内，翻转位图还需计入行偏移。位图拷贝同时检查源边界和定点采样范围。

`LICE_ClipLine` 支持有符号整数坐标，包括空矩形和反向矩形。SDK 实际用到的中间值和写回端点须能用有符号整数表示。SDK 返回 `false` 时仍可读取写回的端点。

`LICE_Blur` 支持 SDK 有符号整数坐标，先按源位图和目标位图裁剪，再调用宿主。源和目标重叠时保留 SDK 原地模糊行为。位图为空或裁剪区域小于 2 × 2 时，像素保持原值。

`LICE_DrawChar`、`LICE_GradRect`、`LICE_RoundRect`、`LICE_FillCircle`、`LICE_Arc`、`LICE_Circle` 和 `LICE_DrawGlyph` 也接受 1024 像素范围内的几何参数。Windows 下 `LICE_DrawChar` 接受有符号字符值，负值不绘制字形。`LICE_DrawGlyph` 可传文档缓冲区，每个字形像素使用一个 Alpha 字节。

`LICE_FillConvexPolygon` 在共享的 16 MiB 预算内接受最多 2,097,152 个托管缓冲区顶点，或 262,144 个内联数组顶点。每轴可传坐标数组或 `{buffer, offset}`，存放 `npoints` 个 SDK 有符号整数。`offset` 为对齐的字节偏移。数量小于 3 时无绘制效果，可传入空坐标指针。`LICE_ThickFLine` 按端点运算范围和裁剪后的物理像素长度校验粗线。

`LICE_ThickFLine` 的六种 WDL 混合模式均可按可见内部和抗锯齿边缘裁剪粗线，支持部分覆盖的宽斜线及半透明复制。斜线裁剪后沿用 SDK 原选步进轴，绘制前校验固定点权重、可见像素和区段数量。该路径与超宽减淡、叠加和 HSV 粗线共享一次 `run()` 的绘制限额。

水平、垂直和斜向粗线可裁到可见区域，并保留可见边缘的 WDL 抗锯齿权重。复制保留粗线模式在分数增益下的舍入规则，也适用于两侧抗锯齿边缘均在位图外的满覆盖粗线。在扩展预算内，未缩放的软件位图和自上而下存储的托管系统位图（含缩放位图）上的超宽轴向笔画和斜线在混合模式 `0` 至 `5` 下支持 1/256 至 1 的量化增益。满覆盖轴向笔画可用一次裁剪填充。在位图预算内，软件位图的不透明轴向复制每次原生任务最多累计处理 33,554,432 个可见像素。上述其余笔画的上限为 20,971,520，斜线还计入可见区段。

全不透明复制和加法混合的满覆盖粗斜线支持裁剪任一端点，含跨角点的情况。最多核对四次边界交点，允许向内取整造成的副轴距离比主轴距离多出最多 2 像素。

`LICE_DrawCBezier`、`LICE_FillCBezier`、`LICE_FillTriangle`、`LICE_FillTrapezoid` 和 `LICE_DrawText` 接受相同的坐标范围。

```javascript
const samples = await reaper.native.run('return realloc_cmd_register_buf([], 80000)');
try {
  const block = await reaper.native.run(
    'return GetAudioAccessorSamples(...input)', [accessor, 48000, 1, start, 10000, samples]
  );
  if (block.returnValue === 1) {
    const tail = await reaper.native.run('return method(...input)', [samples, 'ReadDoubles', 72000, 1000]);
  }
} finally {
  await reaper.native.release(samples);
}
```

单次脚本任务的源码上限为 32 KiB，输入和结果各限 256 KiB，引擎内存 8 MiB，JS 栈 192 KiB，最多调用 SDK 2048 次。脚本的主线程执行预算为 25 ms，每窗口最多排队 256 个请求。已进入的宿主函数可能超过预算。对于焦点切换、`ApplyNudge`、轨道文件夹层级变更（`I_FOLDERDEPTH`）、MIDI 媒体项创建及标记为宿主交互的 FX 操作，宿主同步时间单独计入。异常、超时和取消均保留已执行的写入。执行错误包含错误码、阶段、最近 API、已调用次数和执行状态。任务不会隐式开启 Undo 或重试写入。长任务可拆分或使用 ReaScript，高频订阅和控制沿用 Realtime Service。

本地 Web 示例通过 `ReaWeb_Open` 启动，按音量筛选选中的轨道。将 SDK 的 `jsfx/examples/native-api` 复制到 `Effects` 后，直接打开效果器界面。切换按钮操作第一条选中轨道的第一个 FX。

图标主题查询返回公开结构前缀中的工具栏位图信息。按名称查询可判断资源是否存在，已识别的工具栏位图另附采样像素。设备上下文可用于 LICE 绘图，源系统位图销毁后失效。旧版 screenset 入口复用类型化状态回调。`LICE_LoadPNG` 和 `LICE_LoadPNGFromResource` 可传入已有位图作为解码目标，成功时返回同一句柄。Windows 上，`LICE_LoadPNGFromResource` 接受资源名或编号。模块参数传 `null` 使用宿主程序，也可传 `{nativeModule:id}` 使用通过 `ReaWeb_PublishNativeObject` 发布的模块或资源映射。`ShowPopupMenu` 的 ctx 参数可传轨道或媒体项句柄，类型须与菜单名对应。

`LICE__GetBits` 返回 `{width, height, pixels}`，最多 8,192 个像素。位图没有像素存储时返回 `null`。用 `method(bitmap, 'ReadPixels', x, y, width, height)` 和 `method(bitmap, 'WritePixels', x, y, width, height, pixels)` 访问自有 LICE 位图的矩形区域。坐标从左上角起算，像素按行传递为 SDK 打包整数，每次最多 8,192 个。写入需要 Native 写权限。

`LICE__GetBits(bitmap, 'view')` 返回 `{view, width, height, rowSpan, flipped}`，可用 `method(view, 'ReadSpan', offset, count)` 或 `method(view, 'WriteSpan', offset, pixels)` 访问实时像素。偏移从第一个物理行的首像素起算。每次仅访问同一行内最多 8,192 个可见像素。存储改变后视图失效。

传 `'storage'` 可跨物理行访问像素和行尾填充。首次用该模式访问当前存储时，行尾填充初始化为零。每次读写最多 8,192 个像素。

`PCM_Sink_ShowConfig(config, size, parent)` 接受已安装编码器的四字节标记，或当前文档从配置窗口读回的完整配置。传入准确的字节数，父窗口用 `'self'` 或已校验的宿主窗口句柄。用 `native.read(handle)` 读取配置，用 `native.release(handle)` 关闭窗口。`PCM_Sink_Create` 和 `PCM_Sink_CreateEx` 接受最高 128 声道、1.536 MHz，实际格式取决于编码器。

显式传入 WAVE、AIFF、CAF 或 WavPack 配置时，`PCM_Sink_CreateEx` 支持最多 512 声道、最高 4 MHz，启用 `buildpeaks` 时适用相同上限。显式 FLAC 配置在 1–999 Hz 下支持最多 8 声道，也可启用 `buildpeaks`。使用四字节 FLAC 标记或当前文档从宿主对话框读取的完整配置时，高于 1.536 MHz 至 4 MHz 也可请求最多 8 声道，编码器可能返回 `null`。超出常规采样率区间或超过 128 声道时，`声道数 * 采样率 * 8` 须在有符号 32 位整数范围内。Windows REAPER 7.86 会把请求的 1 Hz AIFF 写成 2 Hz。Windows 验收中，REAPER 的 CAF 解码器未能可靠读回超过 128 声道的测试文件。

已安装的原生编码器可通过 `ReaWeb_PublishNativeObject` 以 `REAWEB_NATIVE_ENCODER_PROFILE` 发布 `ReaWeb_NativeEncoderProfile`。取得宿主文件权限后，可在 `PCM_Sink_CreateEx` 的 `cfg` 传入 `{nativeEncoderProfile: id}`。配置字节数、声道数、采样率和 `buildpeaks` 须与描述符完全一致，并满足相同的数值上限。桥接保留配置副本直到输出对象释放。编码器须保持加载直到相关输出对象全部释放。

`method(sink, 'WriteDoubles', {buffer, samples}, frames, channels, offset, spacing)` 接收由等长声道平面依次排列的文档缓冲区。`samples` 是全部双精度采样值的数量，`offset` 和 `spacing` 以单个声道平面内的采样点计。传入缓冲区句柄可省去 QuickJS 在执行时限内转换大型嵌套数组的开销。

原生编码器扩展可为已安装的格式发布有效的 `ReaWeb_NativeEncoderConfig`。创建 sink 时传入 `{nativeEncoderConfig:id}` 和准确的配置字节数。sink 保留独立副本。

`PCM_Sink_Create` 和 `PCM_Sink_CreateEx` 可传 `null` 配置及长度 `0`，由宿主选择默认配置。

注册表收录 REAPER 7.86 的 879 项声明。参数与平台限制见 `describe(name).constraint`。`AddRemoveReaScript(add, section, path, commit)` 和 `ExecProcess(cmdline, timeoutmsec)` 经 REAPER 确认后转发 SDK 参数。两项均需宿主界面和动作授权。命令行、脚本路径和进程结果受 Native 通用数据上限约束。REAPER 在活动 ReaScript 结束后显示 `ReaScriptError` 提交的诊断。Lua 的终止前缀属于 Lua 包装层。`SetRenderLastError` 提交由宿主在创建输出 sink 时读取的诊断。

REAPER 报告文件型 VST3 预设时，`TrackFX_GetPreset` 在 `out.presetnameOut` 中返回完整 `.vstpreset` 路径。容量按字节计算，包含结尾的空字符。

LICE 位图传输支持 WDL 混合模式，以及双线性、源 alpha 和忽略缩放标志。`LICE_ScaledBlit` 将混合操作 6–239 原样传入 SDK。REAPER 7.86 软件位图在已测组合下保持像素原值。`LICE_ScaledBlit` 按 1/256 量化增益。普通复制支持 −32895.5 至 32897.5，加法和减淡支持 ±32896.5。三者启用源 alpha 后支持 −32768 至 32767.99609375。乘法支持 −127.5 至 129.5，叠加支持 ±257.00390625，HSV 调整支持 −174.01171875 至 174.0078125。`LICE_Blit` 和 `LICE_ScaledBlit` 的整数路径可复制通道。需重采样的通道模式由宿主渲染器处理，Windows 软件路径保持像素原值。`SetMouseModifier` 支持 SDK 的重置值 `-1` 和用于动作选中及移动标志的 `1024` 位。`GetSetRegionOrMarkerInfo` 的 `B_*` 属性可传布尔值写入。

`WDL_VirtualWnd_ScaledBlitBG` 接受位图句柄或 `{bitmap, margins?, outside?, alphaFlags?}`，支持 WDL 区域标志。几何参数须符合 WDL 整数运算范围。分块边距按 `[左, 上, 右, 下]` 顺序，以 1 为起点。任一内边距不为正时，SDK 缩放整张图并忽略 `outside`。源位图容得下内外边带时，外边距可大于对应内边距。键盘加速键消息接受 `{key, down, system?, repeat?, scanCode?, extended?, altContext?, previous?, time?, point?}`。`AddCustomizableMenu` 接受已注册的原生 `accel_section` 名称，传 `null` 使用主动作分区。对有效设备查询越界的 `joystick_getpov` 索引时，返回 SDK 定义的 `655.35`。

编码器配置、撤销快照、播放和独奏状态切换、FX 操作、窗口停靠、动作选择器及音频与 MIDI 设备初始化均在主线程完成。这些操作的同步宿主耗时与 JavaScript 执行预算分开核算。

查询 `GetSet…Info_String` 时传入 null 或初始文本，从 `out` 的同名字段取值。写入时传字符串并读取 SDK 布尔返回值。`ResolveRenderPattern` 接受空路径，输出传 null 和零容量可查询所需字节数，再次调用后从 `out.targets` 读取文件名数组。

通过 `method(handle, name, ...args)` 调用托管 SDK 接口。变调器设置采样率和声道数后，通过 `BufferDone(samples)` 提交交错采样，使用 `GetSamples(frames)` 读回。`ResamplePrepare(frames, channels)` 返回需要提交的输入帧数，`ResampleOut(samples, outputFrames)` 返回交错输出。重采样器的 `Extended` 接受官方 `RESAMPLE_EXT_*` 整数，支持模式选择、输入或输出进料、预分配和小数位置重置。进料模式传布尔值。变调器支持声道上限与输出 BPM 操作。PCM sink 的 `WriteDoubles` 接受按声道排列的采样数组，也可读取格式和位深、查询峰值、设置速率与处理块时间。格式专属操作由 `Extended` 返回 SDK 状态。MIDI 事件列表使用 `{frameOffset, bytes}`，游标以字节计。

`PCM_Sink_GetExtension` 对空配置和不足四字节的配置使用宿主默认扩展名。未知四字节编码器标识返回空字符串。

宿主默认编码器为 WAVE 时，`PCM_Sink_CreateEx` 在扩展采样率或声道数模式下接受 `cfg = null` 和 `cfg_sz = 0`。输出文件始终包含 WAVE 数据。有符号字节率上限仍然适用。

MP3 和 Opus 可接受 1–999 Hz 以及高于 1.536 MHz 至 4 MHz 的扩展输入范围。使用四字节标记或当前文档从宿主对话框读取的完整配置时，均可请求最多 8 声道。MP3 请求 3 至 8 声道时，`WriteDoubles` 须按 `GetNumChannels` 返回的实际声道数传入采样。低于 200 Hz 时，单次写入最多接受 `floor(65536 * sampleRate / (200 * channels))` 帧。编码器写入低采样率数据的耗时单独计量。输出采样率由已安装编码器决定。

四字节 Vorbis 格式标记（`vggo`）或完整配置在 1 Hz 至 4 MHz 可请求最多 255 声道，仍须符合字节率限制。宿主无法创建编码器时返回 `null`。完整配置可从当前文档的宿主对话框读取，也可由原生扩展发布。低于 200 Hz 时，`WriteDoubles` 单次写入上限为 `max(N, floor(65536 * sampleRate / (200 * channels)))` 帧。声道数与 `GetNumChannels()` 一致时 `N` 为 256，否则为 16。输入序列化后超过 256 KiB 时，可用托管缓冲区传入分声道采样数据以保持块长。低采样率或超过 128 声道的 Vorbis 使用 `WriteDoubles` 时，脚本时限会补偿宿主同步编码耗时。

`method(pitch, 'Extended', 1)` 查询 `REAPER_PITCHSHIFT_EXT_GETMINMAXPRODUCTS`，返回 `{returnValue, out: {minimum, maximum}}`。两个输出参数可省略或传 `null` 以读取对应值。传 `{omit: true}` 可跳过对应输出，跳过或不可用的值返回 `null`。第三个原生指针可省略或显式传 `null`。

`BufferDone` 和 `ResampleOut` 的输入可传 `{buffer, samples}`，其中 `samples` 是交错采样值数量。`GetSamples(frames, outputBuffer)` 与 `ResampleOut(input, outputFrames, outputBuffer)` 返回实际写入的 `{frames, buffer}`。用 `ResamplePrepare(frames, channels, true)` 准备较大的托管块。托管块最多 131,072 个双精度值。实际帧数由 SDK 返回，变调输出可能需要分多次读取。常规执行预算为 25 ms。托管变调读取在 SDK 内的耗时另计，每个 `run()` 任务最多另计 50 ms。

如需分步提交变调输入，用 `method(pitch, 'GetBuffer', frames, inputBuffer)` 准备交错采样块。从文档缓冲区的字节偏移 0 开始写入，再用 `method(pitch, 'BufferDone', framesFilled)` 提交前缀帧。`Reset` 可取消待提交的块。

`PCM_Source_CreateFromSimple(null, relativeWavPath)` 打开入口目录内最多 2 MiB 的 WAV。支持标准整数 PCM、32 位或 64 位 IEEE 浮点及其 `WAVE_FORMAT_EXTENSIBLE` 子格式。扩展整数格式的有效位左对齐。用 `({channels, rate, samples}, null)` 创建不可变 PCM 源。`samples` 接受内联交错采样，或用 `{buffer, frames}` 指定存有 SDK 双精度采样的缓冲区。

解码器参数传 `{nativeDecoder:id}` 可使用通过 `reaweb_native_objects.h` 发布的原生工厂。成功后由 SDK 持有解码器。指定文件名需要宿主文件访问权限。

拥有宿主文件访问权限时，`PeakBuild_Create` 和 `PeakBuild_CreateEx` 接受 `{copy:source}`。REAPER 用文件型媒体源的独立解码器构建峰值，原源可继续使用。

通过 `method(source, 'Extended', operation, ...args)` 查询有效 PCM 源。结果包含 SDK 状态和具名输出。

| 操作 | 附加参数 | 输出 |
| --- | --- | --- |
| `0x10001`（`OPENEDITOR`） | 仅用于独立 MIDI 源。传 `GetMainHwnd()`，可在其后传两个 `null`。 | `returnValue` |
| `0x10002`（`GETEDITORSTRING`） | 索引 `0` 或 `1`，可传 `null` 跳过编辑器历史输出 | `returnValue`、`out.description`、`out.hadEditor`（跳过时为空） |
| `0x10006`（`GETASSOCIATED_RPP`） | — | `out.path`（需要宿主文件访问权限） |
| `0x10007`（`GETMETADATA`） | 元数据键、字节容量 | `out.value` |
| `0x10008`（`SETASSECONDARYSOURCE`） | 目标编辑器主 take 的源句柄。独立源也可传 `null`。工程 take 可选 `{move: true}` 或 `{share: true}`。 | `returnValue`，移动模式另有 `out.detached`、`out.attached` |
| `0x1000B`（`SETSECONDARYSOURCELIST`） | MIDI 次级 take 源句柄数组、可选 `closeUnlisted` 标志。传 `[], true` 清空。 | `returnValue`，清空时另有 `out.closed`、`out.remaining` |
| `0x1000C`（`ISOPENEDITOR`） | 省略或传 `0` 查询，传 `1` 关闭。末尾可传 `null` 省略标志输出。 | `returnValue`（SDK 状态）、`out.flags`、`out.hidden` |
| `0x1000D`（`SETEDITORGRID`） | 以全音符为单位的网格间距、整数摇摆模式、摇摆量 | `returnValue` |
| `0x10010`（`GETITEMCONTEXT`） | — | `out.item`、`out.take`、`out.track`（已校验的工程句柄或空值） |
| `0x10004`（`SETITEMCONTEXT`） | 当前工程的媒体项及其 take，源须声明同步读取 | SDK 返回值 |
| `0x10005`（`ADDMIDIEVENTS`） | `{events, frames, sampleRate, time?, itemTime?, playRate?, latency?, mode?, quantize?, quantizeCutoff?, pooled?}` | `returnValue` |
| `0x10012`（`GETBITRATE`） | — | `out.bitrate` |
| `0x10013`（`ENUMMETADATA`） | 索引 | `out.key`、`out.value` |
| `0x10014`（`GETINFOSTRING`） | 字节容量 | `out.value` |
| `0x10009`（`SHOWMIDIPREVIEW`） | 文档自有 MIDI 事件列表或 `null` 停止 | `returnValue` |
| `0x20008`（`WRITE_METADATA`） | 入口目录内的相对路径、有序 `[key, value]` 对、标志 `0–3`，默认 `2` | `returnValue` 返回 SDK 状态 |
| `0x40000`（`GETBPMANDINFO`） | — | `out.bpm`、`out.offset`（秒） |
| `0x80000`（`GETNTRACKS`） | — | `returnValue`（轨道数）、`out.channelMask` |
| `0x80001`（`GETTITLE`） | — | `out.title` |
| `0x80002`（`ENUMTEMPOMAP`） | 索引 | `out.change: {time, qn, bpm, numerator, denominator, linear}` |
| `0x80004`（`GETNOTATIONSETTINGS`） | 选择值 `0`、`1` 或 `2` | `returnValue`，以及对应的 `out.keySigMap`、`out.semitones` 或 `out.clef1` 与 `out.clef2` |
| `0x90001`（`WANT_TRIM`） | — | `out.samples`（十进制字符串）、`out.start`、`out.end` |
| `0x90004`（`EXPORTTOFILE`） | 应用目录内的新 `.mid` 或 `.midi` 路径 | `returnValue` |
| `0x90006`（`ENUMSLICES`） | `null` 查询数量，索引查询吸附偏移，索引后传 `true` 请求自有解码器 | `out.count`、`out.bpm`、`out.offset`、可选 `out.decoder` |
| `0x90008`（`SETPREVIEWTEMPO`） | `0` 请求跟随工程速度，或指定 1–2,400 BPM。需要写权限 | `returnValue`（源返回的原始状态） |
| `0x90009`（`GETRAWMIDIEVENTS`） | `{sampleRate, frames, start?, bpm?}` 及 SDK `RAWMIDI` 标志 | `out.events`（自有事件列表） |
| `0x9000B`（`NOTIFYPREVIEWPLAYPOS`） | 预览位置（秒），停止传 `null`。需要写权限 | `returnValue`（源返回的原始状态） |
| `0x9000C`（`SETSIZE`） | 以四分音符计的起点和终点，可选 `true` 调整共享池 | `returnValue`、`out.start`、`out.end` |
| `0x9000D`（`GETSOURCETEMPO`） | — | `out.bpm`、`out.timeSignature`（高字节为分子）、`out.previewTempo` |
| `0x9000E`（`ISABNORMALAUDIO`） | — | `returnValue`（SDK 导出分类） |
| `0x90011`（`GETHASH`） | — | `out.hash`（无符号十进制字符串） |
| `0x90012`（`GETIMAGE`） | 可选建议尺寸 `{width, height}` | `returnValue`、`out.bitmap`、`out.width`、`out.height` |
| `0x90013`（`NOAUDIO`） | 省略参数以查询 `audioOnly`，传 `null` 跳过输出指针 | `returnValue`、`out.audioOnly`（跳过时为空） |
| `0x90014`（`HASMIDI`） | — | `out.offset`（首个 MIDI 事件） |
| `0x90015`（`DELETEMIDINOTES`） | 以全音符计的最短音符长度、可选的仅尾部布尔值，以及允许编辑共享池的可选 `true` | `out.deletedNotes`（实际删除数量）、`out.reportedDeleted`（SDK 标志） |
| `0x90016`（`ENUMCUES_EX`） | 索引 | `out.cue` |
| `0x90017`（`GETGUID`） | — | `out.guid` |
| `0x90018`（`GETNOTERANGE`） | — | `out.low`、`out.high` |
| `0x90020`（`PPQCONVERT`） | 位置、SDK 模式 0–4 | `out.position` |
| `0x90021`（`COUNTMIDIEVTS`） | — | `out.notes`、`out.cc`、`out.text` |
| `0x90023`（`GETSUGGESTEDTEXT`） | — | `returnValue`、`out.text`（无结果时为空） |
| `0x90024`（`GETSCALE`） | SDK 选择位、可选名称字节容量 | `returnValue`、`out.name` |
| `0x90026`（`GETGRIDINFO`） | — | `out.grid`、`out.swing`、`out.noteLength` |
| `0x90031`（`GETPOOLEDMIDIID2`） | — | `out.guid`、`out.users`、`out.firstTake`（已校验的工程句柄） |
| `0x90032`（`GETSETMIDICHANFILTER`） | 省略参数读取，传入有符号 32 位掩码写入 | `returnValue`，读取时返回 `out.mask`（未写入时为 `null`） |
| `0x90040`（`GET_LYRICS`） | 字节容量、标志 0–3 | `out.lyrics`、`out.bytes` |
| `0x90041`（`SET_LYRICS`） | 以制表符分隔的拍位与歌词对，例如 `"1.1.2\t首句\t"` | `returnValue` |
| `0xC0100`（`GETLAPPING`） | 采样容量、可选文档缓冲区 | `returnValue`（采样数）、`out.samples`（采样值或传入的缓冲区） |
| `0xC0105`（`SET_IGNTEMPO`） | `{enabled, flags?, bpm, numerator, denominator}` | `returnValue` |
| `0xC0106`（`GET_IGNTEMPO`） | — | `out.tempo` 的 `enabled`、`flags`、`bpm`、`numerator`、`denominator` |

每次按 SDK 返回值递增提示点索引，返回零时结束。`GETITEMCONTEXT` 返回零时仍可能在 `out` 中提供有效句柄。`NOAUDIO` 分别转发源状态和可选的仅音频标志。Windows REAPER 7.86 下，实测 PNG 和 JPEG 返回 `1`，纯 AAC MP4 返回 `0` 且 `audioOnly: true`。源写入操作需写权限。速度覆盖接受大于 0 且不超过 10,000 的 BPM，拍号分子与分母为 1–255，`flags` 范围为 0–3，默认为 `0`。

`SETITEMCONTEXT` 需要写权限，并要求原生工厂为所返回的确切源实例声明 `REAWEB_SOURCE_ITEM_CONTEXT_SYNC_V1`。在 `PCM_Source_CreateFromType`、`PCM_Source_CreateFromFile` 或 `PCM_Source_CreateFromFileEx` 的工厂调用中，通过 REAPER 的 `GetFunc` 解析 `ReaWeb_DeclareSourceItemContext`。已校验的 item 和 take 指针只可在本次调用中同步读取。声明接口见 SDK 包中的 `reaweb_pcm_source.h`。

```javascript
const result = await reaper.native.run(
  'return method(...input)',
  [source, 'Extended', 0x10004, item, take]
)
```

`ISOPENEDITOR` 查询返回 `0` 表示关闭，`1` 表示打开，`2` 表示已作为次级源打开。标志第 0 位表示编辑器隐藏。关闭操作需要写权限及宿主界面权限，可再次查询确认关闭结果。`SETEDITORGRID` 需要写权限。传 `0.25, 1, 0.37` 设置四分音符网格和 37% 摇摆。`GETSETMIDICHANFILTER` 的第 0 位对应 MIDI 声道 1，第 15 位对应声道 16。掩码 `0x8001` 启用声道 1 和 16。

`OPENEDITOR` 和 `SETASSECONDARYSOURCE` 需要写权限及宿主界面权限。页面持有且未挂接的独立 MIDI 源可直接请求开窗，或传入已打开的主 MIDI take 源或 `null` 请求挂接，无需创建 take。REAPER 7.86 实测独立内存源和文件源均返回 `0`。用 `ISOPENEDITOR` 确认实际状态，释放前用 `ISOPENEDITOR(1)` 解除已有挂接。

使用工程 take 时，两个源应分别来自当前工程的不同 MIDI take。默认挂接模式要求接收方的编辑器状态为 `0`，目标编辑器处于活动状态。

传入 `{share: true}` 可将次级 take 挂接到第二个已打开的编辑器，保留原挂接并返回 SDK 状态。该 take 须仅在另一个编辑器中作为次级源使用。共享模式不接受托管临时 take。关闭任一编辑器后，另一编辑器仍保留挂接。

传入 `{move: true}` 可在一次请求中解除次级源，再挂接到目标编辑器。另一个 MIDI 编辑器处于活动状态时，可以指定已打开的非活动目标。桥接先验证目标和源的归属，再解除源，并保留当前焦点。确认挂接后返回 `1`，挂接未完成时返回 `0`。解除成功但挂接失败时，`out.detached` 为 `true`，`out.attached` 为 `false`，可用同一模式重试。源已挂接到目标时直接返回成功。

文件型 MIDI 源可先交给工程 take，再挂接到编辑器。此后由 take 持有源，删除 take 时释放。

`method(primaryTake, "ActivateMidiEditor")` 需要宿主界面权限。可激活已打开的浮动或停靠 MIDI 编辑器，保持鼠标位置。macOS 和 Linux 需已有活动 MIDI 编辑器才能查找目标。仅在 REAPER 确认目标编辑器及 take 已激活时返回 `true`。

`method(track, "AttachMidiFile", path, primaryTake, position)` 在当前工程的指定轨道创建临时媒体项和 take，把文件型 MIDI 源交给 take，再挂接到 `primaryTake` 所在的已打开编辑器。路径须为绝对路径，位置以秒为单位，默认为零。该方法需要写权限、宿主界面权限和宿主文件权限，沿用 `{move: true}` 的编辑器校验。

`method(track, "AttachMidiEvents", {length, events}, primaryTake, position)` 在同一编辑器挂接内存 MIDI take。`length` 和 `position` 以秒为单位，`events` 为最多 64 KiB 的 `MIDI_SetAllEvts` 打包字节。需要写权限和宿主界面权限，沿用相同的挂接句柄、释放和保存清理。

```javascript
const attachment = await reaper.native.run(
  'return method(...input)',
  [track, 'AttachMidiFile', midiPath, primaryTake, 2.5]
)
try {
  const { attached } = await reaper.native.read(attachment)
  if (attached) await editInMidiEditor()
} finally {
  await reaper.native.release(attachment)
}
```

释放先解除挂接，再删除临时媒体项。同一文档及工程内可重复释放。宿主拒绝解除或删除时，返回 `RESOURCE_BUSY`，可用原句柄重试。关闭文档或切换工程会使句柄失效，尚未完成的清理会在宿主线程重试。

临时媒体项存在期间按普通工程媒体项处理。可先释放再保存，也可在 `Main_SaveProjectEx` 的第四个参数传入 `{releaseMidiAttachments: true}`，合并清理与保存。该模式仅限当前工程，支持标志 `0` 或 `8`，需要工程 I/O、写权限和宿主界面权限。

```javascript
await reaper.native.run(
  'return Main_SaveProjectEx(...input)',
  [0, projectPath, 8, { releaseMidiAttachments: true }]
)
```

目标应为现有目录下的绝对路径。未授予宿主文件权限时，目标须解析到应用目录内。桥接会释放当前工程中仍在跟踪的托管挂接，包括其他文档持有或等待清理的挂接。任一媒体项无法安全移除时，返回 `RESOURCE_BUSY` 并中止保存，已完成的释放继续生效。

当前工程有托管 MIDI 挂接时，REAPER 的普通保存动作会先释放挂接，再继续保存到已有的可写工程文件。另存以及当前文件不可写时，桥接先询问目标路径，必要时再确认覆盖。取消任一提示都会保留挂接，清理失败会中止保存。桥接另存写出工程并更新当前文件名。原生另存的复制、移动媒体选项只在原生对话框中提供。REAPER 自带定时备份仍会保存工程中当时存在的媒体项。

显式另存可在选项中加入 `media`。使用标志 `8`、宿主文件权限和新的 `.rpp` 路径。支持 WAVE、AIFF、FLAC、MP3 和 Ogg Vorbis，以及单层内置 `SECTION` 包装。桥接把文件复制到同级的新媒体目录并重连对应 take。`SECTION` 保留裁切边界和反向状态。

```javascript
const result = await reaper.native.run('return Main_SaveProjectEx(...input)', [
  0, projectPath, 8,
  { releaseMidiAttachments: true, media: { mode: 'copy', takes: [take] } }
])
```

`mode: 'move'` 还须传入 `exclusive: true`，声明源文件只供此工程使用。移动要求工程从未保存、Undo 和 Redo 历史为空，且源文件位于应用目录内。其他已打开工程的引用、硬链接和不支持的包装源会阻止移动。验证已保存的引用及文件字节后才移除原文件。返回 `files`、`removed` 和 `retained` 路径数组。

移动可传入 `releaseCachedFiles: true`，需要宿主共享配置权限（512）。Windows 遇到共享冲突时调用一次 `reduce_open_files(2)`，重新核验工程引用、文件身份和字节后再尝试删除。macOS 和 Linux 使用常规文件删除，文件打开时也可解除目录项。无法删除的文件保留在 `retained` 中。

移动返回 `retry` 时，可调用 `method(retry, 'Retry')` 继续移除保留的原件，无需再次保存。句柄归当前文档和原工程所有。重试检查已保存工程未被更改、打开工程的引用、同目录备份、撤销历史、文件身份和字节，返回 `removed` 和 `retained`。完成后释放句柄。

```javascript
if (result.retry) {
  const pending = await reaper.native.run('return method(...input)', [result.retry, 'Retry'])
  if (pending.retained.length === 0) await reaper.native.release(result.retry)
}
```

桥接不自动创建撤销记录。显式撤销可移除媒体项，此时 `read` 返回 `attached: false`。

`SETSECONDARYSOURCELIST` 同样需要写权限及宿主界面权限，通过当前活动 MIDI 编辑器的主 take 源调用。数组中的源须各不相同，来自当前工程的 MIDI take，且处于关闭状态或已挂接到该编辑器。`closeUnlisted` 默认 `false`，接受布尔值或 `0`／`1`。非空列表传 `true` 会解除列表之外的次级源。

桥接收到 `[], true` 后逐个解除工程内 MIDI 次级 take 源。主编辑器仍打开且次级源已清空时返回 `1`，清空不完整时返回 `0`。`out.closed` 是确认已解除的数量，无法确认最终编辑器状态时 `out.remaining` 为 `null`。已解除的源在重试时保持关闭。若另一已验证的编辑器也枚举到同一 take，桥接会保留该源。Windows REAPER 7.86 的原生空列表调用会保留现有挂接。

`PCM_Source_BuildPeaks` 可为文档自有 WAV 快照以及用宿主文件权限打开的文档自有源创建缓存。获得宿主文件权限后，借用的 WAVE、AIFF、FLAC、MP3、Ogg Vorbis、Opus、WavPack 和已校验的 MIDI take 源使用独立副本。音频副本保留最多 20 层 `SECTION` 的裁切边界和反向状态。macOS 和 Linux 上借用的 WAVE、OPUS、WAVPACK 源最多支持 22 层。复制深层嵌套源可能阻塞宿主线程数秒。文件型 REX take 源使用独立副本，最多支持一层 `SECTION`。模式 `0` 返回 0 时无需继续构建。启动后，用模式 `1` 持续构建，再用模式 `2` 结束。对活动的借用源构建调用 `release(handle)` 可结束构建并释放副本，媒体项删除后也可调用。启动新的借用源构建时，会回收此前失效的副本。

最多包裹十六层 `SECTION` 的文件型 `VIDEO` 源可为带音轨的媒体构建音频峰值，包括带画面的媒体。原解码器和独立副本须均能提供可用音频，且流类型、声道数和正采样率一致。

`GETLAPPING` 支持最多 8,192 个内联采样或 131,072 个缓冲区采样。用 `ReadDoubles` 读取托管采样，返回数量之后的缓冲区内容保留原值。实际数据由媒体源提供。

`GETEDITORSTRING` 和 `GETSUGGESTEDTEXT` 在宿主任务内从已验证的加载模块存储中复制文本，最多 4,095 个 UTF-8 字节。Windows 同时检查地址所在区域的只读属性。无法验证的指针返回 `NATIVE_UNAVAILABLE`。

`GETIMAGE` 在确认 PNG 或 JPEG 静态图像源的位图位于加载模块后同步复制。建议尺寸和返回尺寸均限 1024 × 1024。返回的文档位图可独立于源读取，通过 `reaper.native.release` 释放。

`SHOWMIDIPREVIEW` 需要写权限和宿主界面权限。对工程 take 的 `MIDI` 源传入 `null` 可请求停止全部试听音符并读取 SDK 状态。仅凭返回值无法确认实际发声。

工程 MIDI take 仅在活动编辑器中打开时，可传入 MIDI 事件列表。桥接保留独立副本，调用返回后即可释放原列表。关闭编辑器窗口后回收副本。每个窗口最多保留 2048 份，累计事件预算为 16 MiB。REAPER 7.86 实测主源读取列表，次级源返回 `0`，均未在轨道上采集到试听音符。

文档持有的独立 PCM 源须由原生工厂通过 `ReaWeb_DeclareSourceMidiPreview` 声明试听契约。`REAWEB_SOURCE_MIDI_PREVIEW_COPY_V1` 表示提供方在返回前复制所需事件。`REAWEB_SOURCE_MIDI_PREVIEW_RETAIN_V1` 允许异步读取桥接自有副本。传 `null` 请求停止，确认后才回收副本，未确认时停止或替换返回 `RESOURCE_BUSY`。开始调用结束即可释放原列表。源销毁返回前须停止所有读取。

`REAWEB_SOURCE_MIDI_PREVIEW_COMPLETION_V1` 还允许提供方按启动时复制的代次确认自然结束。`method(source, 'AuditionStatus')` 在宿主线程查询提供方，返回 `{active, generation}`。代次为十进制字符串。`active` 表示提供方尚未确认释放当前列表。宿主在正常调度中轮询仍持有列表的源，页面闲置时也会执行。提供方确认当前代次结束或确认停止后，桥接才回收私有列表。

`WRITE_METADATA` 需要写权限和宿主文件访问权限。标志位 `1` 合并元数据，标志位 `2` 要求另存并禁止原地更新。要保留原文件，请用 `2`（默认）或 `3`。

传入 `0` 或 `1` 时，**即使指定新路径，解码器也可能改写原文件**。源须由当前文档持有，并从入口目录内无其他硬链接的普通文件打开。已有路径只能指定源文件本身。SDK 返回 `1` 表示生成新文件，`2` 表示原地更新，`0` 表示未更新。使用源格式识别的键，最多传入 256 对，键和值的存储合计最多 64 KiB。

写入 MP3 的标准 ID3v2 标题帧 `TIT2` 时使用 `TITLE`。REAPER 7.86 可能将 `ID3:TIT2` 保存为自定义文本字段。

对 MIDI 源，`GETNOTATIONSETTINGS` 的 `0` 复制原生调号表，每组四个数值，最多 8,192 个。`1` 读取以半音计的显示移调。`2` 返回无符号原始谱号码，宿主未写入时为 `null`。Windows REAPER 7.86 重开工程后保留独立的下谱表谱号，原生查询仍只写入 `clef1`。

`GETRAWMIDIEVENTS` 从工程 MIDI take 读取最多 65,536 帧。标志 `1` 仅返回音符，`2` 不过滤，`3 | (channelMask << 4)` 按声道读取。用完后释放返回的事件列表。

`ADDMIDIEVENTS` 使用文档自有的事件列表。`latency` 将有符号秒数原样传给 SDK，默认值为 `0`。事件位置由源决定。`mode` 默认为 `-1`（原样追加）。`-2` 追加事件并跳过默认 CC 曲线，`0` 表示叠录，`1` 表示替换，`0x10000 | channelMask` 表示按声道替换。`0x10000` 不选中任何替换声道，输入事件仍交由 SDK 处理。叠录和替换要求事件有序，每条至少三个字节，音符在同一块内完整配对。以上模式可通过 `pooled: true` 显式应用到共享池。

叠录和替换的 `quantize` 接受以四分音符计的正数网格，或 `{quantamt, quantstrength?, swingamt?, range_min?, range_max?, sizemode?, movemode?}`。强度为 1–100，默认 100。摇摆为 0–100，默认 0。范围为有序百分比，默认 0–100。长度模式 `0` 保留时长，`1` 量化音符终点。移动方向 `-1` 仅提前，`0` 允许双向，`1` 仅延后。

启用量化后，可用 `quantizeCutoff` 指定相对于写入块起点的秒数上限。传 0 禁用该上限。替换写入可保留录音块的截止值，无需启用量化。宿主可能把音符起止裁到同一位置。

`method(source, 'ConvertMidiToInProject')` 在停止状态下将活动 take 的文件型 MIDI 转为工程内源。需要写入和宿主 UI 权限，保留媒体项选区并生成一条撤销记录。原 MIDI 文件保留。转换后，用 `GetMediaItemTake_Source` 重新获取源再编辑。

`method(source, 'BeginMidiWrite', {sampleRate, time?, mode?, pooled?, singleCycle?, splitCycles?, subframeCycles?, cycleNotes?, overlap?, ccBoundary?, ccTolerance?, ccInterpolation?})` 为停止状态下的工程内 MIDI take 暂存多个写入块。`time` 使用工程秒数，默认是媒体项起点。模式可选全替换（默认 `1`）或声道掩码。传 `pooled: true` 编辑共享源的全部成员，提交时会复验成员列表。

传 `singleCycle: true` 可写入同一源循环。传 `splitCycles: true` 可在循环边界拆块。可编辑 CC 也接受落在两个输入帧之间的边界，要求宿主 PPQ 能确定事件所属轮次，且舍入结果留在该轮写入范围内。两个模式均可与 `pooled: true` 一起用于共享源。默认要求音符在本轮结束，各块映射到的源 PPQ 区间互不重叠。控制器覆盖状态在循环边界重置。源的修改会反映在各个重复轮次。桥接会在速度标记处拆块，并细分渐变区间。帧区间无法对齐时，提交会在写入前拒绝。普通写入最多支持 128 个映射块。可编辑 CC 直接映射最多 4,096 个区间，保留原音符事件。一个会话最多暂存 64 个块和 4,096 个事件，含自动生成的事件。暂存块达到上限后，可合并较早的相邻 CC 块，为后续写入腾出空间。同一段的相邻块可共用暂存。可编辑 CC 区间可跨非整数帧间隔共用暂存。`overlap: "lastWins"` 下，回跳和相互重叠的写入也可共用暂存，每段保留原始帧起点和提交顺序。遇到非整数 PPQ 边界时，映射保留原逻辑分割。各控制器仍按各自的区间舍入和覆盖。提交顺序保持原样。写入块须在媒体项范围内。启用 `splitCycles: true` 后，可用 `subframeCycles: true` 和按声道掩码的 `overlap: "lastWins"` 替换亚帧接缝两侧的闭合音符。每对起止事件舍入后须占据本轮两个不同的刻度。

开启 `splitCycles` 后，可选 `cycleNotes: 'retrigger'`，在边界前结束持音并在下一轮以原力度重触发，源区间须互不重叠。也可选 `overlap: 'lastWins'`，按暂存顺序执行声道掩码替换。后块覆盖其源 PPQ 区间，跨界音符保留区间外的片段并补齐起止事件。同一源循环内连续写入块的音符先配对再合并。同声道同音高的歧义重叠可用 `WriteRawMidi` 原样写入。

启用 `subframeCycles: true` 后，按声道掩码的 `cycleNotes: "retrigger"` 可在源末刻度结束跨界音符，在下一轮第零刻度以原力度重触发。每段音符须占据两个不同刻度。重触发可与 `overlap: "lastWins"` 组合，先按轮次拆分，再按提交顺序替换重叠的源区间，保留区间外可配对的片段。按声道掩码的重触发模式也可同时写入可编辑 CC。`overlap: "lastWins"` 也可混写闭合音符和可编辑 CC。两种混写均使用 `ccBoundary: "restore"` 和 `ccTolerance: {editable: true, value, ticks}`。独立 7 位控制器及完整 14 位配对适用现有曲线及舍入规则。音符和 CC 共用一条撤销记录。

`cycleNotes: 'hold'` 在相邻两轮间追加唯一配对的持音。连续写入轮尾 Note On 和下一轮轮首 Note Off，桥接生成原始事件并保留源长度。每个声道和音高须在原始源中未使用，在会话内只接受一对事件。事件须避开精确循环边界，且持音短于一轮。此模式仅接受音符，省略替换 `mode`，使用连续写入。REAPER 停止或跳转时释放已响的音符。从持音中途起播时，宿主可能只播放后续 Note Off。

`lastWins` 仅替换该块写入的 CC 声道和编号。区间内的普通 CC 点及完整曲线可被覆盖，未涉及的曲线保留。默认在边界切入同一 CC 曲线时拒绝提交。新增 CC 在同一 PPQ 的新起音之前生效，并可保持到下一个点。合并提交及回滚均核对全部池成员的原始事件。

为 `lastWins` 传 `ccBoundary: 'restore'` 可保留区间外的阶梯或线性段，并在右边界恢复已知的原值。独立 7 位控制器支持 CC 1–31（除 6）、70–79 和 91–95。线性补点须能用整数 MIDI 值精确表示，生成的恢复点须位于源循环内。静音、同刻度重复或无法精确切分的曲线仍受限。

同时可传 `ccTolerance: {value, ticks}`，显式允许独立 7 位 CC 的采样近似。`value` 是 MIDI 值的最大差，取整数 0–127。`ticks` 是最大时序偏差，取源 PPQ 的 0–1 刻度。桥接以 120 BPM、48 kHz 解码独立源副本，将边界穿过的单调线性或 Bézier 段转换为阶梯点。超过任一容限或事件上限时在写入前拒绝。此模式要求源在该时基下不超过 8 秒，且 take 倍率为 1、源偏移为 0。

在 `ccTolerance` 中传 `editable: true`，可保留写入区间外的可编辑 Bézier 段。独立 7 位 CC 和完整的 14 位 CC 对均可跨多段原曲线。源 PPQ 由宿主按 take 倍率和源偏移解析。启用 `splitCycles: true` 后，默认可写入相邻两轮的非重叠区间。显式传 `ccTolerance.crossCycle: 'lastWins'` 后，可跨相距较远的源周期写入。重叠的源 PPQ 以后提交的块为准，仍受会话的写入块和事件上限约束。各轮共享同一编辑结果。成对写入须在同一块的同一帧先传 MSB，再传 LSB。容限针对完整值和时序，原生形状保存在 MSB。仅编辑成对 CC 时，`value` 上限为 16,383。同时编辑 7 位 CC 时，上限为 127。

相邻源区间合并。写入区间两侧须有已知锚点，且源 PPQ 分辨率须为整数。长曲线可独立验证多个窗口。重叠窗口合并后若超过 16 秒，可在写入区间外的保留锚点处分段。相邻窗口均覆盖该锚点，原生解码必须在接缝处一致。`ccTolerance.verificationSeconds` 为每条曲线设定累计验证预算，按 120 BPM 计算，范围 1–256 秒，默认 128 秒。每条曲线最多使用 768 个拟合锚点。每个窗口从前方锚点的前一个音频块开始，覆盖后方锚点，在 120 BPM 下最长 16 秒。`ccTolerance.maxAnchors` 可为每个窗口设定 48–96 个拟合锚点，默认 48。桥接保留未触及的锚点和张力，全部窗口通过原生解码后一次提交，可整体撤销。

累计预算约束解码的源时长。宿主任务另有执行时限，拟合超时会保留原源及所有池成员。可编辑跨轮 CC 写入可反复调用 `method(session, 'Prepare')`，状态变为 `ready` 后用 `Stop` 一次提交。启用 `subframeCycles` 的音符与 CC 混写也适用。准备期间不改写 MIDI 事件。同一事务可暂存不连续的写入块，并在跨轮重叠区间按显式设置采用后写优先。速度图、take 或池成员变化会使准备失效。用 `Reset` 或释放句柄可丢弃暂存数据。读取会话可查看准备阶段的 `decoderWindows`、估算的 `decoderStateBytes`、`tracePoints`、`controllerCacheBytes` 和 `reusedControllerFits`。已完成的控制器拟合可在缓存预算内复用，最终仍通过合并后的原生解码校验。

较短窗口和缓存中的较长窗口从同一帧开始，且只覆盖完整解码块时，可以跨控制器复用原始解码。预读历史或块长不同的窗口需要独立验证后再复用。`referenceDecoderReads` 统计原生参考读取次数，`sharedReferencePrefixes` 统计这类缓存命中。候选曲线各自保留拟合状态。

传 `ccTolerance.seam: 'anchored'` 可写到轮首或覆盖轮尾。该条 CC 的原始首锚必须在源 PPQ 0，原始尾锚必须在最后一个源 PPQ。写入块须显式提供被覆盖端点的替换值，并保留一段内部源区间。成对 CC 的端点必须提供完整高低字节。

启用 `splitCycles: true` 后，传 `ccTolerance.seam: 'reset'` 可在原本无首锚点的轮首写入显式复位值。每条编辑的 CC 须在源 PPQ 0 提供值，轮首写入可覆盖首个原始锚点。右侧须保留足够的锚点和源数据，以便按容限恢复原曲线。复位值持续到同一控制器的下一事件。

启用 `splitCycles` 后，传 `ccTolerance.seam: 'tail'` 可写到原本无尾锚点的最后一个源刻度。每条受影响的 CC 须提供最后一 tick 的值，并保留足够的原始数据供左侧曲线验证。成对 CC 在最后一 tick 须提供完整字节。传 `seam: 'both'` 可在同一事务写入显式首尾值，仍须保留可验证的原始内部曲线。

CC 1–31（除 6）也支持与对应低字节一起恢复阶梯 14 位值。原始点和写入点都须在同一 PPQ 提供完整的高低字节，顺序为先高后低。两字节作为一次桥接事务提交，播放时由宿主发送两条 MIDI 消息。Bank Select、RPN 和 NRPN 用 `WriteMidiState` 按组写入。

传 `ccInterpolation: 'linear14'` 可对同一源循环内连续写入块里的完整成对 CC 点做 14 位线性插值。每个锚点的高低字节须在同一块。整数源刻度取最接近的完整值，正好一半时朝下一个点取整。值发生变化时生成一对高低字节，并在连续写入段的右边界恢复原有阶梯值。`Seek`、`Reset` 和循环回绕结束当前插值段。

配合 `ccBoundary: 'restore'` 使用 `ccInterpolation: 'linear14Cycle'`，可在相邻两轮间连续插值一次。每组成对 CC 在轮尾和轮首都须提供完整锚点，且下一轮写入段右端须有已知原值。轮尾和轮首映射到源上的区间须互不重叠，并留出恢复点。桥接在轮首写入插值后的高低字节，并在连续段结束时恢复原值。写入间隔、`Seek` 或 `Reset` 会结束当前插值段。

- `method(session, 'Write', events, frames)` 复制文档自有事件列表，按帧数推进，并维护跨块的音符和控制器覆盖状态。支持 Note On、Note Off 和 CC 0–119。
- `method(session, 'Seek', time)` 在上一块边界结束持音并清除覆盖状态，再移动暂存游标。
- `method(session, 'Reset')` 丢弃暂存块并回到原起点。
- `method(session, 'Stop')` 结束剩余持音，将暂存块写入同一个撤销条目。take 的事件或时序在暂存期间发生变化时，写入会被拒绝。释放会话句柄可丢弃暂存数据或回收已停止的会话。

`method(source, 'WriteMidiState', groups, {pooled?, replace?}?)` 为已停止工程的工程内 MIDI 源写入有序状态消息。每组指定整数源 `ppq` 和从 1 开始的 `channel`。Bank Select 和 Program Change 用 `bank: [msb, lsb, program]`。对 `rpn: [msb, lsb]` 或 `nrpn: [msb, lsb]`，可使用 `value: [msb, lsb?]`、`step: 1` 或 `step: -1`，并同时提供 `restore`。传原选择器对象可恢复参数选择，传 `null` 可取消选择。相对增减发送 CC 96 或 97，实际步长和上下限由接收端定义。

新组按提交顺序插入同刻度的既有事件之前。传 `replace: true` 可替换同声道、同刻度的完整同类组，写入时保留原位置及选中、静音标记。默认只替换连续消息。撤销、重做或重开工程时，REAPER 可能把 Bank Select 和 Program Change 排到同刻度的其他事件之前。此时组内音符可能收到新音色。单批写入共用一条撤销记录，编辑共享源须传 `pooled: true`。

完整组中间夹有其他声道的 MIDI 消息或同声道多音触后、通道触后或 Pitch Bend 时，可为该组提供 `match: [[index, flags, bytes], ...]`。条目按原始顺序列出同刻度原始事件的零基索引、标记及 MIDI 字节。桥接复验原消息和消息类型后逐条原位替换。其他同声道消息或系统消息交错、原消息不匹配，以及改变消息数量、状态字节或控制器编号均会使该批写入失败。精确匹配的 Bank/Program 组也可原位保留夹在匹配位置之间的同声道 Note On 和 Note Off。

若相邻音符需要在撤销或重开工程后保持不同音色，可给需要错拍的精确匹配 Bank/Program 替换组添加 `separate: {programPpq, notePpq, noteMatch: [index, flags, bytes]}`。原刻度、新 Program 刻度和新 Note On 刻度须依次递增，默认跨度最多 64 tick。可用 `maxShiftTicks` 显式扩大跨度。目标位置和每个移动后的 Note Off 仍须位于源内。匹配的 Note On 须位于原刻度且在原 Program Change 之后。移动和弦时用 `noteMatches: [[index, flags, bytes], ...]` 替代 `noteMatch`。每个音高须不同且有唯一配对的 Note Off。每对消息按相同偏移移动。可在同一事务中处理多个独立组。同声道同刻度可按原顺序移动末尾连续的组，前面的组保留原位。每个音符必须属于其匹配组，且移到下一组 Program Change 之前。目标区间重叠、存在其他同声道事件或音符配对不唯一时，整批拒绝。

在同声道同刻度错拍移动多个不连续组时，每组提供 `separate.restore: {ppq, match}`，并保持原组顺序。`match` 须精确匹配原刻度最后一组 Bank/Program 的三个原始消息位置。若同批还原位替换末组，每个受影响的恢复项均须用 `separate.restore.bank` 指明替换后的 Bank MSB、Bank LSB 和 Program。恢复刻度位于本组新 Note On 之后、下一条同声道事件或下一组新 Program Change 之前，且在 `maxShiftTicks` 内。移动组、恢复组和所移动的音符均须取消静音。若需同时错拍末组，可对末组设 `separate.retainOriginal: true`。三个原始消息留在原刻度，供未移动且音高不同的未静音音符使用。此前各恢复点仍引用原始末组，移动后的状态在新的 Program Change 刻度生效。宿主重做时可能将 Bank/Program 排在同刻度的 Note On 前，原刻度保留中间组会使剩余音符收到不同音色。`events` 对每次恢复多计三条消息。

要保留较早组的原始音色，该组须留有至少一个未匹配、未静音且音高不同的音符。同次写入须把其余同声道 Bank/Program 组全部移离原刻度，按原顺序为各组显式填写目标 PPQ 和 Note On 匹配。对要保留的较早组设置 `retainOriginal: true`，省略 `restore`。该声道在原刻度只可保留一个 Bank/Program 组。其他声道保留各自的状态。

显式匹配保留每条消息的选中标记，原组内的静音状态须一致。同声道、同刻度有多组同类 Bank/Program 或 RPN/NRPN 时，可只匹配需替换的组，按原事件顺序提供互不重叠的位置。未匹配组保留原始字节和顺序。同类原组仍须完整。

```js
await reaper.native.run(
  'return method(GetMediaItemTake_Source(input.take), "WriteMidiState", input.groups, {replace: true})',
  {
    take,
    groups: [
      { ppq: 0, channel: 1, bank: [2, 7, 11] },
      { ppq: 480, channel: 1, rpn: [0, 0], value: [12, 0], restore: null },
      { ppq: 720, channel: 1, rpn: [0, 0], step: 1, restore: null }
    ]
  }
)
```

`method(source, 'WriteRawMidi', data, byteCount, {pooled?}?)` 在停止状态下替换工程内 take 的完整原始事件流。可传 `MIDI_GetAllEvts` 格式的字节数组或自有缓冲。共享源须传 `{pooled: true}`。成功时保留原样字节并创建一条撤销记录。宿主拒绝或改写事件时，桥接恢复原事件流并核对所有受影响的 take。重叠音符保留原始事件顺序。

显式原始事件可表示轮尾 Note On 和轮首 Note Off。使用该布局时保留原始源终止事件，并以原始事件接口读取和编辑。常规音符查询的配对结果由宿主决定。

`SETSIZE` 使用四分音符模式，末尾传 `true` 可调整共享池。共享池的 `DELETEMIDINOTES` 在最短长度后传 `true, true` 仅删除尾部短音符，或传 `false, true` 删除全部短音符。需要记录共享池编辑的撤销时，用 `Undo_BeginBlock2` 开始撤销块，再用 `Undo_EndBlock2(project, label, -1)` 结束。这些编辑需要写权限。

`ENUMSLICES(index, true)` 只为在原生工厂调用中通过 `ReaWeb_DeclareSourceSlices` 声明所有权的确切源实例返回托管解码器。用 `method(decoder, 'GetSamples', sampleRate, channels, start, frames)` 读取最多 8,192 个交错样本，`start` 以秒计。父源释放后解码器仍可读取，用 `reaper.native.release` 释放。

`method(list, 'ReadRange', cursor, count)` 分页读取托管 MIDI 列表，返回 `{events, next, done}`。`method(input, 'GetReadBuf', cursor, count)` 分页复制当前设备缓冲区。从字节游标 0 开始，后续使用 `next`。每页最多 256 条事件和 48 KiB 事件数据。设备游标有效至下一次缓冲区交换。

`PCM_Sink_CreateMIDIFile` 和 `PCM_Sink_CreateMIDIFileEx` 接受最高 2,400 BPM，PPQ 的 `div` 为 1–32,767。SMPTE 使用有符号分辨率字 `-frameCode * 256 + ticksPerFrame`。帧率代码为 24、25、29（29.97 drop-frame）或 30，每帧 1–255 tick。例如 `-6360` 表示 25 fps、每帧 40 tick。

`PCM_Sink_CreateMIDIFileEx` 可接收有效的非活动工程句柄，BPM 仍需显式传入。

预览可设置 `position`（秒）和 `outputChannel`。硬件输出使用 SDK 声道索引与可选的 `1024` 单声道标志。轨道预览可传工程轨道索引，或传 `track` 句柄并将 `outputChannel` 设为 `-1`。

具备宿主文件访问权限时，预览可接收从工程 take 借用的文件型 WAVE、AIFF、FLAC、MP3 或 Ogg Vorbis 源。`PlayTrackPreview2Ex` 还支持借用 Opus 和 WavPack 源，受支持的解码器可带最多 22 层 `SECTION`。macOS 和 Linux 上 WAVE、OPUS、WAVPACK 支持 23 层。深层源的复制和释放可能阻塞宿主线程数秒。借用的文件型 REX 源最多支持一层 `SECTION`，副本的解码器、文件路径、声道数和采样率须一致。预览持有独立副本，保留各层的裁切边界和反向状态，直至播放停止。

`PlayTrackPreview2Ex` 可预览最多包裹十六层 `SECTION` 的文件型 `VIDEO` 源中的音频，包括带画面的媒体。原源与独立副本的文件、音频流分类、正采样率及声道数须一致。

`PlayPreview` 可输出到音频设备，`PlayTrackPreview2` 可输出到工程轨道。读取预览句柄可获取当前位置，用 `Track_GetPeakInfo` 读取目标轨道的电平。分别调用 `StopPreview` 和 `StopTrackPreview2`，或释放句柄，即可停止预览。

具备宿主文件权限时，`PlayTrackPreview2` 和 `PlayTrackPreview2Ex` 可显式指定非活动工程，并用数字 `outputChannel` 指定轨道索引。停止时向 `StopTrackPreview2` 传入同一工程。

`PlayTrackPreview2Ex` 可用工程内 MIDI take 的独立副本和目标轨道句柄启动试听。省略 `midiTempo` 时使用 REAPER 的默认试听速度。传入 `midiTempo` 可固定为 1–2,400 BPM。工程参数可传 `null` 使用当前工程。用 `StopTrackPreview2` 或释放预览句柄停止试听。改变速度时启动新的预览。

`midiTempo: 0` 和 `sliceTempo: 0` 将跟随工程速度的请求交给预览副本。源接受请求后，实际输出取决于解码器。REAPER 7.86 的内置 MIDI 源在此模式下可能不输出音符。

`PlayPreviewEx` 将有限的 `measure_align` 值交给 REAPER。`PlayTrackPreview2Ex` 接受不超过 `1048576.5` 的非负值，含小数。起音由 REAPER 调度。切换工程标签后，预览前请重新获取工程和目标轨道句柄。两者都可传负值立即预览。

具有宿主文件权限时，工程 take 中的文件型 `SECTION` 可用保留原区段设置的独立副本预览。

传入已拥有的文件型 REX 源和目标轨道句柄时，可用 `sliceTempo` 为预览副本指定 1–2,400 BPM。`position` 是指定速度下的源偏移秒数。此模式要求宿主将文件解码为 `REX`。本次验收的 REAPER 7.86 macOS arm64 和 Linux x86-64 环境将同一 REX2 素材打开为零长度的 `WAVE` 源，且无解码音频，因此该素材在这两个环境中无法使用此模式。

用 `PlayTrackPreview2Ex` 以固定的 `sliceTempo` 启动预览且两个调度参数均为 0 时，可调用 `method(preview, 'SetSliceTempo', bpm)`。它停止同一副本，切速后从同一源拍位续播，返回 `{bpm, position, sourceBeat}`。循环预览保留当前源循环内的拍位。重启失败后预览停在原源拍位，可用同一句柄重试，也可调用 `StopTrackPreview2` 或释放句柄取消。

工程播放时，`method(preview, 'SetSliceTempo', 0)` 跟随工程速度图，包括渐变和实时编辑。桥接按 0.012 个四分音符的默认计划容限自动分段，确认跳转后重新调度。初始计划在调度上限内无法满足容限时，返回错误并保留当前调度。可通过选项对象指定 `rampStep` 或 `rampToleranceBeats` 控制分段。实际音频时序还取决于宿主时钟和预览重启。

工程播放时，`SetSliceTempo` 也可接收最多 4,096 个按工程秒数递增的 `{time, bpm}`，仍受 Native 请求大小限制。调度每窗最多覆盖 64 个点，较长的队列通过 `tempoSchedule.loadedThrough` 报告窗口末端。第一点须至少提前 100 ms，相邻点须至少间隔 100 ms。`native.read(preview).tempoSchedule` 返回进度和最近一次切速时观察到的工程位置。默认策略遇到迟到达到 100 ms 的点时取消剩余队列。暂停、停止、检测到播放跳转或预览目标失效也会取消剩余点。传 `[]` 可主动取消。队列使用主线程播放时钟，每个点仍执行停止、切速和续播。

用 `method(preview, 'SetSliceTempo', {points})` 建立可追加的队列，随后用 `method(preview, 'AppendSliceTempo', {queue, points})` 提交下一批点。首个新点须比已接受的最后一点和当前播放位置均至少晚 100 ms。追加时回收已处理的点，默认情况下，4,096 点上限约束待处理队列。`total` 和 `applied` 分别累计接受的点数和实际切速次数，`loadedThrough` 报告当前调度窗口末端。队列被替换、取消或完成后，`queue` 令牌失效。显式队列可传入 `waitForAppendMs`（100–30,000）在耗尽后短暂保留令牌。预览维持当前 BPM，队列报告 `waiting`，超时后报告 `appendTimeout`。

配合 `{points}` 或 `{projectTempo: true}` 传 `onLate: 'catchUp'`，可跳过已过期的点，一次应用实际工程位置对应的 BPM，并保留源拍位和后续队列。进度中的 `skipped` 和 `recoveries` 分别记录跳过点数和恢复次数。传 `onLate: 'coalesce'` 时，若迟到恢复距下一点不足 100 工程毫秒，则推迟重启，到期时只应用最新有效的 BPM。该策略也会等上次切速满 100 工程毫秒后再执行过近的后续切速。

传 `{projectTempo: true, onSeek: 'reschedule'}` 可从当前工程的阶跃速度图建立队列。检测到播放跳转或工程循环回绕后，应用目标位置的 BPM，并保留预览已播放到的源拍位。默认 `onSeek: 'cancel'`。再传 `live: true` 可在播放中跟踪速度图编辑，更新待执行的速度点。`tempoSchedule.seeks` 记录检测到的跳转次数，`applied` 记录实际切速次数，`updates` 记录检测到的速度图变化。工程速度图最多支持 4,096 次 BPM 变化，相邻变化须至少间隔 100 ms。每次调度窗口最多覆盖 64 个速度点，长速度图通过 `tempoSchedule.loadedThrough` 报告窗口末端。播放中刷新遇到不兼容的速度图时，队列报告失败并请求将预览停在当前源拍位。

启用 `onSeek: 'reschedule'` 后，可调用 `method(preview, 'SeekProject', projectSeconds)` 移动当前播放工程的游标。`tempoSchedule.seekStatus` 先返回 `pending`，宿主时钟确认跳转后变为 `observed`，并从实际位置重排。短距离前跳还会检查下一音频块和可听位置是否同时重置到目标。宿主已经移动播放位置而桥接时钟无法确认时，仍可返回 `unobserved`。短距离原生跳转可能发生在两次时钟采样之间。保留源拍位不保证采样级相位对齐。显式队列可用 `onSeek: 'forward'` 处理经宿主确认的向前跳转。到达后只应用目标位置有效的 BPM，保留源拍位和后续点。`onSeek: "forward"` 遇到向后跳转会取消队列。显式队列也可用 `onSeek: "reschedule"` 恢复经宿主确认的回跳和循环回绕。历史和待执行点共保留最多 4,096 点。`historyFrom` 报告可恢复的最早工程时间。宿主跳到此前的时间时，队列以 `seekOutsideHistory` 取消。

传 `rampStep`（0.1–2 秒）或 `rampToleranceBeats`（0.0001–0.25 个四分音符）可将工程渐变近似为定速段。桥接按 REAPER 返回的工程拍位计算每段平均 BPM，指定容限时按需缩短分段。受队列上限和最小间隔影响而无法满足容限时拒绝该方案。`tempoSchedule.rampErrorBeats` 返回分段方案的最大采样误差。实际播放时序取决于宿主调度和解码器。

`method(track, 'ManageMidiNoteRelease', {fx, output, channel, notes})` 为 CLAP 轨道 FX 登记独立 MIDI 硬件通道上的待释放音高。`fx` 接受零基顶层索引或宿主返回的容器子级索引。`output` 从 0 开始，`channel` 为 1–16。轨道须已路由到指定输出和通道。该通道应由工具独占，`notes` 只传工具拥有的音高。桥接按 GUID 跟踪同轨重排后的 FX，并检查它和各级父容器的启用与在线状态。旁路、删除、离线、静音、路由变化、关页、切换工程或显式释放时，会为每个音高请求发送定向 Note Off。`native.read(handle).status` 可返回 `armed`、`sent` 或 `deviceUnavailable`。`sent` 表示已向 REAPER 发出发送请求。宿主报告设备丢失后，桥接会解除登记。SDK 不提供设备端的接收回执。

将已登记的 FX 移到另一轨会在原输出释放其音高。用目标轨重新调用 `ManageMidiNoteRelease` 可登记新路由。该调用按声道和音高定位。若要独立释放同声道同音高的重叠声部，接收器接口须能传递声部标识并确认释放。协作提供方可先确认旧路由释放并提交已验证的端点变更，再移动 FX 并登记目标轨。若目标实例在预检期间退役，提交失败，回执仍保留已确认的释放。`method(handle, 'Update', {notes})` 可替换正在监控的音高。被移除的音高各发送一次 Note Off，新增音高只登记。传空列表可释放当前音符并继续监控该通道。返回 `{status, released}`。设备恢复后重新调用 `ManageMidiNoteRelease` 取得新句柄。宿主和 FX 也可自行发送 Note Off，例如静音时可能收到两条同音高释放消息。

续接绑定原生接收端实例的路由时，登记目标须同时传入 `endpointId`、`endpointGeneration` 和十进制字符串 `receiverInstance`。代次或实例改变时，在启动路由前拒绝登记。其他文档已登记该通道时返回 `RESOURCE_BUSY`。

协作 FX 或接收端确认某音高已释放后，可在同一次 `Update` 传入 `confirmedOff`。列表只能包含本次移除且原本归该登记所有的音高。桥接撤销登记并跳过这些音高的 Note Off，`released` 只计本次实际发送的消息。

停用协作 FX 前，可调用 `method(handle, 'PrepareStop', {timeoutMs})`，允许等待 50–2,000 ms。该方法返回 `{ticket, notes}` 并冻结登记。FX 或接收端可分批确认释放。调用 `method(handle, 'ConfirmStop', {ticket, confirmedOff})` 记录一批，返回 `{confirmed, remaining}`，重复确认不会重复计数。调用 `method(handle, 'FinishStop', {ticket, confirmedOff})` 记录最后一批，为其余音高发送 Note Off 并结束登记。超时或登记失效时只释放尚未确认的音高。超时会设置 `native.read(handle).stopTimedOut` 并关闭凭据。FX 的启停由调用方控制。

协作原生端点可通过 `reaweb_midi_endpoint.h` 的 `ReaWeb_SetManagedMidiEndpoint` 发布稳定 ID、连接代数和预留输出通道。REAPER 枚举到该路由后在宿主主线程逐通道发布。一个端点 ID 可预留同一输出的多个通道，各自维护连接代数。断开、改变路由或卸载前撤销受影响的通道。调用 `ManageMidiNoteRelease` 时传入已发布的 `endpointId`，将登记绑定到当前代。断开或撤销通道后，等同一原生提供方确认该通道的新一代连接、轨道路由指向相应输出，再调用 `method(handle, 'Reconnect', {output, notes})`。只传新连接拥有的音高。上一代音高会被清空，句柄报告新代编号。用 `method(route, 'ReconnectGroup', [{route, output, notes}, ...])` 可一次重连 2–16 条登记，须包含调用句柄。各句柄须属于同一文档、同一端点的不同通道。桥接在任何通道重新登记前验证整组轨道路由和连接代数。原生提供方也可用同一头文件中的 `ReaWeb_SetManagedMidiEndpointBatch`，为单个端点批量发布或撤销 1–16 个不同通道。拒绝时保留整批原有登记。用 `ReaWeb_ReplaceManagedMidiEndpointBatch` 可校验每路预期旧代，并一次将活动通道切换到新代。提供方负责在成功换代前结束旧声部。用 `ReaWeb_ApplyManagedMidiEndpointTopology` 可一次新增、移除和替换同一端点的不同通道。未活动通道的 `expectedGeneration` 为零，有活动代数时须匹配当前代数。移除时在替换结构中传入当前代数、`output=-1` 和 `name=NULL`。新代数必须高于该通道的历史代数。 `Reconnect` 和 `ReconnectGroup` 的条目均可提供 `endpointGeneration` 和十进制字符串 `receiverInstance`。任一条目不匹配时，整个续接请求失败。

需要提供方确认释放时，使用 `ReaWeb_PrepareManagedMidiEndpointTopology`、`ReaWeb_ConfirmManagedMidiEndpointTopology` 和 `ReaWeb_FinishManagedMidiEndpointTopology`。预检在宿主主线程验证更新，并锁定受影响的托管路由 50–2,000 ms。仅确认提供方已经结束的音高。预检及提交时均核对 REAPER 当前枚举的目标输出索引和名称。所有托管音高均已确认，且当前代数及目标输出仍匹配时，提交才生效。过期、取消或失效的回执保留已确认音高。过期回执须在十秒内读取。交接过程本身不发送 MIDI 消息。

协作提供方可用 `ReaWeb_SetManagedMidiEndpointInstance` 发布已确认的接收端。实例编号在同一端点与输出上递增，断开前撤销。用 `ReaWeb_PrepareManagedMidiEndpointTopologyForInstance` 可将预检绑定到活动实例。提交时重新校验实例，失效时保留已确认的释放回执。

一次性替换和拓扑接口提交前会从 REAPER 当前设备目录校验目标输出索引和名称。目标曾发布接收端实例时，须把当前活动实例传给 `ReaWeb_ReplaceManagedMidiEndpointBatchForInstance` 或 `ReaWeb_ApplyManagedMidiEndpointTopologyForInstance`。调用前由提供方结束旧声部。

单通道及批量首次发布也校验当前输出目录，撤销允许在断开后执行。分阶段交接会保留预检时的目标实例及其代数。若目标在预检后首次发布实例、重连或退役，提交失效，已确认的释放回执仍可读取。

协作接收端可以将不同的登记音高映射为相同发声音高的独立声部。映射由接收端在音符生命周期内维护，并由接收端在独立路由上确认释放。

`method(preview, 'Update', {position?, volume?, loop?})` 在 SDK 锁内更新播放中的自有预览，需要 Native 写权限。调用结果与 `native.read(preview)` 返回当前位置、音量、循环状态、峰值和输出声道。`PlayTrackPreview2Ex` 及其预览更新接受 −64 至 64 的 `volume`，负值反转音频信号。

选择变调子模式后，通过 `Extended` 查询 `REAPER_PITCHSHIFT_EXT_WANT_OUTPUT_BPM`（`0x201`）。返回 `1` 时，用 `REAPER_PITCHSHIFT_EXT_SET_OUTPUT_BPM`（`0x200`）传入速度。ReaReaRea 的音符时值淡化模式会根据 BPM 计算淡化时长。

`PCM_SINK_EXT_ADDCUE` 接受瞬态位置或 `{time, endTime?, isRegion?, name?, flags?}`。编码器支持 `PCM_SINK_EXT_CREATESOURCE` 时，`out.source` 返回托管源。源释放前保留对应的 sink。

- `method(sink, 'Extended', 0x80001, parent?, metadata?)` 在写入完成后发送一次 `PCM_SINK_EXT_DONE`。父窗口可传 `'self'`、已校验的窗口句柄或 `null`。元数据可传 `null` 或有序的 `[key, value]` 字符串对数组，最多 128 对、64 KiB。请先释放派生源。此操作需要写入和宿主界面权限。完成后不可继续写入，用完后可释放 sink。元数据是否更新由编码器决定，部分编码器要求在创建 sink 前预留元数据空间。
- `method(sink, 'Extended', 0x80003, quantization)` 需要写入权限，发送 `PCM_SINK_EXT_SETQUANT`。传 `null` 禁用，或传 `{doquant, movemode?, sizemode?, quantstrength?, quantamt?, swingamt?, range_min?, range_max?}`。启用时 `quantamt` 为正数，单位为四分音符。编码器决定是否支持此操作。
- `method(sink, 'Extended', 0x8000A, track, source?)` 需要写入权限，并要求原生编码器为该 sink 实例声明同步契约。轨道必须属于当前工程。支持源参数的编码器可接收文档持有或已校验的工程源。未声明契约的 sink 返回 `NATIVE_UNAVAILABLE`。

原生编码器通过 `reaweb_pcm_sink.h` 中的 `ReaWeb_DeclareSinkTrackHint` 在工厂线程声明即将返回的确切 `PCM_sink*`。编码器只在 `Extended` 调用内读取对象，可保留复制后的数据。契约禁止保留任一指针、把指针交给其他线程，以及重入可能使对象失效的代码。四字节格式标记不携带此声明。

`get_config_var(name, null)` 将已核验的设置复制到 `returnValue`，并在 `out.szOut` 返回 SDK 字节数。标量返回数值，文本返回字符串，MIDI 表、配色表和编码器配置返回字节数组。64 位 ReaScript 计数返回 `{int64}`。活动工程字段通过 SDK 工程配置偏移校验存储地址。字段布局见 `describe('get_config_var').configFields`。

`projmasternch`、`projmasterpanlaw`、`projmasterpanlawflags`、`projmasterpanmode` 和 `projmastervuflags` 读取当前工程的主轨现值。原始地址与工程字段地址不一致时，只有工程配置偏移和 SDK 轨道属性指向同一字段才会读取。

`projmetrobeatlen`、`projmetroclick`、`projmetrov1` 和 `projmetrov2` 通过 SDK 命名工程偏移读取合成点击的毫秒长度、波形选项、主拍音量和次拍音量。

`__metronome_ptr` 在活动工程提供 PCM 源时返回借用句柄。工程修订或源发生变化时，句柄失效。SDK 未返回字段时，`returnValue` 为 `null`。有原生地址但布局尚未核验的字段返回 `INVALID_ARGUMENT`。Windows 上地址不可读时返回 `NATIVE_RESULT`。INI 文本设置可用 `get_config_var_string` 读取。

按语义查询渲染声道数和采样率时，使用 `GetSetProjectInfo` 的 `RENDER_CHANNELS` 和 `RENDER_SRATE`。`get_config_var` 保留 SDK 原值。Windows REAPER 7.86 实测中，`projrendernch` 返回渲染采样率，`projrendersrate` 返回声道数。

按名称查找已有 take 包络时，将 `GetEnvelopeName` 返回的名称传给 `GetTakeEnvelopeByName`。该名称可以是宿主当前语言的本地化文本。

`OscLocalMessageToHost` 按 REAPER 默认 OSC 映射处理地址。`CSurf_OnOscControlMessage` 系列可触发已学习的动作绑定，两项接口的数值参数都可传 `null`。`CSurf_OnOscControlMessage2` 的字符串参数也可传 `null`。

`StartPreviewFade` 接受以秒计的有限非负时长。在 Windows REAPER 7.86 中，它支持由 `PlayTrackPreview2Ex` 启动的预览。旧 `PlayTrackPreview` 即使播放成功，淡化请求仍可能返回 0。已弃用的 `GetAudioAccessorHash` 对成功读取音频的轨道或 take 访问器也可能返回空值。检测变化可使用 `AudioAccessorStateChanged`。
