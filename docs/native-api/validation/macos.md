# macOS Native SDK 验收

[维护说明](README.md) · [验收数据](macos.json) · [三平台对照](comparison.md)

ReaWebAPI 0.3.10.17 · REAPER 7.86/macOS-arm64 · SDK `61cc0d4ada1e`

| SDK API | 已对齐 | 未对齐 | 待证 | 声明参数 |
| ---: | ---: | ---: | ---: | ---: |
| 879 | 853 | 18 | 8 | 2554 |


## 证据范围

样本数独立于整项结论。Excel「待证分支」按形参和无参接口的返回或效果列出补核目标。

| 统计范围 | 数量 |
| --- | ---: |
| 专项用例及历史尝试 | 3561 |
| 其中仅供追溯 | 0 |
| 按名称与路径去重 | 3561 |
| 宿主效果记录 | 2470 |
| 有输入或输出样本的形参 | 2541 |
| 未定位样本的形参 | 13 |
| 有取值摘录的形参 | 1849 |
| 待证 API 的关联形参 | 13 |
| 仅核返回与效果的待证 API | 0 |

## 未对齐项的处理性质

按每个 API 的首要任务计数。次要任务保留在未结模式和 Excel「处理清单」。

| 处理性质 | API 数 | 接口 |
| --- | ---: | --- |
| 桥接待修 | 0 | — |
| 边界待核 | 7 | `LICE_ScaledBlit`、`LICE_ThickFLine`、`PCM_Sink_CreateEx`、`PCM_Source_BuildPeaks`、`PlayTrackPreview2Ex`、`projectconfig_var_addr`、`WDL_VirtualWnd_ScaledBlitBG` |
| 待外部契约 | 9 | `get_config_var`、`GetColorThemeStruct`、`GetIconThemePointer`、`GetIconThemePointerForDPI`、`GetIconThemeStruct`、`plugin_getapi`、`plugin_register`、`ReaperGetPitchShiftAPI`、`screenset_register` |
| 平台适配 | 0 | — |
| 保留保护 | 2 | `GetMediaItemTake_Source`、`realloc_cmd_register_buf` |
| 待补条件 | 0 | — |

未对齐 API 中，SDK 公开约定不足 11 项，REAPER 宿主行为 7 项，两者均涉及 3 项，涉及任一来源 15 项。来源可涉及已对齐的子项，不等同于外部缺陷或首要任务。

## 限制来源

有 C++ 直调一致记录的 API 共 815 项。桥接对齐只覆盖列出的调用范围。各来源按 API 去重，同一 API 可涉及多类来源。

| 限制来源 | 涉及 API | 判定依据 |
| --- | ---: | --- |
| ReaWebAPI 桥接限制 | 18 | 桥接预检、类型适配、对象或生命周期规则明确限制了部分模式。 |
| SDK 公开约定不足 | 11 | 公开声明未给出所需布局、签名、有效期或一致的返回约定。 |
| REAPER 宿主行为 | 38 | 记录原生实测结果，包括空值、未写入和无可见效果。不能据此推断宿主缺陷。 |
| 操作系统限制 | 1 | 仅限记录中的平台接口、文件语义或设备环境。 |
| 缺少验收条件 | 14 | 缺可用设备、工程场景、同条件双端记录或可观察的效果。 |
| 尚待确认 | 0 | 参数、模式或差异归因的证据不足。 |

## SDK、平台和宿主记录

下列记录用于确认约定和环境。单独出现时不计入桥接待修。

| API | 来源 | 处理性质 | 范围 | 依据 |
| --- | --- | --- | --- | --- |
| `plugin_register` | REAPER 宿主行为 | 仅原生对照 | plugin_register | 两次空消息可改变文本框判定。未收到目标非空消息，注销后回调数为 0。 |
| `ReaperGetPitchShiftAPI` | REAPER 宿主行为 | 仅原生对照 | ReaperGetPitchShiftAPI | 9 个模式均返回 0，没有提供明确声道上限。 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 宿主观察 | 编码器配置与声道、采样率组合 | MP3 请求 3、6、8 声道均实际返回 2 声道。FLAC 请求 1536001、1600000、4000000 Hz 均未创建编码器。 仅传 Vorbis 标签时，1536001 Hz、8 声道在 C++ 和桥接均返回空。 仅传 Vorbis 标签的 2 MHz 32 声道和 4 MHz 单声道均未创建编码器。 Vorbis 完整配置的 768000 Hz × 255、1536000 Hz × 129、2000000 Hz × 96、4000000 Hz × 2，以及仅标签的 1536000 Hz × 129 均与 C++ 同为空，无写入器。 Vorbis 完整配置的 256000 Hz × 160、384000 Hz × 192、512000 Hz × 224、1000000 Hz × 255、1048576 Hz × 255 均与 C++ 同为空。 |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 |
| `GetColorThemeStruct` | SDK 公开约定不足 | 仅原生对照 | GetColorThemeStruct | 351 个键读回原值，恢复失败 0。后段 136 个位置可唯一核对。 |
| `GetColorThemeStruct` | SDK 公开约定不足 | 仅原生对照 | GetColorThemeStruct | 前两个字体地址匹配，字体宽度为 60 字节。229 个非字体索引逐一核对。 |
| `ReaperGetPitchShiftAPI` | SDK 公开约定不足 | 仅原生对照 | ReaperGetPitchShiftAPI | 9 个模式均返回 0，没有提供明确声道上限。 |
| `get_config_var` | SDK 公开约定不足 | 待外部契约 | g_config_project 等未核实布局的字段 | 待确认 g_config_project 的实际类型、长度和借用期。非空地址不能按工程指针读取。 |
| `GetColorThemeStruct` | SDK 公开约定不足 | 待外部契约 | 颜色主题后段未定型的 288 个位置 | 按公开成员声明或可独立验证的字段映射，确认余下位置的宽度、类型与有效期。SDK 按索引返回整数不能证明其为颜色。 |
| `GetIconThemePointer` | SDK 公开约定不足 | 待外部契约 | 未公开的图标条目及结构字段 | 未知资源缺少非空对象类型、复制时机和失效约定。 |
| `GetIconThemePointerForDPI` | SDK 公开约定不足 | 待外部契约 | 未公开的图标条目及结构字段 | 未知条目需要明确对象类型和借用期。空条目不代表已验证非空对象。 |
| `GetIconThemeStruct` | SDK 公开约定不足 | 待外部契约 | 未公开的图标条目及结构字段 | 待取得图标结构成员布局和嵌套指针有效期。 |
| `plugin_getapi` | SDK 公开约定不足 | 待外部契约 | 独立扩展的未声明 ABI | 独立导出需由提供者声明 ABI、线程、返回值归属和注销时机。 |
| `plugin_register` | SDK 公开约定不足 | 待外部契约 | hwnd_info 三参数及其他未适配的注册载荷 | SDK 已声明 hwnd_info 三参数签名，非空消息尚未命中。其余注册载荷仍须逐键确认类型、线程和注销契约。 |
| `projectconfig_var_addr` | SDK 公开约定不足 | 待外部契约 | 未知偏移和受限标志写入 | 未知偏移需明确字段类型、宽度和有效期。 |
| `ReaperGetPitchShiftAPI` | SDK 公开约定不足 | 待外部契约 | 返回对象 set_nch 与 Extended | 超过 64 声道需取得算法声道范围，Extended 非空第三参数需声明类型、容量和用途。 |
| `screenset_register` | SDK 公开约定不足 | 待外部契约 | 旧式 void* 回调 | 旧 void* 回调缺少独立的参数和有效期约定。已声明类型的新版入口另计。 |
| `WDL_VirtualWnd_ScaledBlitBG` | SDK 公开约定不足 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 |
| `WDL_VirtualWnd_ScaledBlitBG` | SDK 公开约定不足 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 |
| `WDL_VirtualWnd_ScaledBlitBG` | SDK 公开约定不足 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 |
| `WDL_VirtualWnd_ScaledBlitBG` | SDK 公开约定不足 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 |

## 桥接对齐的宿主观察

完整对照范围及原始记录见 Excel 的「对照与限制」和「实测证据」。

| API | 限制来源 | 同条件 C++ 对照 | 记录 |
| --- | --- | --- | --- |
| `DockWindowAdd` | REAPER 宿主行为 | 原生 SWELL 窗口，pos=2，allowShow 关闭与开启。两端均落在槽 0，非浮动且查询时不可见。位置和显示由宿主决定。 | probe-swell-dock DockWindowAdd<br>windows-audit-params-DockWindowAdd |
| `DockWindowAddEx` | REAPER 宿主行为 | 原生 SWELL 窗口和宿主标识，交换调用顺序比较首次和再次加入，allowShow 关闭与开启。同条件下均非浮动。关闭时首次可见、再次不可见，开启时均可见。差别来自宿主槽位初始状态。 | probe-swell-dock DockWindowAddEx<br>windows-audit-params-DockWindowAddEx |
| `DockWindowRefreshForHWND` | REAPER 宿主行为 | 已停靠的自身窗口。空闲、桥接和 C++ 的视图失效与 Metal 绘制次数均为 0。 | 对照 5749、5750<br>dock-own-window-refresh-effect |
| `DockWindowRefreshForHWND` | REAPER 宿主行为 | 有效及已关闭的 FX 窗口句柄，结合既有自有窗口重绘对照。C++ 观察器确认窗口已关闭后，桥接拒绝失效句柄。未将悬空地址传给 SDK。 | probe-dock-fx-window<br>windows-audit-dock-refresh-stale |
| `DockWindowRemove` | REAPER 宿主行为 | 已发布的 SWELL 子窗口，移除后复用。与 C++ 一样，移除后仍为子窗口，槽号 0、非浮动且不可见，可再次停靠。 | probe-swell-dock remove<br>windows-audit-params-DockWindowRemove |
| `EnumPitchShiftModes` | REAPER 宿主行为 | 模式 0–15、空名称、输出回写与终止值。0–15 返回 true，其中 1、3–8、12 的名称为空，16 返回 false。空名称与本机 C++ 一致。 | probe-sdk-params EnumPitchShiftModes<br>windows-audit-params-EnumPitchShiftModes |
| `get_midi_config_var` | REAPER 宿主行为 | midi、midiins、midiouts 和不存在的键。这四个查询的 SDK 指针均为空，大小为 0，桥接一致，未观察到非空配置。 | probe-audit-midi-config<br>windows-audit-midi-config-empty |
| `GetAudioAccessorHash` | REAPER 宿主行为 | take 和轨道访问器，读取 16 帧后查询 128 字节摘要。SDK 和桥接均未写入摘要，释放后桥接拒绝失效句柄。 | probe-accessor-hash / probe-track-hash<br>windows-audit-sdk-accessor-hash-parity |
| `GetCursorContext` | REAPER 宿主行为 | 设置包络上下文并切换到 FX。两组当前值均为 -1，与 SDK 相同，最近有效值另由 GetCursorContext2 核对。 | probe-sdk-params GetCursorContext<br>windows-audit-params-GetCursorContext |
| `GetCursorContext2` | REAPER 宿主行为 | 包络和 FX 焦点，want_last_valid 分别为 false 和 true。两组当前值均为 -1，最近有效值均为 2，与 C++ 一致。 | probe-sdk-read GetCursorContext2<br>windows-audit-params-GetCursorContext2 |
| `GetFocusedFX` | REAPER 宿主行为 | 关闭、显示 take FX 浮窗及 FX 链。已确认窗口可见。两端三组均为 [0,0,0,0]，未观察到 take FX 焦点。轨道 FX 另有既有阳性记录。 | probe-sdk-params GetFocusedFX<br>windows-audit-params-GetFocusedFX |
| `GetFocusedFX2` | REAPER 宿主行为 | 关闭、take FX 浮窗及打开 FX 链。窗口可见时仍与 SDK 同为 [0,0,0,0]，未观察到 take 焦点。轨道 FX 见既有阳性用例。 | probe-sdk-params GetFocusedFX2<br>windows-audit-params-GetFocusedFX2 |
| `GetInputActivityLevel` | REAPER 宿主行为、缺少验收条件 | 选择器 0、1024，双通道静音读数均为 −150。 | 对照 4560、4561<br>audio-input-activity |
| `GetInputActivityLevel` | REAPER 宿主行为 | 输入号 0、1、511，立体声选择器 1024、1026 和 MIDI 选择器 4096、4128。空闲读数均与 SDK 一致。MIDI 有既有阳性记录，音频静音不代表已采到有效信号。 | probe-sdk-params GetInputActivityLevel<br>windows-audit-params-GetInputActivityLevel |
| `GetInputChannelName` | REAPER 宿主行为 | 当前设备未提供输入通道，索引 0 和 1。SDK 与桥接均返回空值。有输入时的名称见既有 mac-audio-input-channel 用例。 | probe-sdk-params GetInputChannelName<br>windows-audit-params-GetInputChannelName |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 同一 take 依次选择 Bass、Treble+bass，重开 Default clef 菜单核对勾选值 1、2。两次 ISOPENEDITOR 的 flags 与空指针模式、GETNOTATIONSETTINGS(2) 的返回和输出均与 C++ 一致。 | midi-source-clef-cocoa / probe-clef-menu / probe-midi-source-state<br>midi-source-editor |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 文件及内存独立源指定主源时均返回 0，状态、关闭后状态均为 0。 | 对照 5660<br>midi-source-independent-file |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 文件及内存独立源传 null 主源均返回 0，状态、关闭后状态均为 0。 | 对照 5662<br>midi-source-independent-implicit |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 文件及内存独立源传主窗口及两个 null 均返回 0，未打开编辑器。 | 对照 5664<br>midi-source-independent-openeditor |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 保存重开后 what=2 返回 1。C++ 未写入 clef2，桥接以 null 表示未写入。 | 对照 5748<br>midi-source-lower-clef-reopened |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 文件源实按琴键音高 62，通道 1，有音频。按同一琴键事件对照，主源起音、松开和停止均返回 1，次级源均返回 0。关闭编辑器后无迟发音符。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / source-midi-audition-file<br>source-midi-audition-file |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 次级源状态 2。音高 69 列表及空列表停止均返回 0，均无轨道输出。 | 对照 5691、5712、5590<br>source-midi-audition-secondary |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 主源音高 53，三组列表返回 1，均无 MIDI 或音频。原生琴键另有输出。 | 对照 5690、5710<br>source-midi-editor-audition |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 实按琴键有 MIDI 和音频。音高 55，通道 1，力度 127。两端的起音、松开、再次起音与停止均返回 1，未采到音符或音频。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / source-midi-editor-matched-audition<br>source-midi-editor-matched-audition |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 主源音高 53，起音、松开、组合列表均返回 1，关闭后编辑器状态均为 0。 | 对照 5690、5710<br>source-midi-editor-show-direct |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | macOS 实录全替换、触键替换、锁存替换分别为 53、48、48 块，按模式合并为 1、2、1 个完整区间。原延迟、0、±50 ms 的事件均与 SDK 及原录音一致。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / replacement-call, replacement-run<br>source-midi-live-latency、source-midi-record-replacement |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 两工程固定 120 BPM 起播均采到 4 个音符，间隔 0.5 秒。速度为 0 时两端均能起停，无 MIDI 输出。活动编辑器琴键可发声，同音高显式列表均无输出。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / source-midi-preview-paired, source-midi-editor-matched-audition<br>source-midi-preview-direct |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 0 和 1.75 秒起播，take、副本和逐块指定工程 BPM 均无输出。固定 120 BPM 时两端均解出 4 个音符，间隔 0.5 秒。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / source-midi-preview-native-clock<br>source-midi-preview-native-clock |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 工程 A 的 120、60 BPM 和工程 B 的 90、150 BPM 段分别以 0 起播，两端设置、启动、停止均返回 1。固定 120 BPM 时两工程各输出 4 个音符。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / source-midi-preview-paired<br>source-midi-preview-project-binding |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 底层 -2、-1 两块直写返回 0，文件未变。不含托管会话。 | 对照 5666、5692<br>source-midi-staged-file |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 转发源从 0.25 和 1.625 秒起播，两端的绝对时间均推进超过 1.5 秒，首末 force_bpm 为 0，输出 MIDI 的块数均为 0。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / source-midi-preview-paired<br>source-midi-tempo-context |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 工程 take 和独立副本均设置 0 BPM。每个源以 48 kHz、每块 480 帧解码 3 秒。300 次位置通知无正返回，null 停止均返回 0，两端均无音符。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / source-midi-tempo-explicit-notify<br>source-midi-tempo-explicit-notify |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 内含 90→150 BPM 速度表的 MIDI 文件的 take 与副本在 130→65、84→151 BPM 两张工程速度图上，从 0.125、1.375 秒起读。固定 108 BPM 均有音符，0 BPM 均无音符。两端的音高、时刻和返回值一致。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / source-midi-paired-maps<br>source-midi-tempo-file-context |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 从 0.25 秒起播，双端解码均跨过 1.5 秒的 120→60 BPM 点。0 BPM 均无音符，固定 110 BPM 时 4 个音符的间隔均约 0.545 秒。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / source-midi-preview-paired<br>source-midi-tempo-follow |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 工程内 MIDI的 take 与副本在 130→65、84→151 BPM 两张工程速度图上，从 0.125、1.375 秒起读。固定 108 BPM 均有音符，0 BPM 均无音符。两端的音高、时刻和返回值一致。 | native-validation/evidence/macos-0.3.10.17-midi-and-clock.json / cases / source-midi-paired-maps<br>source-midi-tempo-take-context |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 量化模式 1、65537 分别传 0、±80 ms，六组事件逐条相同。 两端均未出现 PPQ 位移。 | 对照 5747<br>source-midi-write-timing-latency-modes |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 2 和 4 声道的第一槽含文本，字节与 C++ SDK 一致。省略第一槽时，第二槽均返回 0，目标缓冲区未被改写。 | midi-managed-channel-slots |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 对照写入改调事件前后的谱号读回，另有保存重开用例。 | midi-source-lower-clef-save |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 2 份 MusicXML 的调号图和谱号与 C++ SDK 一致。源释放后可读取调号图副本，未写入的 clef2 保持 null。 | notation-outputs-bridge |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 内置 MIDI 文本第一槽为 32 点、32 字节。第二槽为 0 点、0 字节。 | peak-managed-midi-text |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 40 及 48000 两档的高分辨率频谱为 0，缓存频谱为 16，未改变绘图像素。 | peak-waveform-bitmap |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | C++ 观察器确认 0、0.375、1.75 秒均为有效位置，null 为停止。两端状态均为 0，MIDI 事件未改变。 | source-midi-parameter-notify |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | C++ 观察器确认叠录 ±50 ms、全替换和按声道替换 ±80 ms 逐值透传。6 组完整事件与直调一致，未观察到延迟引起的位置变化。 | source-midi-parameter-latency |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 83.125 与 0 BPM 均与 C++ 状态和实参一致。副本收到 0，启停均返回 1。解码 118 块，无新增 MIDI 事件，原 take 保持。仅确认传参与启停。 | source-midi-preview-zero |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | SHOWMIDIPREVIEW(null) 与 C++ 直调一致。非活动与活动主源、次级源、解除后分别返回 1、1、0、0。挂接关系未变。 | midi-source-editor-stop |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 显式主源。文件源和内存源的返回值、编辑器状态及关闭结果均与 C++ 一致，均为 0。释放后句柄失效。实际开窗或挂接仍待验证。 | midi-source-own-explicit |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 空主源。文件源和内存源的返回值、编辑器状态及关闭结果均与 C++ 一致，均为 0。释放后句柄失效。实际开窗或挂接仍待验证。 | midi-source-own-implicit |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 主窗口开窗。文件源和内存源的返回值、编辑器状态及关闭结果均与 C++ 一致，均为 0。释放后句柄失效。实际开窗或挂接仍待验证。 | midi-source-own-open |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 单块写入 -2、-1、0、1 均与 C++ 直调一致，返回 0，读回事件和文件字节未变化。未证明外部文件可写。 | source-midi-file-block |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 原列表清空并释放后状态正常，关窗后为 0。主源三次均返回 1，与 C++ 一致。正常播放可采集，列表未产生轨道事件。 | source-midi-submit-main |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 仅主源三次均返回 1，不含 C++ 未读取的次级源。 | source-midi-submit-file |
| `GetPeaksBitmap` | REAPER 宿主行为 | 该波形样本带最小值时的像素和省略最小值时的空绘制。 | peak-waveform-mode |
| `GetPeaksBitmap` | REAPER 宿主行为 | 峰值与波形，两种采样率，提供及省略最小值。省略最小值时两端均未写入像素，提供最小值的对照绘图一致。 | probe-audit-audio-no-min block<br>windows-audit-evidence-audio-no-minimum |
| `GetSetMediaItemTakeInfo` | REAPER 宿主行为 | 父轨、媒体项及源身份，数值和文本属性，空 FX 链与添加一个 FX 后写入 I_TAKEFX_NCH=4。空链时 SDK 与桥接写入及读回均为 2，加入 FX 后均为 4。借用对象与标量属性读回一致。 | probe-sdk-read GetSetMediaItemTakeInfo<br>windows-audit-params-GetSetMediaItemTakeInfo |
| `GetSubProjectFromSource` | REAPER 宿主行为 | 普通 WAV 及移除所在媒体项后的源句柄。原生与桥接均不返回子工程，删除后旧源返回 INVALID_HANDLE。 | probe-subproject<br>windows-audit-sdk-non-subproject-source |
| `GetTakeEnvelopeByName` | REAPER 宿主行为 | 音量、FX 显示名及不存在的名称。音量 GUID 一致。FX 显示名和不存在的名称均返回空。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · params-GetTakeEnvelopeByName<br>windows-audit-params-GetTakeEnvelopeByName |
| `GetTouchedOrFocusedFX` | REAPER 宿主行为 | 浮动 JSFX 操作前后的最后触碰与焦点模式。最后触碰命中。本轮焦点模式两端均未命中。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · params-GetTouchedOrFocusedFX<br>windows-audit-params-GetTouchedOrFocusedFX |
| `GetTrackMIDINoteRange` | REAPER 宿主行为 | 音域上下界回写。写入 0 和 127 后立即查询，默认及显式工程与 C++ 均返回 0–0。刷新后的独立结果另列。 工程关闭或所属轨道移除后，C++ 确认对象失效，桥接返回 INVALID_HANDLE。 | probe-sdk-read GetTrackMIDINoteRange / params-ReadLifetime<br>windows-audit-params-GetTrackMIDINoteRange |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 16 点波形，输出模式 1。频谱点数为 0，原生未写频谱字，桥接读回 0 字节。 | hires-spectral-parity |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 40 及 48000 两档的高分辨率频谱为 0，缓存频谱为 16，未改变绘图像素。 | peak-waveform-bitmap |
| `HiresPeaksFromSource` | REAPER 宿主行为 | s、g、G、r 各自放入第一和第二扩展槽。两端均仅在第一槽 g、G 返回 8 点。第二槽及 s、r 均为 0 点。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · evidence-hires-extra-slots<br>windows-audit-evidence-hires-extra-slots |
| `joystick_enum` | REAPER 宿主行为、缺少验收条件 | 无设备时 joystick_enum(0) 两端均返回 null。 | 对照 033、034、3902、3903<br>joystick-availability |
| `joystick_enum` | REAPER 宿主行为 | 仅 joystick_enum(0)，同一无设备条件均为空。 | 对照 3902、3903<br>macos-joystick-parameter-reference |
| `kbd_ProcessActionsMenu` | REAPER 宿主行为 | 动作子菜单的标题、状态与父菜单尺寸。处理后菜单标题、状态及尺寸两端一致，未观察到标题变化。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · params-kbd_ProcessActionsMenu<br>windows-audit-params-kbd_ProcessActionsMenu |
| `kbd_reprocessMenu` | REAPER 宿主行为 | 重新处理菜单后的快捷键文本、状态和尺寸。SWELL 两端读取的菜单标题均不含快捷键。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · params-kbd_reprocessMenu<br>windows-audit-params-kbd_reprocessMenu |
| `LICE_LoadPNGFromResource` | REAPER 宿主行为、操作系统限制 | 资源查找，新建或复用目标。未找到资源。两种目标条件下 C++ 与桥接均返回空，未据此确认存在资源时的解码。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · png-pair-resource<br>windows-audit-png-pair-resource |
| `LICE_ScaledBlit` | REAPER 宿主行为 | mode 低字节 6–239，缩放及带源 Alpha 的整数路径。234 个操作值共 468 次绘制，6×236 软件位图含边框的摘要与 C++ 同为 2444747141，改写 0 像素。 | probe-scaled-blit-reserved<br>windows-audit-scaled-blit-reserved |
| `MIDIEditor_GetActive` | REAPER 宿主行为 | 9 次活动编辑器所属 take 与 C++ 直调一致。操作后仍为同一编辑器，未观察到切换。 | 观察 5330 · macos-cross17-e123-call<br>midi-source-activewindow-docked |
| `MIDIEditor_GetActive` | REAPER 宿主行为 | 9 次活动编辑器所属 take 与 C++ 直调一致。操作后仍为同一编辑器，未观察到切换。 | 观察 042 · macos-cross17-e124-call<br>midi-source-activewindow-floating |
| `MIDIEditor_GetActive` | REAPER 宿主行为 | 17 次活动编辑器所属 take 与 C++ 直调一致。操作后仍为同一编辑器，未观察到切换。 | 观察 043 · macos-cross17-e126-call<br>midi-source-directed-floating |
| `MIDIEditor_GetActive` | REAPER 宿主行为 | 6 次活动编辑器所属 take 与 C++ 直调一致。操作后仍为同一编辑器，未观察到切换。 | 观察 5332 · macos-cross17-e127-call<br>midi-source-editor-reopen-floating |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 对话框配置 32 字节，800 Hz，3 声道，buildpeaks=true。写入器报告 2 声道，重开解码 8000 Hz、2 声道，256 帧摘要 335757517，峰值文件 13482 字节。请求声道数与实际不符时拒绝写入。修改配置字节后拒绝调用。 | probe-audit-encoder-dialog / probe-audit-lossy-encoder-readback<br>windows-audit-bound-mp3-full-800-3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 对话框配置 32 字节，800 Hz，6 声道，buildpeaks=true。写入器报告 2 声道，重开解码 8000 Hz、2 声道，256 帧摘要 335757517，峰值文件 13482 字节。请求声道数与实际不符时拒绝写入。修改配置字节后拒绝调用。 | probe-audit-encoder-dialog / probe-audit-lossy-encoder-readback<br>windows-audit-bound-mp3-full-800-6 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 对话框配置 32 字节，999 Hz，8 声道，buildpeaks=true。写入器报告 2 声道，重开解码 8000 Hz、2 声道，256 帧摘要 674791537，峰值文件 10802 字节。请求声道数与实际不符时拒绝写入。修改配置字节后拒绝调用。 | probe-audit-encoder-dialog / probe-audit-lossy-encoder-readback<br>windows-audit-bound-mp3-full-999-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 对话框配置 32 字节，1600000 Hz，3 声道，buildpeaks=true。写入器报告 2 声道，重开解码 48000 Hz、2 声道，256 帧摘要 1248445946，峰值文件 482 字节。请求声道数与实际不符时拒绝写入。修改配置字节后拒绝调用。 | probe-audit-encoder-dialog / probe-audit-lossy-encoder-readback<br>windows-audit-bound-mp3-full-1600000-3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 对话框配置 32 字节，1600000 Hz，6 声道，buildpeaks=true。写入器报告 2 声道，重开解码 24000 Hz、2 声道，256 帧摘要 3300991449，峰值文件 482 字节。请求声道数与实际不符时拒绝写入。修改配置字节后拒绝调用。 | probe-audit-encoder-dialog / probe-audit-lossy-encoder-readback<br>windows-audit-bound-mp3-full-1600000-6 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 对话框配置 12 字节，1536001 Hz，1 声道，buildpeaks=true。C++ 与桥接均未创建 FLAC 编码器，未验证写入或解码。修改配置字节后拒绝调用。 | probe-audit-encoder-dialog / probe-audit-lossy-encoder-readback<br>windows-audit-bound-flac-full-1536001-1 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 对话框配置 12 字节，1600000 Hz，2 声道，buildpeaks=true。C++ 与桥接均未创建 FLAC 编码器，未验证写入或解码。修改配置字节后拒绝调用。 | probe-audit-encoder-dialog / probe-audit-lossy-encoder-readback<br>windows-audit-bound-flac-full-1600000-2 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 对话框配置 12 字节，4000000 Hz，8 声道，buildpeaks=true。C++ 与桥接均未创建 FLAC 编码器，未验证写入或解码。修改配置字节后拒绝调用。 | probe-audit-encoder-dialog / probe-audit-lossy-encoder-readback<br>windows-audit-bound-flac-full-4000000-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3，200 Hz × 2 声道、399 Hz × 1 声道。重开为 8000 Hz。声道、256 帧解码和峰值文件大小与 C++ 一致。 | probe-audit-lossy-encoder-readback<br>windows-audit-sink-sub400-mp3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | OPUS，400 Hz × 2 声道、799 Hz × 1 声道。重开为 48000 Hz。声道、256 帧解码和峰值文件大小与 C++ 一致。 | probe-audit-lossy-encoder-readback<br>windows-audit-sink-sub800-opus |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | OPUS，37 Hz × 3 声道、800 Hz × 6 声道、100 Hz × 8 声道。重开为 48000 Hz。声道、256 帧解码和峰值文件大小与 C++ 一致。 | probe-audit-lossy-encoder-readback<br>windows-audit-sink-multichannel-opus |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | OPUS，1536001 Hz × 2 声道、4000000 Hz × 8 声道。重开为 48000 Hz。声道、256 帧解码和峰值文件大小与 C++ 一致。 | probe-audit-lossy-encoder-readback<br>windows-audit-sink-high-lossy-opus |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | Vorbis 配置 25 字节，400 Hz × 48 声道。各组写入声道数、重开采样率、声道数、解码摘要及峰值文件大小与 C++ 一致。 | probe-audit-vorbis-encoder / probe-audit-lossy-encoder-readback<br>windows-audit-bound-vorbis-400-48 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | Vorbis 配置 4 字节，48000 Hz × 160 声道。各组写入声道数、重开采样率、声道数、解码摘要及峰值文件大小与 C++ 一致。 | probe-audit-vorbis-encoder / probe-audit-lossy-encoder-readback<br>windows-audit-bound-vorbis-tag-48000-160 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | Vorbis 配置 4 字节，1536001 Hz × 8 声道。SDK 与桥接均未创建编码器，未验证写入及解码。 | probe-audit-vorbis-encoder / probe-audit-lossy-encoder-readback<br>windows-audit-bound-vorbis-tag-1536001-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | Vorbis 配置 25 字节，399 Hz × 9 声道、100 Hz × 12 声道、1 Hz × 16 声道、999 Hz × 17 声道。各组写入声道数、重开采样率、声道数、解码摘要及峰值文件大小与 C++ 一致。 | probe-audit-vorbis-encoder / probe-audit-lossy-encoder-readback<br>windows-audit-bound-vorbis-wide |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 83.125 与 0 BPM 均与 C++ 状态和实参一致。副本收到 0，启停均返回 1。解码 118 块，无新增 MIDI 事件，原 take 保持。仅确认传参与启停。 | source-midi-preview-zero |
| `SendLocalOscMessage` | REAPER 宿主行为 | 过去和未来的 NTP 时间标签，44 字节。C++ 的单条消息能静音。两种时间标签的原始包在发送后和等待后均未触发静音。 | probe-audit-osc-clock<br>windows-audit-osc-wall-clock |
| `SendLocalOscMessage` | REAPER 宿主行为 | 原始包，129、131、1024、8192、52429 层。字节数、摘要及静音状态一致。129 层错误内嵌长度在发送前被拒绝。 | probe-audit-osc-clock extent<br>windows-audit-bound-osc-depth |
| `SendLocalOscMessage` | REAPER 宿主行为 | 原始包，67、99、127、128 层。C++ 与桥接在发送后及 250 ms 后均未触发静音。 | probe-audit-osc-clock nested<br>windows-audit-bound-osc |
| `SendLocalOscMessage` | REAPER 宿主行为 | 标签 2，17、64 层。原始包与 C++ 分发结果相同。拒绝截断包。 | probe-osc-size timed<br>windows-audit-osc-raw-timed-nesting |
| `SendLocalOscMessage` | REAPER 宿主行为 | 显式即时展开，1、64 层。托管顺序分发与 C++ 逐条发送均触发静音，原始 bundle 未触发。已核对 UTF-8、预检和调用预算。 | probe-osc-size / 逐条消息<br>windows-audit-osc-immediate-bundle |
| `SendLocalOscMessage` | REAPER 宿主行为 | 16 MiB 托管缓冲，838861 层，最内层为空包。摘要 1310438997，C++ 与桥接均未触发静音。错误内嵌长度被拒绝。 | probe-audit-osc-clock extent<br>windows-audit-bound-osc-capacity |
| `SetTempoTimeSigMarker` | REAPER 宿主行为 | C++ 和桥接写入相同速度点，独立回环采集的脉冲数和相邻间隔一致。 | probe-media-tempo marker / Audio_RegHardwareHook / ReaWebClock CoreAudio process tap<br>source-media-explorer-loopback |
| `SetTempoTimeSigMarker` | REAPER 宿主行为 | C++ 和桥接写入相同速度点，比较晚起播及跨点的首轮事件。 | probe-media-tempo marker / source-media-explorer-midi-late<br>source-media-explorer-midi-late |
| `SetTempoTimeSigMarker` | REAPER 宿主行为 | C++ 和桥接写入相同速度点，比较宿主输出的脉冲间隔。 | probe-media-tempo marker / source-media-explorer-tempo<br>source-media-explorer-tempo |
| `SetTempoTimeSigMarker` | REAPER 宿主行为 | C++ 和桥接写入相同速度点，比较测试源起停、速度读回与真实素材不可用的结果。 | probe-media-tempo marker / probe-slice-clock<br>source-slice-preview-clock |
| `Splash_GetWnd` | REAPER 宿主行为 | 启动完成后检查启动画面窗口是否存在。启动结束后两端均无启动窗口。未验证启动画面可见阶段。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · params-Splash_GetWnd<br>windows-audit-params-Splash_GetWnd |
| `TakeFX_GetParamSectionName` | REAPER 宿主行为 | JSFX 和 ReaEQ，容量 6、512 的文本及终止符。两种插件在 C++ 与桥接均返回空分区名，终止符一致。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · params-TakeFX_GetParamSectionName<br>windows-audit-params-TakeFX_GetParamSectionName |
| `TakeFX_GetParamSectionName` | REAPER 宿主行为 | 已声明 SDK Test Controls 的 CLAP 参数 Audit level，容量 512、6。CLAP 声明了分区，7.86 的 C++ 直调与桥接均返回空字符串。VST3 缺少能返回非空分区的实例，非空文本尚未实测。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · params-TakeFX_GetParamSectionName-module<br>windows-audit-params-TakeFX_GetParamSectionName-module |
| `TrackCtl_SetToolTip` | REAPER 宿主行为 | 两处屏幕坐标的工具提示以及空文本撤回，核对 SWELL 窗口。两端的提示窗均移动 180×80 像素。SWELL 标题为空，未提供置顶样式。撤回后窗口隐藏。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · params-TrackCtl_SetToolTip<br>windows-audit-params-TrackCtl_SetToolTip |
| `TrackFX_GetParamSectionName` | REAPER 宿主行为 | CLAP 声明分区的参数，普通及输入链，512 和 6 字节缓冲。两条链的 CLAP 参数声明分区，C++ 和桥接均返回成功及空串，未取得非空名称。 | tests/native_surface_observer.cpp · tests/fixtures/native_sdk_windows_audit.js · params-TrackFX_GetParamSectionName<br>windows-audit-params-TrackFX_GetParamSectionName |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 已测不相交裁剪的布尔读回值和像素数与 C++ 一致，仅限该构建。 | windows-audit-evidence-background-wide-disjoint |

## 未对齐的参数和模式

| API | 参数或模式 | 处理性质 | 限制来源 | 依据与边界 | 后续验收 |
| --- | --- | --- | --- | --- | --- |
| `get_config_var` | g_config_project 等未核实布局的字段<br>`name, szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 桥接只复制布局已核实的非空字段。SDK 空指针单独按空值处理。 | g_config_project 非空时仍缺少可复制的值类型和有效期声明。空指针按 SDK 原值处理。 |
| `GetColorThemeStruct` | 颜色主题后段未定型的 288 个位置<br>`szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 结构长 2912 字节，字体槽 60 字节。前 244 个索引含 229 个整数和 15 个播放状态字体位置。351 个颜色键逐项修改和恢复，另确认 136 个具名颜色位置。未定型的 288 个位置返回 null。 | 按公开成员声明或可独立验证的字段映射，确认余下位置的宽度、类型与有效期。SDK 按索引返回整数不能证明其为颜色。 |
| `GetIconThemePointer` | 未公开的图标条目及结构字段<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 当前只适配已识别的图标、位图和元数据。空返回无法确认非空对象类型。 轨道与混音器各 4 个按钮的像素摘要、独立图层和缩略图与 C++ 一致。 | 未声明条目仍需确认对象类型、成员位置、借用期和主题切换后的失效规则。 |
| `GetIconThemePointerForDPI` | 未公开的图标条目及结构字段<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 当前只适配已识别的图标、位图和元数据。空返回无法确认非空对象类型。 轨道与混音器各 4 个按钮的像素摘要、独立图层和缩略图与 C++ 一致。 已核对 dpisc 256、384 和 4096。 | 未声明条目仍需确认对象类型、成员位置、借用期和主题切换后的失效规则。 |
| `GetIconThemeStruct` | 未公开的图标条目及结构字段<br>`szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 当前只适配已识别的图标、位图和元数据。空返回无法确认非空对象类型。 轨道与混音器各 4 个按钮的像素摘要、独立图层和缩略图与 C++ 一致。 | 未声明条目仍需确认对象类型、成员位置、借用期和主题切换后的失效规则。 |
| `GetMediaItemTake_Source` | 返回源的 BeginMidiWrite / 外部 MIDI | 保留保护 | ReaWebAPI 桥接限制 | 取得 take 源与调用托管方法分开判断。未转换的文件源不能直接进入写入会话。 | 直接写入外部 MIDI 前，须能同时恢复磁盘文件和工程内事件。显式嵌入后可使用工程内事务。 |
| `LICE_ScaledBlit` | 定点步幅、混合操作与增益<br>`srcx, srcy, srcw, srch, dstw, dsth, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 独立托管系统位图原始尺寸及不同绘图比例，双线性、源 Alpha、增益 ±45000 共 12 组像素对照一致。不透明源触发溢出保护，像素未变。此前软件位图已核对 24 组。 增加 9 组源和目标缩放比例，含 8×8 源最小缩至 1 像素，54 个增益与混合组合的像素摘要、覆盖数与 C++ 一致。 双线性源 Alpha 的 8 组异比例位图（最低 1/256 倍），48 组操作与增益的像素摘要、覆盖数均与 C++ 一致。 软件位图与 0.5、1.5、2 倍系统位图双向混合，36 组双线性采样的像素摘要和覆盖数均与 SDK 一致。 | 重叠存储、可见区域的定点采样游标和混合中间值仍受限。 |
| `LICE_ThickFLine` | 极远端点、超宽笔画与抗锯齿增益<br>`dest, x1, y1, x2, y2, wid, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 托管正向系统位图在原始、1.25 和 2 倍缩放下核对超宽横线、竖线和斜线。抽样行摘要及改写数与 C++ 一致。脚本超出累计预算保留首笔。 另核对 0.75、1.25 和 2 倍绘图比例的 4 组超宽笔画，含物理坐标、反向线段与脚本累计预算。实测均为正向存储。 倒置存储的 4096×2304 位图上，4 组超宽笔画逐像素相同，行填充和首尾保护行完整。 倒置软件位图 4608×3968，4 组超宽笔画与 SDK 逐像素一致，最多改写 18268672 个像素，行填充和保护行完整。 | 尚缺真实倒置系统位图，软件包装位图不能证明该存储布局。极端增益和累计工作量仍受限。 |
| `PCM_Sink_CreateEx` | 编码器配置与声道、采样率组合<br>`cfg, cfg_sz, nch, srate` | 边界待核、保留保护 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 16 组 MP3、Opus 和 Vorbis。15 组写入和重开解码与 C++ 一致，1 组 Vorbis 同为空。此前已对照多声道 MP3 完整配置和高采样率 FLAC。 另核对 28 组，26 组写入、解码摘要和峰值文件长度与 C++ 一致。仅传 Vorbis 标签时 2 MHz 32 声道和 4 MHz 单声道均返回空。256 声道的 5 个输入只验收桥接拒绝。 Vorbis 另核对 9 组。完整配置的 800 Hz × 96、1 Hz × 128、999 Hz × 255，以及仅格式标签的 1 Hz × 255 均写入并重开。另 5 组均为空。 另测 15 组 Vorbis，10 组写入并重开，5 组未创建编码器。 Vorbis 1 Hz，64、128、255 声道按写入器实际声道数单次写入 256 帧，重开后的样本摘要、峰值文件长度与 C++ 一致。257 帧超限请求已拒绝。 | 其余配置须有编码器完整配置块或可解码的对照输出。创建成功或返回空均不能说明所有参数组合有效。 |
| `PCM_Source_BuildPeaks` | 借用源的独立解码及 SECTION 深度<br>`src` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 借用 WAVE 的 21、22 层 SECTION 均完成独立复制、8 点峰值读回及提前释放。同步复制较慢。 Opus 和 CAF 原始及单层反向 SECTION 完成冷构建、独立释放和 8 点读回。文件 MIDI 与 C++ 均返回 0，原源和副本的音符峰值一致。 Opus 第 21、22 层的副本均完成 8 点读回，提前释放后原源仍可用。 WAVPACK 第 21、22 层通过冷构建、8 点读回及提前释放。 | WAVE、OPUS、WAVPACK 超过 22 层，其他常规音频超过 20 层，VIDEO 超过 16 层或 REX 超过 1 层仍缺复制、构建和释放证据。 |
| `PlayTrackPreview2Ex` | 借用源与嵌套预览<br>`preview` | 边界待核、保留保护 | ReaWebAPI 桥接限制 |  两层 Opus、WavPack、CAF 及分别嵌套 7、8、10 层的副本均可播放。删除原媒体项后电平和位置仍更新，7、8、10 层另核对释放后静音。 23 层 WAVE 副本通过桥接直调和脚本对照。C++ 启动约 2039 ms，移除原项后位置从 0.0243 变为 0.2023 秒，电平非零。停止释放约 659 ms，随后静音。 23 层 OPUS 和 WAVPACK 副本完成删除原项后的播放和释放，C++ 启动约 1799–1859 ms。 | 其他解码器第 23 层、更深嵌套及含画面源仍须验证独立播放和释放。深层复制可能阻塞宿主线程数秒。 |
| `PlayTrackPreview2Ex` | measure_align 超过 1048576.5<br>`measure_align` | 边界待核 | ReaWebAPI 桥接限制 | 切换工程后 524289、1048576、1048576.5 三组目标轨道与设备峰值均与 C++ 一致。首次电平观测差值小于 0.3 秒，未判定采样级对齐。 | 大于 1048576.5 的值仍受限。需用音频块内的起始采样核对精确时序。 |
| `plugin_getapi` | 独立扩展的未声明 ABI<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 独立地址调用要求已发布的签名和提供者。 | 独立扩展仅给出地址时缺调用签名、线程及注销后对象寿命，须由提供者声明。 |
| `plugin_register` | hwnd_info 三参数及其他未适配的注册载荷<br>`name, infostruct` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 当前窗口信息提供者只绑定双参数回调。 C++ 三参数 hwnd_info 对主窗口收到 2 次空 MSG 查询，可切换文本框判定，注销后无回调。键盘翻译未产生目标非空 MSG。 | 需实际分发时收到可观察的非空 MSG，核对字段和回调内的有效期。其他注册键按各自载荷约定处理。 |
| `projectconfig_var_addr` | 未知偏移和受限标志写入<br>`proj, idx` | 边界待核、待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 两标签各核对 projshowgrid、projgroupover、projgridframe 的帧、小节、摇摆位，动作状态、原值恢复和 RPP 与 C++ 一致。此前 6 组 projsellock 掩码已通过。 前台、后台各 18 种网格切换的返回值、动作状态、另一标签和 RPP 保存值与 C++ 一致。重复写 72 保持原值，2、65、73 被拒绝。 projsellock 的 13 个单项开关在两标签分别核对了开关状态、重复写入及持久化。 两个标签各核对 projsellock=16387 与 64、128、256、512 分别组合，写入、恢复及另一标签隔离一致。 前后台分别核对 projsellock=16387 叠加 1024、2048、4096，恢复与标签隔离一致。 | 其余偏移缺类型、宽度或写入语义。未核实的保留位仍禁止改写。 |
| `realloc_cmd_register_buf` | 跨文档的全局注册栈<br>`ptr, ptr_size` | 保留保护 | ReaWebAPI 桥接限制 | 托管注册与清理按文档隔离。 | 跨文档共享宿主注册栈时，须确保注销不会清理其他文档或外部扩展的注册。 |
| `ReaperGetPitchShiftAPI` | 返回对象 set_nch 与 Extended | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 通道数限制为 1–64，扩展只接收已声明的载荷。 48 kHz 双声道下默认及 8 种算法的 GET_CHAN_LIMIT 均返回 0，未给出明确上限。 | 查询 0 不能说明支持任意声道数。超过 64 声道及非空 Extended 第三参数仍须算法方给出范围和载荷定义。 |
| `screenset_register` | 旧式 void* 回调<br>`callbackFunc, param` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 托管状态和已发布回调使用新版 ABI。 nativeScreenset 注册期间不能撤回，注销后可撤回。窗口集保存重载后与 C++ 新版回调均恢复 41。 | 旧式 callbackFunc 仅声明为 void*，仍缺旧版调用约定。已验证的发布对象使用 screenset_registerNew。 |
| `WDL_VirtualWnd_ScaledBlitBG` | 背景裁剪、增益及定点混合<br>`destx, desty, destw, desth, clipx, clipy, clipw, cliph, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 独立托管系统位图原始尺寸及不同绘图比例，双线性、源 Alpha、增益 ±45000 共 12 组像素对照一致。不透明源触发溢出保护，像素未变。此前软件位图已核对 24 组。 增加 9 组背景跨比例采样。54 个增益与混合组合的像素摘要、覆盖数与 C++ 一致，未据此判定布尔返回值。 双线性源 Alpha 的 8 组异比例位图（最低 1/256 倍），48 组操作与增益的像素摘要、覆盖数均与 C++ 一致。未据此认定布尔返回值。 软件位图与 0.5、1.5、2 倍系统位图双向混合，36 组双线性采样的像素摘要和覆盖数均与 SDK 一致。仅核对像素。 macOS arm64 另核对 448 组返回值，整图返回低字节随位图实例变化，分块空裁剪时随横坐标变化。SDK 声明 bool，WDL 参考实现为 void，无法据此判定布尔结果。 | 透明分块、复杂裁剪和混合算术仍需核对。布尔返回契约另核。 |

## 待证索引

按未结范围分组，具体参数见验收数据和 Excel 的「未结模式」。

- joystick_create, joystick_destroy, joystick_enum, joystick_getaxis, joystick_getbuttonmask, joystick_getinfo, joystick_getpov, joystick_update（8） `joystick_create`、`joystick_destroy`、`joystick_enum`、`joystick_getaxis`、`joystick_getbuttonmask`、`joystick_getinfo`、`joystick_getpov`、`joystick_update`

## 专项用例

按证据记录计数。原生对照通过只确认原生路径。历史尝试保留原判，不计入当前缺口。

| 通过 | 桥接对齐 | 未对齐 | 缺验收条件 | 仅原生对照 | 历史记录 |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 3456 | 75 | 1 | 13 | 16 | 0 |

## 桥接限制（1 条）

| 用例 / 路径 | 接口与参数 | 限制来源 | 已确认结果 | 宿主效果 | 范围或后续条件 |
| --- | --- | --- | --- | --- | --- |
| `source-midi-staged-file` / direct | BeginMidiWrite / ADDMIDIEVENTS<br>外部 .mid 不转换，直接分块提交 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 子项对齐。底层 -2、-1 两块直写均返回 0，文件未变。托管会话不接受外部文件源。 | 托管入口受限<br>外部 .mid 未转换为工程内源时不能使用托管跨块会话。原生分块直写后仍为 9 条事件、76 字节。 | 需先验证可写的文件源和跨块失败后的文件回滚。可显式调用 ConvertMidiToInProject。 |

## 已对齐的调用与宿主效果（75 条）

| 用例 / 路径 | 接口与参数 | 限制来源 | 已确认结果 | 宿主效果 | 范围或后续条件 |
| --- | --- | --- | --- | --- | --- |
| `audio-input-activity` / direct | GetInputActivityLevel<br>选择器 0、1024，静音条件 | REAPER 宿主行为、缺少验收条件 | 选择器 0、1024，双通道静音读数均为 −150。 | 未测得非静音电平<br>无可采集的 CoreAudio 输入，历史两端均无明显电平变化。 | 尚无带信号的电平对照。 |
| `audio-input-activity` / script | GetInputActivityLevel<br>选择器 0、1024，静音条件 | REAPER 宿主行为、缺少验收条件 | 选择器 0、1024，双通道静音读数均为 −150。 | 未测得非静音电平<br>无可采集的 CoreAudio 输入，历史两端均无明显电平变化。 | 尚无带信号的电平对照。 |
| `dock-own-window-refresh-effect` / direct | DockWindowRefreshForHWND<br>自身已停靠 Web 窗口 HWND，停靠状态不变 | REAPER 宿主行为 | 已停靠的自身窗口。空闲、桥接和 C++ 的视图失效与 Metal 绘制次数均为 0。 | 未观测到重绘<br>监测停靠 Web 视图及父视图。空闲、桥接调用后、C++ 直调后的失效与 Metal 绘制计数均为 0。未证明重绘。 | 未证明刷新产生了重绘。 |
| `dock-own-window-refresh-effect` / script | DockWindowRefreshForHWND<br>自身已停靠 Web 窗口 HWND，停靠状态不变 | REAPER 宿主行为 | 已停靠的自身窗口。空闲、桥接和 C++ 的视图失效与 Metal 绘制次数均为 0。 | 未观测到重绘<br>监测停靠 Web 视图及父视图。空闲、桥接调用后、C++ 直调后的失效与 Metal 绘制计数均为 0。未证明重绘。 | 未证明刷新产生了重绘。 |
| `joystick-availability` / direct | joystick_enum<br>index=0，无设备时的返回 | REAPER 宿主行为、缺少验收条件 | 无设备时 joystick_enum(0) 两端均返回 null。 | 无可枚举设备<br>C++ 与桥接均未枚举到设备。 | 未核验非空 GUID 和名称。 |
| `joystick-availability` / script | joystick_enum<br>index=0，无设备时的返回 | REAPER 宿主行为、缺少验收条件 | 无设备时 joystick_enum(0) 两端均返回 null。 | 无可枚举设备<br>C++ 与桥接均未枚举到设备。 | 未核验非空 GUID 和名称。 |
| `midi-source-activewindow-docked` / direct | SWELL SetActiveWindow<br>停靠双编辑器，操作前后读回活动窗口 | REAPER 宿主行为 | 9 次活动编辑器所属 take 与 C++ 直调一致。 | 操作后仍为同一编辑器，未观察到切换。 | 仅确认活动窗口读回，不保证宿主切换。 |
| `midi-source-activewindow-floating` / direct | SWELL SetActiveWindow<br>浮动双编辑器，操作前后读回活动窗口 | REAPER 宿主行为 | 9 次活动编辑器所属 take 与 C++ 直调一致。 | 操作后仍为同一编辑器，未观察到切换。 | 仅确认活动窗口读回，不保证宿主切换。 |
| `midi-source-directed-docked` / direct | SWELL 定向鼠标消息<br>停靠双编辑器，操作前后读回活动窗口 | — | 25 次活动编辑器所属 take 与 C++ 直调一致。 | 检测到活动编辑器切换。 | 仅确认活动窗口读回，不保证宿主切换。 |
| `midi-source-directed-floating` / direct | SWELL 定向鼠标消息<br>浮动双编辑器，操作前后读回活动窗口 | REAPER 宿主行为 | 17 次活动编辑器所属 take 与 C++ 直调一致。 | 操作后仍为同一编辑器，未观察到切换。 | 仅确认活动窗口读回，不保证宿主切换。 |
| `midi-source-editor-reopen-floating` / direct | REAPER 原生打开动作<br>浮动双编辑器，操作前后读回活动窗口 | REAPER 宿主行为 | 6 次活动编辑器所属 take 与 C++ 直调一致。 | 操作后仍为同一编辑器，未观察到切换。 | 仅确认活动窗口读回，不保证宿主切换。 |
| `midi-source-independent-file` / direct | PCM_source::Extended · SETASSECONDARYSOURCE<br>内存或文件源，指定已打开的主 MIDI take 源 | REAPER 宿主行为 | 文件及内存独立源指定主源时均返回 0，状态、关闭后状态均为 0。 | 未挂接<br>补充对照仅由 C++ 对非空 Duplicate 调用。新增非空工程 MIDI 源的独立副本。C++ 指定已打开的主源时返回 0。未建立挂接，关闭后释放成功。 | 需找到直调可建立关联的独立源，核验关联期间的释放保护及关窗后释放。 |
| `midi-source-independent-implicit` / direct | PCM_source::Extended · SETASSECONDARYSOURCE<br>内存或文件源，主源为 null | REAPER 宿主行为 | 文件及内存独立源传 null 主源均返回 0，状态、关闭后状态均为 0。 | 未挂接<br>补充对照仅由 C++ 对非空 Duplicate 调用。同一类独立副本传 null 主源，C++ 返回 0，主编辑器仍打开，独立副本未挂接。 | 需找到直调可建立关联的独立源，核验关联期间的释放保护及关窗后释放。 |
| `midi-source-independent-openeditor` / direct | PCM_source::Extended · OPENEDITOR<br>内存或文件源，主窗 HWND、null、null | REAPER 宿主行为 | 文件及内存独立源传主窗口及两个 null 均返回 0，未打开编辑器。 | 未开窗<br>补充对照仅由 C++ 对非空 Duplicate 调用。非空独立副本调用 OPENEDITOR，主窗口及两个 null 参数。C++ 返回 0，没有打开编辑器，随后释放。 | 需找到直调可建立关联的独立源，核验关联期间的释放保护及关窗后释放。 |
| `midi-source-lower-clef-reopened` / direct | PCM_source::Extended<br>GETNOTATIONSETTINGS(what=2) → clef2，修改下谱表后保存重开 | REAPER 宿主行为 | 保存重开后 what=2 返回 1。C++ 未写入 clef2，桥接以 null 表示未写入。 | 未输出下谱号<br>上下谱号及下谱表变更保存重开后，960 PPQ 的 Alto 事件仍在。C++ 返回 1，只写上谱号 1 字节。下谱号缓冲未写，桥接为 null。 | 记谱事件存在不代表宿主写出了第二谱号。 |
| `source-media-explorer-loopback` / direct | Media Explorer<br>timepos=1.5，bpm=60，lineartempo=false。120→60 BPM，媒体浏览器匹配开关、晚起播和播放跨点 | REAPER 宿主行为 | 独立 CoreAudio 采集 48 kHz 输出。C++ 与桥接工程播放各 4 个脉冲。媒体浏览器匹配关闭、开启、晚起播、跨点分别采到 8、8、4、8 个脉冲。四组共 24 个相邻间隔与 C++ 和宿主回调逐帧一致。 | 从 0 秒起播，匹配关闭和开启均为 24000 帧。开启匹配后从 1.75 秒起播，间隔为 48070、48060、48060 帧。播放跨过 1.5 秒速度点仍为 24000 帧，未自动切到 60 BPM。 | 按相邻脉冲间隔判定。媒体浏览器跨点连续跟速不属于速度标记写入保证。 |
| `source-media-explorer-midi-late` / direct | Media Explorer<br>timepos=1.5，bpm=60，lineartempo=false。从速度点后开始 MIDI 试听 | REAPER 宿主行为 | 从 1.75 秒起播和从 0 随工程跨过速度点，首轮 MIDI 音高均为 65、66、67、68，间隔 500、500、562.5、437.5 ms，与 C++ 一致。宿主未按 60 BPM 自动加倍。 | 从 1.75 秒起播和从 0 随工程跨过速度点，首轮 MIDI 音高均为 65、66、67、68，间隔 500、500、562.5、437.5 ms，与 C++ 一致。宿主未按 60 BPM 自动加倍。 | 连续跟速不属于速度标记写入保证。 |
| `source-media-explorer-tempo` / direct | Media Explorer<br>timepos=1.5，bpm=60，lineartempo=false。试听速度与工程变速点 | REAPER 宿主行为 | 48 kHz 输出回调中，0 秒起播与随工程跨点均为 500 ms，从 1.75 秒起播约 1001 ms。两端一致，未观察到播放中自动切速。 | 48 kHz 输出回调中，0 秒起播与随工程跨点均为 500 ms，从 1.75 秒起播约 1001 ms。两端一致，未观察到播放中自动切速。 | 连续跟速不属于速度标记写入保证。 |
| `source-midi-audition-file` / direct | PCM_source::Extended · SHOWMIDIPREVIEW<br>文件型 MIDI 编辑器，匹配琴键的音高、通道并检查停止。 仅限活动编辑器独占的工程 MIDI take。 | REAPER 宿主行为 | 文件源实按琴键音高 62，通道 1，有音频。按同一琴键事件对照，主源起音、松开和停止均返回 1，次级源均返回 0。关闭编辑器后无迟发音符。 | 显式事件列表未产生轨道音符或音频。<br>文件源实按琴键音高 62，通道 1，有音频。按同一琴键事件对照，主源起音、松开和停止均返回 1，次级源均返回 0。关闭编辑器后无迟发音符。 | 需可观测显式列表试听的接收端，或宿主说明显示与发声的关系。 |
| `source-midi-audition-secondary` / direct | PCM_source::Extended · SHOWMIDIPREVIEW<br>挂接次级源，状态 2，音高 69，列表与停止 | REAPER 宿主行为 | 次级源状态 2。音高 69 列表及空列表停止均返回 0，均无轨道输出。 | 未采到试听信号<br>另测琴键及原生调用。次级源挂接成功，状态 2。主编辑器琴键能发声，次级源同音高、同通道起止及停止均返回 0，未采集到输出。 | 需要能观察到显式列表输出的接收路径，或宿主明确该调用仅用于界面显示。 |
| `source-midi-editor-audition` / direct | PCM_source::Extended · SHOWMIDIPREVIEW<br>内置编辑器琴键与 SDK 列表试听、停止、关窗对照。 仅限活动编辑器独占的工程 MIDI take。 | REAPER 宿主行为 | 主源音高 53，三组列表返回 1，均无 MIDI 或音频。原生琴键另有输出。 | 未采到试听信号<br>另测琴键及原生调用。原生琴键产生音符 55 的 Note On、Off 及音频。SHOWMIDIPREVIEW 返回 1，未测到轨道起音。停止、关闭及释放后无残留。 | 需要能观察到显式列表输出的接收路径，或宿主明确该调用仅用于界面显示。 |
| `source-midi-editor-matched-audition` / direct | PCM_source::Extended · SHOWMIDIPREVIEW<br>按真实琴键音高和声道构造 Note On/Off，再起音并停止。 仅限活动编辑器独占的工程 MIDI take。 | REAPER 宿主行为 | 实按琴键有 MIDI 和音频。音高 55，通道 1，力度 127。两端的起音、松开、再次起音与停止均返回 1，未采到音符或音频。 | 显式事件列表未产生轨道音符或音频。<br>实按琴键有 MIDI 和音频。音高 55，通道 1，力度 127。两端的起音、松开、再次起音与停止均返回 1，未采到音符或音频。 | 需可观测显式列表试听的接收端，或宿主说明显示与发声的关系。 |
| `source-midi-editor-show-direct` / direct | PCM_source::Extended · SHOWMIDIPREVIEW<br>活动主源提交列表，检查返回与关窗释放 | REAPER 宿主行为 | 主源音高 53，起音、松开、组合列表均返回 1，关闭后编辑器状态均为 0。 | 未采到试听信号<br>另测琴键及原生调用。原生琴键正向对照有效。活动主源提交同音高事件返回 1，停止及释放后无残留，提交期间未采集到实际音频。 | 需要能观察到显式列表输出的接收路径，或宿主明确该调用仅用于界面显示。 |
| `source-midi-live-latency` / direct | PCM_source::Extended · ADDMIDIEVENTS<br>录音块 latency=±50 ms | REAPER 宿主行为 | macOS 实录全替换、触键替换、锁存替换分别为 53、48、48 块，按模式合并为 1、2、1 个完整区间。原延迟、0、±50 ms 的事件均与 SDK 及原录音一致。 | 改变 latency 未导致事件位移，C++ 结果相同。<br>macOS 实录全替换、触键替换、锁存替换分别为 53、48、48 块，按模式合并为 1、2、1 个完整区间。原延迟、0、±50 ms 的事件均与 SDK 及原录音一致。 | 仅核对按模式合并的完整音符区间和录音结果。未重放每个原始块的活动位，不推定延迟补偿生效。 |
| `source-midi-preview-direct` / direct | PCM_source::Extended · SHOWMIDIPREVIEW + SETPREVIEWTEMPO<br>对照固定 BPM 和 0 BPM 的音符间隔，另核对活动编辑器试听。 | REAPER 宿主行为 | 两工程固定 120 BPM 起播均采到 4 个音符，间隔 0.5 秒。速度为 0 时两端均能起停，无 MIDI 输出。活动编辑器琴键可发声，同音高显式列表均无输出。 | 速度设为 0 时两端都没有产生 MIDI 音符。<br>两工程固定 120 BPM 起播均采到 4 个音符，间隔 0.5 秒。速度为 0 时两端均能起停，无 MIDI 输出。活动编辑器琴键可发声，同音高显式列表均无输出。 | 需要实际输出 MIDI 音符的跟速源，才能核对工程时钟和起音。 |
| `source-midi-preview-native-clock` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。0 与 1.75 秒起点，对比固定 BPM、工程时钟和播放位置通知。 | REAPER 宿主行为 | 0 和 1.75 秒起播，take、副本和逐块指定工程 BPM 均无输出。固定 120 BPM 时两端均解出 4 个音符，间隔 0.5 秒。 | 速度设为 0 时两端都没有产生 MIDI 音符。<br>0 和 1.75 秒起播，take、副本和逐块指定工程 BPM 均无输出。固定 120 BPM 时两端均解出 4 个音符，间隔 0.5 秒。 | 需要实际输出 MIDI 音符的跟速源，才能核对工程时钟和起音。 |
| `source-midi-preview-project-binding` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。在两个不同速度图的工程中，从 120、60、90、150 BPM 段起播。 | REAPER 宿主行为 | 工程 A 的 120、60 BPM 和工程 B 的 90、150 BPM 段分别以 0 起播，两端设置、启动、停止均返回 1。固定 120 BPM 时两工程各输出 4 个音符。 | 速度设为 0 时两端都没有产生 MIDI 音符。<br>工程 A 的 120、60 BPM 和工程 B 的 90、150 BPM 段分别以 0 起播，两端设置、启动、停止均返回 1。固定 120 BPM 时两工程各输出 4 个音符。 | 需要实际输出 MIDI 音符的跟速源，才能核对工程时钟和起音。 |
| `source-midi-record-replacement` / direct | PCM_source::Extended · ADDMIDIEVENTS<br>全替换、触键替换、锁存替换的 latency | REAPER 宿主行为 | macOS 实录全替换、触键替换、锁存替换分别为 53、48、48 块，按模式合并为 1、2、1 个完整区间。原延迟、0、±50 ms 的事件均与 SDK 及原录音一致。 | 改变 latency 未导致事件位移，C++ 结果相同。<br>macOS 实录全替换、触键替换、锁存替换分别为 53、48、48 块，按模式合并为 1、2、1 个完整区间。原延迟、0、±50 ms 的事件均与 SDK 及原录音一致。 | 仅核对按模式合并的完整音符区间和录音结果。未重放每个原始块的活动位，不推定延迟补偿生效。 |
| `source-midi-tempo-context` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。转发源跟踪项目时间、BPM 与解码结果。 | REAPER 宿主行为 | 转发源从 0.25 和 1.625 秒起播，两端的绝对时间均推进超过 1.5 秒，首末 force_bpm 为 0，输出 MIDI 的块数均为 0。 | 速度设为 0 时两端都没有产生 MIDI 音符。<br>转发源从 0.25 和 1.625 秒起播，两端的绝对时间均推进超过 1.5 秒，首末 force_bpm 为 0，输出 MIDI 的块数均为 0。 | 需要实际输出 MIDI 音符的跟速源，才能核对工程时钟和起音。 |
| `source-midi-tempo-explicit-notify` / direct | PCM_source::Extended · NOTIFYPREVIEWPLAYPOS<br>传入位置指针或 null，工程 take 和副本 | REAPER 宿主行为 | 工程 take 和独立副本均设置 0 BPM。每个源以 48 kHz、每块 480 帧解码 3 秒。300 次位置通知无正返回，null 停止均返回 0，两端均无音符。 | 未观察到位置通知生效。<br>工程 take 和独立副本均设置 0 BPM。每个源以 48 kHz、每块 480 帧解码 3 秒。300 次位置通知无正返回，null 停止均返回 0，两端均无音符。 | 需要实际输出 MIDI 音符的跟速源，才能核对工程时钟和起音。 |
| `source-midi-tempo-file-context` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。含独立速度表的 MIDI 文件，与工程速度及固定速度对照。 | REAPER 宿主行为 | 内含 90→150 BPM 速度表的 MIDI 文件的 take 与副本在 130→65、84→151 BPM 两张工程速度图上，从 0.125、1.375 秒起读。固定 108 BPM 均有音符，0 BPM 均无音符。两端的音高、时刻和返回值一致。 | 速度设为 0 时两端都没有产生 MIDI 音符。<br>内含 90→150 BPM 速度表的 MIDI 文件的 take 与副本在 130→65、84→151 BPM 两张工程速度图上，从 0.125、1.375 秒起读。固定 108 BPM 均有音符，0 BPM 均无音符。两端的音高、时刻和返回值一致。 | 需要实际输出 MIDI 音符的跟速源，才能核对工程时钟和起音。 |
| `source-midi-tempo-follow` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。工程从 120 变为 60 BPM，比较起播及跨点音符间隔。 | REAPER 宿主行为 | 从 0.25 秒起播，双端解码均跨过 1.5 秒的 120→60 BPM 点。0 BPM 均无音符，固定 110 BPM 时 4 个音符的间隔均约 0.545 秒。 | 速度设为 0 时两端都没有产生 MIDI 音符。<br>从 0.25 秒起播，双端解码均跨过 1.5 秒的 120→60 BPM 点。0 BPM 均无音符，固定 110 BPM 时 4 个音符的间隔均约 0.545 秒。 | 需要实际输出 MIDI 音符的跟速源，才能核对工程时钟和起音。 |
| `source-midi-tempo-take-context` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。工程 take 与独立副本在 0 BPM 下的上下文对照。 | REAPER 宿主行为 | 工程内 MIDI的 take 与副本在 130→65、84→151 BPM 两张工程速度图上，从 0.125、1.375 秒起读。固定 108 BPM 均有音符，0 BPM 均无音符。两端的音高、时刻和返回值一致。 | 速度设为 0 时两端都没有产生 MIDI 音符。<br>工程内 MIDI的 take 与副本在 130→65、84→151 BPM 两张工程速度图上，从 0.125、1.375 秒起读。固定 108 BPM 均有音符，0 BPM 均无音符。两端的音高、时刻和返回值一致。 | 需要实际输出 MIDI 音符的跟速源，才能核对工程时钟和起音。 |
| `source-midi-write-timing-latency-modes` / direct | PCM_source::Extended · ADDMIDIEVENTS<br>mode=1、65537，latency=±80 ms | REAPER 宿主行为 | 量化模式 1、65537 分别传 0、±80 ms，六组事件逐条相同。 | 未出现 PPQ 位移<br>48 kHz、量化网格 0.5、首事件 10 ms，模式 1 与 65537 分别传 0、±80 ms。六组桥接和 C++ 事件逐条相同，延迟变化未改变 PPQ。 | 不据此推断延迟补偿生效。 |
| `source-slice-preview-clock` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>timepos=1.5，bpm=60，lineartempo=false。sliceTempo=0。固定速度对照，0 BPM 从 1.75 秒起播或随工程播放跨过速度点。 | REAPER 宿主行为 | C++ 和桥接分别写入速度点，原生切片测试源均能起停并输出非零音频。固定 120 和请求 0 的试听读回分别为 120 和 0。真实 RX2 均识别为不可用的 WAVE，未测到解码及实际切片变速。 | C++ 和桥接分别写入速度点，原生切片测试源均能起停并输出非零音频。固定 120 和请求 0 的试听读回分别为 120 和 0。真实 RX2 均识别为不可用的 WAVE，未测到解码及实际切片变速。 | 需 arm64 REX2 解码器。当前 REX 共享库只有 Intel 架构。真实素材的切片变速需另验。 |
| `windows-audit-midi-config-empty` / direct | get_midi_config_var<br>midi、midiins、midiouts 和不存在的键 | REAPER 宿主行为 | 这四个查询的 SDK 指针均为空，大小为 0，桥接一致，未观察到非空配置。 | 这四个查询的 SDK 指针均为空，大小为 0，桥接一致，未观察到非空配置。 | 已核对所列模式。 |
| `windows-audit-midi-config-empty` / script | get_midi_config_var<br>midi、midiins、midiouts 和不存在的键 | REAPER 宿主行为 | 这四个查询的 SDK 指针均为空，大小为 0，桥接一致，未观察到非空配置。 | 这四个查询的 SDK 指针均为空，大小为 0，桥接一致，未观察到非空配置。 | 已核对所列模式。 |
| `windows-audit-sdk-accessor-hash-parity` / direct | GetAudioAccessorHash<br>take 和轨道访问器，读取 16 帧后查询 128 字节摘要 | REAPER 宿主行为 | SDK 和桥接均未写入摘要，释放后桥接拒绝失效句柄。 | SDK 和桥接均未写入摘要，释放后桥接拒绝失效句柄。 | 已核对所列模式。 |
| `windows-audit-sdk-accessor-hash-parity` / script | GetAudioAccessorHash<br>take 和轨道访问器，读取 16 帧后查询 128 字节摘要 | REAPER 宿主行为 | SDK 和桥接均未写入摘要，释放后桥接拒绝失效句柄。 | SDK 和桥接均未写入摘要，释放后桥接拒绝失效句柄。 | 已核对所列模式。 |
| `windows-audit-params-GetCursorContext` / direct | GetCursorContext<br>设置包络上下文并切换到 FX | REAPER 宿主行为 | 两组当前值均为 -1，与 SDK 相同，最近有效值另由 GetCursorContext2 核对。 | 两组当前值均为 -1，与 SDK 相同，最近有效值另由 GetCursorContext2 核对。 | 已核对所列模式。 |
| `windows-audit-params-GetCursorContext` / script | GetCursorContext<br>设置包络上下文并切换到 FX | REAPER 宿主行为 | 两组当前值均为 -1，与 SDK 相同，最近有效值另由 GetCursorContext2 核对。 | 两组当前值均为 -1，与 SDK 相同，最近有效值另由 GetCursorContext2 核对。 | 已核对所列模式。 |
| `windows-audit-params-GetFocusedFX` / direct | GetFocusedFX<br>关闭、显示 take FX 浮窗及 FX 链 | REAPER 宿主行为 | 已确认窗口可见。两端三组均为 [0,0,0,0]，未观察到 take FX 焦点。轨道 FX 另有既有阳性记录。 | 已确认窗口可见。两端三组均为 [0,0,0,0]，未观察到 take FX 焦点。轨道 FX 另有既有阳性记录。 | 已核对所列模式。 |
| `windows-audit-params-GetFocusedFX` / script | GetFocusedFX<br>关闭、显示 take FX 浮窗及 FX 链 | REAPER 宿主行为 | 已确认窗口可见。两端三组均为 [0,0,0,0]，未观察到 take FX 焦点。轨道 FX 另有既有阳性记录。 | 已确认窗口可见。两端三组均为 [0,0,0,0]，未观察到 take FX 焦点。轨道 FX 另有既有阳性记录。 | 已核对所列模式。 |
| `windows-audit-evidence-audio-no-minimum` / direct | GetPeaksBitmap<br>峰值与波形，两种采样率，提供及省略最小值 | REAPER 宿主行为 | 省略最小值时两端均未写入像素，提供最小值的对照绘图一致。 | 省略最小值时两端均未写入像素，提供最小值的对照绘图一致。 | 已核对所列模式。 |
| `windows-audit-evidence-audio-no-minimum` / script | GetPeaksBitmap<br>峰值与波形，两种采样率，提供及省略最小值 | REAPER 宿主行为 | 省略最小值时两端均未写入像素，提供最小值的对照绘图一致。 | 省略最小值时两端均未写入像素，提供最小值的对照绘图一致。 | 已核对所列模式。 |
| `windows-audit-params-GetInputChannelName` / direct | GetInputChannelName<br>当前设备未提供输入通道，索引 0 和 1 | REAPER 宿主行为 | SDK 与桥接均返回空值。有输入时的名称见既有 mac-audio-input-channel 用例。 | SDK 与桥接均返回空值。有输入时的名称见既有 mac-audio-input-channel 用例。 | 已核对所列模式。 |
| `windows-audit-params-GetInputChannelName` / script | GetInputChannelName<br>当前设备未提供输入通道，索引 0 和 1 | REAPER 宿主行为 | SDK 与桥接均返回空值。有输入时的名称见既有 mac-audio-input-channel 用例。 | SDK 与桥接均返回空值。有输入时的名称见既有 mac-audio-input-channel 用例。 | 已核对所列模式。 |
| `windows-audit-params-GetFocusedFX2` / direct | GetFocusedFX2<br>关闭、take FX 浮窗及打开 FX 链 | REAPER 宿主行为 | 窗口可见时仍与 SDK 同为 [0,0,0,0]，未观察到 take 焦点。轨道 FX 见既有阳性用例。 | 窗口可见时仍与 SDK 同为 [0,0,0,0]，未观察到 take 焦点。轨道 FX 见既有阳性用例。 | 已核对所列模式。 |
| `windows-audit-params-GetFocusedFX2` / script | GetFocusedFX2<br>关闭、take FX 浮窗及打开 FX 链 | REAPER 宿主行为 | 窗口可见时仍与 SDK 同为 [0,0,0,0]，未观察到 take 焦点。轨道 FX 见既有阳性用例。 | 窗口可见时仍与 SDK 同为 [0,0,0,0]，未观察到 take 焦点。轨道 FX 见既有阳性用例。 | 已核对所列模式。 |
| `windows-audit-sdk-non-subproject-source` / direct | GetSubProjectFromSource<br>普通 WAV 及移除所在媒体项后的源句柄 | REAPER 宿主行为 | 原生与桥接均不返回子工程，删除后旧源返回 INVALID_HANDLE。 | 原生与桥接均不返回子工程，删除后旧源返回 INVALID_HANDLE。 | 已核对所列模式。 |
| `windows-audit-sdk-non-subproject-source` / script | GetSubProjectFromSource<br>普通 WAV 及移除所在媒体项后的源句柄 | REAPER 宿主行为 | 原生与桥接均不返回子工程，删除后旧源返回 INVALID_HANDLE。 | 原生与桥接均不返回子工程，删除后旧源返回 INVALID_HANDLE。 | 已核对所列模式。 |
| `windows-audit-params-GetSetMediaItemTakeInfo` / direct | GetSetMediaItemTakeInfo<br>父轨、媒体项及源身份，数值和文本属性，空 FX 链与添加一个 FX 后写入 I_TAKEFX_NCH=4 | REAPER 宿主行为 | 空链时 SDK 与桥接写入及读回均为 2，加入 FX 后均为 4。借用对象与标量属性读回一致。 | 空链时 SDK 与桥接写入及读回均为 2，加入 FX 后均为 4。借用对象与标量属性读回一致。 | 已核对所列模式。 |
| `windows-audit-params-GetSetMediaItemTakeInfo` / script | GetSetMediaItemTakeInfo<br>父轨、媒体项及源身份，数值和文本属性，空 FX 链与添加一个 FX 后写入 I_TAKEFX_NCH=4 | REAPER 宿主行为 | 空链时 SDK 与桥接写入及读回均为 2，加入 FX 后均为 4。借用对象与标量属性读回一致。 | 空链时 SDK 与桥接写入及读回均为 2，加入 FX 后均为 4。借用对象与标量属性读回一致。 | 已核对所列模式。 |
| `windows-audit-params-GetTakeEnvelopeByName` / direct | GetTakeEnvelopeByName<br>音量、FX 显示名及不存在的名称 | REAPER 宿主行为 | 音量 GUID 一致。FX 显示名和不存在的名称均返回空。 | 音量 GUID 一致。FX 显示名和不存在的名称均返回空。 | 已核对所列模式。 |
| `windows-audit-params-GetTakeEnvelopeByName` / script | GetTakeEnvelopeByName<br>音量、FX 显示名及不存在的名称 | REAPER 宿主行为 | 音量 GUID 一致。FX 显示名和不存在的名称均返回空。 | 音量 GUID 一致。FX 显示名和不存在的名称均返回空。 | 已核对所列模式。 |
| `windows-audit-params-GetTouchedOrFocusedFX` / direct | GetTouchedOrFocusedFX<br>浮动 JSFX 操作前后的最后触碰与焦点模式 | REAPER 宿主行为 | 最后触碰命中。本轮焦点模式两端均未命中。 | 最后触碰命中。本轮焦点模式两端均未命中。 | 已核对所列模式。 |
| `windows-audit-params-GetTouchedOrFocusedFX` / script | GetTouchedOrFocusedFX<br>浮动 JSFX 操作前后的最后触碰与焦点模式 | REAPER 宿主行为 | 最后触碰命中。本轮焦点模式两端均未命中。 | 最后触碰命中。本轮焦点模式两端均未命中。 | 已核对所列模式。 |
| `windows-audit-evidence-hires-extra-slots` / direct | HiresPeaksFromSource<br>s、g、G、r 各自放入第一和第二扩展槽 | REAPER 宿主行为 | 两端均仅在第一槽 g、G 返回 8 点。第二槽及 s、r 均为 0 点。 | 两端均仅在第一槽 g、G 返回 8 点。第二槽及 s、r 均为 0 点。 | 已核对所列模式。 |
| `windows-audit-evidence-hires-extra-slots` / script | HiresPeaksFromSource<br>s、g、G、r 各自放入第一和第二扩展槽 | REAPER 宿主行为 | 两端均仅在第一槽 g、G 返回 8 点。第二槽及 s、r 均为 0 点。 | 两端均仅在第一槽 g、G 返回 8 点。第二槽及 s、r 均为 0 点。 | 已核对所列模式。 |
| `windows-audit-params-kbd_ProcessActionsMenu` / direct | kbd_ProcessActionsMenu<br>动作子菜单的标题、状态与父菜单尺寸 | REAPER 宿主行为 | 处理后菜单标题、状态及尺寸两端一致，未观察到标题变化。 | 处理后菜单标题、状态及尺寸两端一致，未观察到标题变化。 | 已核对所列模式。 |
| `windows-audit-params-kbd_ProcessActionsMenu` / script | kbd_ProcessActionsMenu<br>动作子菜单的标题、状态与父菜单尺寸 | REAPER 宿主行为 | 处理后菜单标题、状态及尺寸两端一致，未观察到标题变化。 | 处理后菜单标题、状态及尺寸两端一致，未观察到标题变化。 | 已核对所列模式。 |
| `windows-audit-params-kbd_reprocessMenu` / direct | kbd_reprocessMenu<br>重新处理菜单后的快捷键文本、状态和尺寸 | REAPER 宿主行为 | SWELL 两端读取的菜单标题均不含快捷键。 | SWELL 两端读取的菜单标题均不含快捷键。 | 已核对所列模式。 |
| `windows-audit-params-kbd_reprocessMenu` / script | kbd_reprocessMenu<br>重新处理菜单后的快捷键文本、状态和尺寸 | REAPER 宿主行为 | SWELL 两端读取的菜单标题均不含快捷键。 | SWELL 两端读取的菜单标题均不含快捷键。 | 已核对所列模式。 |
| `windows-audit-png-pair-resource` / direct | LICE_LoadPNGFromResource<br>资源查找，新建或复用目标 | REAPER 宿主行为、操作系统限制 | 未找到资源。两种目标条件下 C++ 与桥接均返回空，未据此确认存在资源时的解码。 | 未找到资源。两种目标条件下 C++ 与桥接均返回空，未据此确认存在资源时的解码。 | 已核对所列模式。 |
| `windows-audit-png-pair-resource` / script | LICE_LoadPNGFromResource<br>资源查找，新建或复用目标 | REAPER 宿主行为、操作系统限制 | 未找到资源。两种目标条件下 C++ 与桥接均返回空，未据此确认存在资源时的解码。 | 未找到资源。两种目标条件下 C++ 与桥接均返回空，未据此确认存在资源时的解码。 | 已核对所列模式。 |
| `windows-audit-params-Splash_GetWnd` / direct | Splash_GetWnd<br>启动完成后检查启动画面窗口是否存在 | REAPER 宿主行为 | 启动结束后两端均无启动窗口。未验证启动画面可见阶段。 | 启动结束后两端均无启动窗口。未验证启动画面可见阶段。 | 需在启动画面可见时采集。 |
| `windows-audit-params-Splash_GetWnd` / script | Splash_GetWnd<br>启动完成后检查启动画面窗口是否存在 | REAPER 宿主行为 | 启动结束后两端均无启动窗口。未验证启动画面可见阶段。 | 启动结束后两端均无启动窗口。未验证启动画面可见阶段。 | 需在启动画面可见时采集。 |
| `windows-audit-params-TakeFX_GetParamSectionName` / direct | TakeFX_GetParamSectionName<br>JSFX 和 ReaEQ，容量 6、512 的文本及终止符 | REAPER 宿主行为 | 两种插件在 C++ 与桥接均返回空分区名，终止符一致。 | 两种插件在 C++ 与桥接均返回空分区名，终止符一致。 | 需有非空分区输出的插件。 |
| `windows-audit-params-TakeFX_GetParamSectionName` / script | TakeFX_GetParamSectionName<br>JSFX 和 ReaEQ，容量 6、512 的文本及终止符 | REAPER 宿主行为 | 两种插件在 C++ 与桥接均返回空分区名，终止符一致。 | 两种插件在 C++ 与桥接均返回空分区名，终止符一致。 | 需有非空分区输出的插件。 |
| `windows-audit-params-TakeFX_GetParamSectionName-module` / direct | TakeFX_GetParamSectionName<br>已声明 SDK Test Controls 的 CLAP 参数 Audit level，容量 512、6 | REAPER 宿主行为 | CLAP 声明了分区，7.86 的 C++ 直调与桥接均返回空字符串。VST3 缺少能返回非空分区的实例，非空文本尚未实测。 | CLAP 声明了分区，7.86 的 C++ 直调与桥接均返回空字符串。VST3 缺少能返回非空分区的实例，非空文本尚未实测。 | 需有非空分区输出的插件。 |
| `windows-audit-params-TakeFX_GetParamSectionName-module` / script | TakeFX_GetParamSectionName<br>已声明 SDK Test Controls 的 CLAP 参数 Audit level，容量 512、6 | REAPER 宿主行为 | CLAP 声明了分区，7.86 的 C++ 直调与桥接均返回空字符串。VST3 缺少能返回非空分区的实例，非空文本尚未实测。 | CLAP 声明了分区，7.86 的 C++ 直调与桥接均返回空字符串。VST3 缺少能返回非空分区的实例，非空文本尚未实测。 | 需有非空分区输出的插件。 |
| `windows-audit-params-TrackCtl_SetToolTip` / direct | TrackCtl_SetToolTip<br>两处屏幕坐标的工具提示以及空文本撤回，核对 SWELL 窗口 | REAPER 宿主行为 | 两端的提示窗均移动 180×80 像素。SWELL 标题为空，未提供置顶样式。撤回后窗口隐藏。 | 两端的提示窗均移动 180×80 像素。SWELL 标题为空，未提供置顶样式。撤回后窗口隐藏。 | 若需验证文字和置顶样式，需可读取提示文本及层级的窗口观察器。 |
| `windows-audit-params-TrackCtl_SetToolTip` / script | TrackCtl_SetToolTip<br>两处屏幕坐标的工具提示以及空文本撤回，核对 SWELL 窗口 | REAPER 宿主行为 | 两端的提示窗均移动 180×80 像素。SWELL 标题为空，未提供置顶样式。撤回后窗口隐藏。 | 两端的提示窗均移动 180×80 像素。SWELL 标题为空，未提供置顶样式。撤回后窗口隐藏。 | 若需验证文字和置顶样式，需可读取提示文本及层级的窗口观察器。 |
| `windows-audit-params-TrackFX_GetParamSectionName` / direct | TrackFX_GetParamSectionName<br>CLAP 声明分区的参数，普通及输入链，512 和 6 字节缓冲 | REAPER 宿主行为 | 两条链的 CLAP 参数声明分区，C++ 和桥接均返回成功及空串，未取得非空名称。 | 两条链的 CLAP 参数声明分区，C++ 和桥接均返回成功及空串，未取得非空名称。 | 需有非空分区输出的插件。 |
| `windows-audit-params-TrackFX_GetParamSectionName` / script | TrackFX_GetParamSectionName<br>CLAP 声明分区的参数，普通及输入链，512 和 6 字节缓冲 | REAPER 宿主行为 | 两条链的 CLAP 参数声明分区，C++ 和桥接均返回成功及空串，未取得非空名称。 | 两条链的 CLAP 参数声明分区，C++ 和桥接均返回成功及空串，未取得非空名称。 | 需有非空分区输出的插件。 |

## 待补条件（13 条）

| 用例 / 路径 | 接口与参数 | 限制来源 | 已确认结果 | 宿主效果 | 范围或后续条件 |
| --- | --- | --- | --- | --- | --- |
| `joystick-physical` / direct | joystick_create, joystick_destroy, joystick_enum, joystick_getaxis, joystick_getbuttonmask, joystick_getinfo, joystick_getpov, joystick_update<br>设备 GUID、轴和 POV 索引、按键掩码、销毁 | 缺少验收条件 | 缺可操作的实体手柄，虚拟轴变化不能覆盖所有输入。 | 设备条件不足 | 用实体手柄采集轴、按键、方向帽的变化及释放结果。 |
| `joystick-physical` / script | joystick_create, joystick_destroy, joystick_enum, joystick_getaxis, joystick_getbuttonmask, joystick_getinfo, joystick_getpov, joystick_update<br>设备 GUID、轴和 POV 索引、按键掩码、销毁 | 缺少验收条件 | 缺可操作的实体手柄，虚拟轴变化不能覆盖所有输入。 | 设备条件不足 | 用实体手柄采集轴、按键、方向帽的变化及释放结果。 |
| `joystick-pov-invalid-index` / direct | joystick_getpov<br>index=-1 或达到 POV 个数，检查 655.35 | 缺少验收条件 | 缺可打开和采样的手柄。 | 设备条件不足 | 用有效设备句柄验证越界哨兵值。 |
| `joystick-pov-invalid-index` / script | joystick_getpov<br>index=-1 或达到 POV 个数，检查 655.35 | 缺少验收条件 | 缺可打开和采样的手柄。 | 设备条件不足 | 用有效设备句柄验证越界哨兵值。 |
| `mac-ds4-bluetooth` / direct | joystick_create<br>DualShock 蓝牙设备的 GUID | 缺少验收条件 | 缺已配对、可采样的设备。 | 设备条件不足 | 在宿主可枚举时打开设备并验证真实输入。 |
| `mac-joystick-presence` / direct | joystick_enum / joystick_create<br>首个 GUID、打开和采样 | 缺少验收条件 | 未取得可操作的设备。 | 设备条件不足 | 连接设备后比对枚举与打开结果。 |
| `mac-joystick-presence` / script | joystick_enum / joystick_create<br>首个 GUID、打开和采样 | 缺少验收条件 | 未取得可操作的设备。 | 设备条件不足 | 连接设备后比对枚举与打开结果。 |
| `macos-joystick-parameter-reference` / direct | joystick_create, joystick_destroy, joystick_enum, joystick_getaxis, joystick_getbuttonmask, joystick_getinfo, joystick_getpov, joystick_update<br>GUID、输出计数、有效索引、掩码及释放 | REAPER 宿主行为、缺少验收条件 | 子项对齐。枚举索引 0 均返回 null。没有设备可核对后续采样及释放。 | 设备条件不足<br>原生与桥接均无设备可供后续读回。 | 使用同一设备快照，逐参数对照。 需补齐该场景的同条件双端记录。 |
| `macos-joystick-parameter-reference` / script | joystick_create, joystick_destroy, joystick_enum, joystick_getaxis, joystick_getbuttonmask, joystick_getinfo, joystick_getpov, joystick_update<br>GUID、输出计数、有效索引、掩码及释放 | REAPER 宿主行为、缺少验收条件 | 子项对齐。枚举索引 0 均返回 null。没有设备可核对后续采样及释放。 | 设备条件不足<br>原生与桥接均无设备可供后续读回。 | 使用同一设备快照，逐参数对照。 需补齐该场景的同条件双端记录。 |
| `windows-audit-evidence-background-disjoint` / direct | WDL_VirtualWnd_ScaledBlitBG<br>整图与裁剪区不相交，检查像素和 bool | SDK 公开约定不足、REAPER 宿主行为 | 整图不相交裁剪已核对像素。另用同一位图夹测桥接前后的 C++ 返回低字节，共 96 组，未确认 bool。 | 整图相同裁剪下返回低字节随位图实例变化，分离裁剪观测到 0、32、64，空裁剪观测到 96、128。无外边带的零面积裁剪由桥接提前返回 false。<br>macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 | 需宿主提供稳定的布尔返回约定。本机无法运行 x86_64 对照，不从像素或非规范字节推断成功。 |
| `windows-audit-evidence-background-disjoint` / script | WDL_VirtualWnd_ScaledBlitBG<br>整图与裁剪区不相交，检查像素和 bool | SDK 公开约定不足、REAPER 宿主行为 | 整图不相交裁剪已核对像素。另用同一位图夹测桥接前后的 C++ 返回低字节，共 96 组，未确认 bool。 | 整图相同裁剪下返回低字节随位图实例变化，分离裁剪观测到 0、64、96、224，空裁剪观测到 64、192、224。无外边带的零面积裁剪由桥接提前返回 false。<br>macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 | 需宿主提供稳定的布尔返回约定。本机无法运行 x86_64 对照，不从像素或非规范字节推断成功。 |
| `windows-audit-evidence-background-sliced-disjoint` / direct | WDL_VirtualWnd_ScaledBlitBG<br>分块背景与裁剪区不相交，检查像素和 bool | SDK 公开约定不足、REAPER 宿主行为 | 分块不相交裁剪已核对像素。另用同一位图夹测桥接前后的 C++ 返回低字节，共 128 组，未确认 bool。 | 分块裁剪宽或高为 0 时，返回低字节随横坐标从 1 变至 8。无外边带的零面积裁剪由桥接提前返回 false。<br>macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 | 需宿主提供稳定的布尔返回约定。本机无法运行 x86_64 对照，不从像素或非规范字节推断成功。 |
| `windows-audit-evidence-background-sliced-disjoint` / script | WDL_VirtualWnd_ScaledBlitBG<br>分块背景与裁剪区不相交，检查像素和 bool | SDK 公开约定不足、REAPER 宿主行为 | 分块不相交裁剪已核对像素。另用同一位图夹测桥接前后的 C++ 返回低字节，共 128 组，未确认 bool。 | 分块裁剪宽或高为 0 时，返回低字节随横坐标从 1 变至 8。无外边带的零面积裁剪由桥接提前返回 false。<br>macOS arm64 直调返回字节并非稳定的 0 或 1。SDK 声明 bool，WDL 参考实现声明 void。 | 需宿主提供稳定的布尔返回约定。本机无法运行 x86_64 对照，不从像素或非规范字节推断成功。 |

## 仅原生对照（16 条）

| 用例 / 路径 | 接口与参数 | 限制来源 | 已确认结果 | 宿主效果 | 范围或后续条件 |
| --- | --- | --- | --- | --- | --- |
| `source-midi-editor-drag-native-trace` / direct | REAPER MIDI 编辑器<br>原生拖动的试听调用追踪 | 缺少验收条件 | 缺本平台拖动和路由跟踪。 | 仅原生观察 | 移植事件探针并观察是否经过 SHOWMIDIPREVIEW。 |
| `source-midi-editor-drag-render-trace` / direct | REAPER MIDI 编辑器<br>拖动时跟踪音频渲染和事件 | 缺少验收条件 | 缺本平台渲染跟踪。 | 仅原生观察 | 同步记录解码、MIDI 和轨道音频。 |
| `source-midi-editor-drag-stock` / direct | REAPER MIDI 编辑器<br>未包装源的真实音符拖动 | 缺少验收条件 | 未获得本平台原生阳性对照。 | 仅原生观察 | 先建立可发声的宿主拖动基线。 |
| `source-midi-editor-insert-route` / direct | REAPER MIDI 编辑器<br>在网格插入音符，追踪宿主试听路径 | 缺少验收条件 | 缺本平台插入操作的事件探针。 | 仅原生观察 | 跟踪宿主是否使用公开试听操作。 |
| `windows-audit-theme-tail-map-native` / cpp_direct | GetColorThemeStruct<br>EnumThemeColors 的颜色键逐一变色，按结构及 SDK 索引定位，再还原。 | SDK 公开约定不足 | 351 个键读回原值，恢复失败 0。后段 136 个位置可唯一核对。 | 351 个键读回原值，恢复失败 0。后段 136 个位置可唯一核对。 | 按公开成员声明或可独立验证的字段映射，确认余下位置的宽度、类型与有效期。SDK 按索引返回整数不能证明其为颜色。 |
| `windows-audit-theme-layout-native` / cpp_direct | GetColorThemeStruct<br>结构长度、前两个字体地址、旧版颜色索引 | SDK 公开约定不足 | 前两个字体地址匹配，字体宽度为 60 字节。229 个非字体索引逐一核对。 | 前两个字体地址匹配，字体宽度为 60 字节。229 个非字体索引逐一核对。 | 按公开成员声明或可独立验证的字段映射，确认余下位置的宽度、类型与有效期。SDK 按索引返回整数不能证明其为颜色。 |
| `windows-audit-pitch-channel-limits-native` / cpp_direct | ReaperGetPitchShiftAPI<br>48 kHz，2 声道。默认及 8 个模式，GET_CHAN_LIMIT，三个指针为 null。 | SDK 公开约定不足、REAPER 宿主行为 | 9 个模式均返回 0，没有提供明确声道上限。 | 9 个模式均返回 0，没有提供明确声道上限。 | 查询 0 不能说明支持任意声道数。超过 64 声道及非空 Extended 第三参数仍须算法方给出范围和载荷定义。 |
| `windows-audit-window-message-native` / cpp_direct | plugin_register<br>hwnd_info 三参数回调，文本框查询、键盘翻译、注销。 | REAPER 宿主行为、缺少验收条件 | 两次空消息可改变文本框判定。未收到目标非空消息，注销后回调数为 0。 | 两次空消息可改变文本框判定。未收到目标非空消息，注销后回调数为 0。 | 需实际分发时收到可观察的非空 MSG，核对字段和回调内的有效期。其他注册键按各自载荷约定处理。 |
| `windows-audit-borrowed-peaks-direct-depth-21-caf` / cpp_direct | PCM_Source_BuildPeaks<br>CAF，21 层 SECTION | 缺少验收条件 | C++ 冷构建读回 8 点。CAF 由 WAVE 解码，不能证明其他解码器支持该深度。 | C++ 冷构建读回 8 点。CAF 由 WAVE 解码，不能证明其他解码器支持该深度。 | 仅作为原生基线，不重复计入桥接通过。 |
| `windows-audit-borrowed-peaks-direct-depth-22-caf` / cpp_direct | PCM_Source_BuildPeaks<br>CAF，22 层 SECTION | 缺少验收条件 | C++ 冷构建读回 8 点。CAF 由 WAVE 解码，不能证明其他解码器支持该深度。 | C++ 冷构建读回 8 点。CAF 由 WAVE 解码，不能证明其他解码器支持该深度。 | 仅作为原生基线，不重复计入桥接通过。 |
| `windows-audit-track-preview-direct-depth-23` / cpp_direct | PlayTrackPreview2Ex<br>CAF 由 WAVE 解码，23 层 SECTION，位置 0.125 秒，循环预览，删除原媒体项 | 缺少验收条件 | C++ 启动约 2039 ms，移除原项后位置从 0.0243 变为 0.2023 秒，电平非零。停止释放约 659 ms，随后静音。 | C++ 启动约 2039 ms，移除原项后位置从 0.0243 变为 0.2023 秒，电平非零。停止释放约 659 ms，随后静音。 | 仅作为原生基线，不重复计入桥接通过。 |
| `windows-audit-track-preview-direct-depth-23-opus` / cpp_direct | PlayTrackPreview2Ex<br>OPUS，23 层 SECTION，循环预览，位置 0.125 秒 | 缺少验收条件 | C++ 启动约 1859 ms，删除原项后位置从 0.03500 变为 0.01033 秒，仍有输出。停止释放约 478 ms，随后静音。 | C++ 启动约 1859 ms，删除原项后位置从 0.03500 变为 0.01033 秒，仍有输出。停止释放约 478 ms，随后静音。 | 仅作为原生基线，不重复计入桥接通过。 |
| `windows-audit-track-preview-direct-depth-23-wv` / cpp_direct | PlayTrackPreview2Ex<br>WAVPACK，23 层 SECTION，循环预览，位置 0.125 秒 | 缺少验收条件 | C++ 启动约 1799 ms，删除原项后位置从 0.04567 变为 0.02100 秒，仍有输出。停止释放约 479 ms，随后静音。 | C++ 启动约 1799 ms，删除原项后位置从 0.04567 变为 0.02100 秒，仍有输出。停止释放约 479 ms，随后静音。 | 仅作为原生基线，不重复计入桥接通过。 |
| `windows-audit-bound-vorbis-1-64-block-native` / cpp_direct | PCM_Sink_CreateEx<br>Vorbis，1 Hz，64 声道，WriteDoubles 单次写入 256 帧 | 缺少验收条件 | C++ 重开读回 256 帧，样本摘要 617829864，峰值文件 49194 字节。 | C++ 重开读回 256 帧，样本摘要 617829864，峰值文件 49194 字节。 | 仅作为原生基线，不重复计入桥接通过。 |
| `windows-audit-bound-vorbis-1-128-block-native` / cpp_direct | PCM_Sink_CreateEx<br>Vorbis，1 Hz，128 声道，WriteDoubles 单次写入 256 帧 | 缺少验收条件 | C++ 重开读回 256 帧，样本摘要 3177842845，峰值文件 98346 字节。 | C++ 重开读回 256 帧，样本摘要 3177842845，峰值文件 98346 字节。 | 仅作为原生基线，不重复计入桥接通过。 |
| `windows-audit-bound-vorbis-1-255-block-native` / cpp_direct | PCM_Sink_CreateEx<br>Vorbis，1 Hz，255 声道，WriteDoubles 单次写入 256 帧 | 缺少验收条件 | C++ 重开读回 256 帧，样本摘要 252823901，峰值文件 98346 字节。 | C++ 重开读回 256 帧，样本摘要 252823901，峰值文件 98346 字节。 | 仅作为原生基线，不重复计入桥接通过。 |
