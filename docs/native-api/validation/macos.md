# macOS Native SDK 验收

[维护说明](README.md) · [验收数据](macos.json) · [三平台对照](comparison.md)

ReaWebAPI 0.3.10.14 · REAPER 7.86/macOS-arm64 · SDK `61cc0d4ada1e`

| SDK API | 已对齐 | 未对齐 | 待证 | 声明参数 |
| ---: | ---: | ---: | ---: | ---: |
| 879 | 62 | 21 | 796 | 2554 |


## 证据范围

样本数独立于整项结论。Excel「待证分支」按形参和无参接口的返回或效果列出补核目标。

| 统计范围 | 数量 |
| --- | ---: |
| 专项用例及历史尝试 | 1199 |
| 其中仅供追溯 | 0 |
| 按名称与路径去重 | 1199 |
| 宿主效果记录 | 107 |
| 有输入或输出样本的形参 | 2541 |
| 未定位样本的形参 | 13 |
| 有取值摘录的形参 | 2516 |
| 待证 API 的关联形参 | 2464 |
| 仅核返回与效果的待证 API | 16 |

## 未对齐项的处理性质

按每个 API 的首要任务计数。次要任务保留在未结模式和 Excel「处理清单」。

| 处理性质 | API 数 | 接口 |
| --- | ---: | --- |
| 桥接待修 | 0 | — |
| 边界待核 | 8 | `LICE_ScaledBlit`、`LICE_ThickFLine`、`PCM_Sink_CreateEx`、`PCM_Source_BuildPeaks`、`PlayTrackPreview2Ex`、`projectconfig_var_addr`、`SendLocalOscMessage`、`WDL_VirtualWnd_ScaledBlitBG` |
| 待外部契约 | 9 | `get_config_var`、`GetColorThemeStruct`、`GetIconThemePointer`、`GetIconThemePointerForDPI`、`GetIconThemeStruct`、`plugin_getapi`、`plugin_register`、`ReaperGetPitchShiftAPI`、`screenset_register` |
| 平台适配 | 2 | `GetColorTheme`、`LICE__SetFromHFont` |
| 保留保护 | 2 | `GetMediaItemTake_Source`、`realloc_cmd_register_buf` |
| 待补条件 | 0 | — |

未对齐 API 中，SDK 公开约定不足 11 项，REAPER 宿主行为 4 项，两者均涉及 1 项，涉及任一来源 14 项。来源可涉及已对齐的子项，不等同于外部缺陷或首要任务。

## 限制来源

有 C++ 直调一致记录的 API 共 42 项。桥接对齐只覆盖列出的调用范围。各来源按 API 去重，同一 API 可涉及多类来源。

| 限制来源 | 涉及 API | 判定依据 |
| --- | ---: | --- |
| ReaWebAPI 桥接限制 | 21 | 桥接预检、类型适配、对象或生命周期规则明确限制了部分模式。 |
| SDK 公开约定不足 | 11 | 公开声明未给出所需布局、签名、有效期或一致的返回约定。 |
| REAPER 宿主行为 | 11 | 记录原生实测结果，包括空值、未写入和无可见效果。不能据此推断宿主缺陷。 |
| 操作系统限制 | 3 | 仅限记录中的平台接口、文件语义或设备环境。 |
| 缺少验收条件 | 14 | 缺可用设备、工程场景、同条件双端记录或可观察的效果。 |
| 尚待确认 | 797 | 参数、模式或差异归因的证据不足。 |

## SDK、平台和宿主记录

下列记录用于确认约定和环境。单独出现时不计入桥接待修。

| API | 来源 | 处理性质 | 范围 | 依据 |
| --- | --- | --- | --- | --- |
| `MIDIEditor_GetActive` | REAPER 宿主行为 | 仅原生对照 | SWELL SetActiveWindow | C++ 4 次均未切换，挂接保持。 |
| `MIDIEditor_GetActive` | REAPER 宿主行为 | 仅原生对照 | REAPER 原生打开动作 | 4 次均保留窗口、选区和挂接，但未激活。 |
| `SetTempoTimeSigMarker` | REAPER 宿主行为 | 待补条件 | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex | REX2 素材在该平台被识别为零长度 WAVE，无法比较切片跟速。 |
| `get_config_var` | SDK 公开约定不足 | 待外部契约 | g_config_project 等未核实布局的字段 | 待确认 g_config_project 的实际类型、长度和借用期。非空地址不能按工程指针读取。 |
| `GetColorThemeStruct` | SDK 公开约定不足 | 待外部契约 | 结构字段、字体和按索引读取 | 需要当前平台的字段偏移、宽度及字体布局。结构总长不能证明成员类型。 |
| `GetIconThemePointer` | SDK 公开约定不足 | 待外部契约 | 未公开的图标条目及结构字段 | 未知资源缺少非空对象类型、复制时机和失效约定。 |
| `GetIconThemePointerForDPI` | SDK 公开约定不足 | 待外部契约 | 未公开的图标条目及结构字段 | 未知条目需要明确对象类型和借用期。空条目不代表已验证非空对象。 |
| `GetIconThemeStruct` | SDK 公开约定不足 | 待外部契约 | 未公开的图标条目及结构字段 | 待取得图标结构成员布局和嵌套指针有效期。 |
| `plugin_getapi` | SDK 公开约定不足 | 待外部契约 | 独立扩展的未声明 ABI | 独立导出需由提供者声明 ABI、线程、返回值归属和注销时机。 |
| `plugin_register` | SDK 公开约定不足 | 待外部契约 | hwnd_info 三参数及其他未适配的注册载荷 | 需要按键明确参数签名、回调线程和注销契约，含 hwnd_info 三参数模式。 |
| `projectconfig_var_addr` | SDK 公开约定不足 | 待外部契约 | 未知偏移和受限标志写入 | 未知偏移需明确字段类型、宽度和有效期。 |
| `ReaperGetPitchShiftAPI` | SDK 公开约定不足 | 待外部契约 | 返回对象 set_nch 与 Extended | 超过 64 声道需取得算法声道范围，Extended 非空第三参数需声明类型、容量和用途。 |
| `screenset_register` | SDK 公开约定不足 | 待外部契约 | 旧式 void* 回调 | 旧 void* 回调缺少独立的参数和有效期约定。已声明类型的新版入口另计。 |
| `WDL_VirtualWnd_ScaledBlitBG` | SDK 公开约定不足 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | 像素一致，ARM64 直调返回非规范布尔字节。SDK 声明 bool，WDL 实现为 void。 |
| `WDL_VirtualWnd_ScaledBlitBG` | SDK 公开约定不足 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | 像素一致，ARM64 直调返回非规范布尔字节。SDK 声明 bool，WDL 实现为 void。 |
| `WDL_VirtualWnd_ScaledBlitBG` | SDK 公开约定不足 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | 像素一致，ARM64 直调返回非规范布尔字节。SDK 声明 bool，WDL 实现为 void。 |
| `WDL_VirtualWnd_ScaledBlitBG` | SDK 公开约定不足 | 待外部契约 | WDL_VirtualWnd_ScaledBlitBG | 像素一致，ARM64 直调返回非规范布尔字节。SDK 声明 bool，WDL 实现为 void。 |
| `GetColorTheme` | 操作系统限制 | 平台适配 | 负索引返回字体 | 字体查询依赖 Windows LOGFONT，需核对本平台负索引的字体表示及默认值。 |
| `LICE__SetFromHFont` | 操作系统限制 | 平台适配 | 非空的已发布字体与所有权移交 | 本平台需确认 SWELL 字体表示及所有权移交，不能沿用 Windows 句柄规则。 |
| `Main_SaveProjectEx` | 操作系统限制 | 待补条件 | Main_SaveProjectEx | 外部进程持有共享锁并禁止目录删除，原件保留 1 份，副本逐字节相等，重开后两处引用均正确。拒删来自目录权限，未证明仅凭文件占用即可阻止 unlink。 |

## 桥接对齐的宿主观察

完整对照范围及原始记录见 Excel 的「对照与限制」和「实测证据」。

| API | 限制来源 | 同条件 C++ 对照 | 记录 |
| --- | --- | --- | --- |
| `DockWindowRefreshForHWND` | REAPER 宿主行为 | 已停靠的自身窗口。空闲、桥接和 C++ 的视图失效与 Metal 绘制次数均为 0。 | 对照 5749、5750<br>dock-own-window-refresh-effect |
| `GetInputActivityLevel` | REAPER 宿主行为、缺少验收条件 | 选择器 0、1024，双通道静音读数均为 −150。 | 对照 4560、4561<br>audio-input-activity |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 文件及内存独立源指定主源时均返回 0，状态、关闭后状态均为 0。 | 对照 5660<br>midi-source-independent-file |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 文件及内存独立源传 null 主源均返回 0，状态、关闭后状态均为 0。 | 对照 5662<br>midi-source-independent-implicit |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 文件及内存独立源传主窗口及两个 null 均返回 0，未打开编辑器。 | 对照 5664<br>midi-source-independent-openeditor |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 保存重开后 what=2 返回 1。C++ 未写入 clef2，桥接以 null 表示未写入。 | 对照 5748<br>midi-source-lower-clef-reopened |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 文件源音高 65、69 的列表与停止，不含实键匹配。 | 对照 5691、5712、5590<br>source-midi-audition-file |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 次级源状态 2。音高 69 列表及空列表停止均返回 0，均无轨道输出。 | 对照 5691、5712、5590<br>source-midi-audition-secondary |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 主源音高 53，三组列表返回 1，均无 MIDI 或音频。原生琴键另有输出。 | 对照 5690、5710<br>source-midi-editor-audition |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 仅主源音高 53 的普通列表，不含音高 55 再起音。 | 对照 5690、5710<br>source-midi-editor-matched-audition |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 主源音高 53，起音、松开、组合列表均返回 1，关闭后编辑器状态均为 0。 | 对照 5690、5710<br>source-midi-editor-show-direct |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 仅受控块 latency 实参和事件，不含实时替换录制。 | 对照 5520、5747<br>source-midi-live-latency、source-midi-record-replacement |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 底层 -2、-1 两块直写返回 0，文件未变。不含托管会话。 | 对照 5666、5692<br>source-midi-staged-file |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 仅工程和文件源位置指针与 null 停止，两端均返回 0。 | 对照 5512、5722<br>source-midi-tempo-explicit-notify |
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
| `HiresPeaksFromSource` | REAPER 宿主行为 | 16 点波形，输出模式 1。频谱点数为 0，原生未写频谱字，桥接读回 0 字节。 | hires-spectral-parity |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 40 及 48000 两档的高分辨率频谱为 0，缓存频谱为 16，未改变绘图像素。 | peak-waveform-bitmap |
| `joystick_enum` | REAPER 宿主行为、缺少验收条件 | 无设备时 joystick_enum(0) 两端均返回 null。 | 对照 033、034、3902、3903<br>joystick-availability |
| `joystick_enum` | REAPER 宿主行为 | 仅 joystick_enum(0)，同一无设备条件均为空。 | 对照 3902、3903<br>macos-joystick-parameter-reference |
| `LICE_ScaledBlit` | REAPER 宿主行为 | mode 低字节 6–239，缩放及带源 Alpha 的整数路径。234 个操作值共 468 次绘制，6×236 软件位图含边框的摘要与 C++ 同为 2444747141，改写 0 像素。 | probe-scaled-blit-reserved<br>windows-audit-scaled-blit-reserved |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 83.125 与 0 BPM 均与 C++ 状态和实参一致。副本收到 0，启停均返回 1。解码 118 块，无新增 MIDI 事件，原 take 保持。仅确认传参与启停。 | source-midi-preview-zero |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 已测不相交裁剪的布尔读回值和像素数与 C++ 一致，仅限该构建。 | windows-audit-evidence-background-wide-disjoint |

## 未对齐的参数和模式

| API | 参数或模式 | 处理性质 | 限制来源 | 依据与边界 | 后续验收 |
| --- | --- | --- | --- | --- | --- |
| `get_config_var` | g_config_project 等未核实布局的字段<br>`name, szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 桥接只复制布局已核实的非空字段。SDK 空指针单独按空值处理。 | 获得类型、宽度和有效期后核对原指针及副本。 |
| `GetColorTheme` | 负索引返回字体<br>`idx` | 平台适配 | ReaWebAPI 桥接限制、操作系统限制 | 非 Windows 路径不能复制 LOGFONT。普通颜色索引单独验收。 | 核对本平台负索引、默认值及有效字体布局。 |
| `GetColorThemeStruct` | 结构字段、字体和按索引读取<br>`szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 非 Windows 路径提供可枚举颜色与长度，不提供 Windows 字段布局。 | 取得本平台布局后对照结构大小、字段类型与字体所有权。 |
| `GetIconThemePointer` | 未公开的图标条目及结构字段<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 当前只适配已识别的图标、位图和元数据。空返回无法确认非空对象类型。 | 获取非空条目的类型及借用期，对照复制、换主题和释放。 |
| `GetIconThemePointerForDPI` | 未公开的图标条目及结构字段<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 当前只适配已识别的图标、位图和元数据。空返回无法确认非空对象类型。 | 获取非空条目的类型及借用期，对照复制、换主题和释放。 |
| `GetIconThemeStruct` | 未公开的图标条目及结构字段<br>`szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 当前只适配已识别的图标、位图和元数据。空返回无法确认非空对象类型。 | 获取非空条目的类型及借用期，对照复制、换主题和释放。 |
| `GetMediaItemTake_Source` | 返回源的 BeginMidiWrite / 外部 MIDI | 保留保护 | ReaWebAPI 桥接限制 | 取得 take 源与调用托管方法分开判断。未转换的文件源不能直接进入写入会话。 | 用可写独立文件验证多块提交及失败回滚。可先显式转换为工程内源。 |
| `LICE__SetFromHFont` | 非空的已发布字体与所有权移交<br>`hfont, flags` | 平台适配 | ReaWebAPI 桥接限制、操作系统限制 | 非 Windows 路径不接受发布的原生字体借用或转移。 | 核对 SWELL 字体表示、预计算标志、释放时机和绘制效果。 |
| `LICE_ScaledBlit` | 定点步幅、混合操作与增益<br>`srcx, srcy, srcw, srch, dstw, dsth, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 桥接在可见绘制前校验采样游标、混合算术及存储。 | 用同尺寸位图对照边界输入的像素与裁剪。 |
| `LICE_ThickFLine` | 极远端点、超宽笔画与抗锯齿增益<br>`dest, x1, y1, x2, y2, wid, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 绘制前有整数转换、混合和工作量限制。 | 对照陡斜线、缩放位图和裁剪后开销。 |
| `PCM_Sink_CreateEx` | 编码器配置与声道、采样率组合<br>`cfg, cfg_sz, nch, srate` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 按编码器配置、声道和字节率预检。不同平台的编码器不能互证。 | 用完整配置对照创建、写入、关闭与解码。 |
| `PCM_Source_BuildPeaks` | 借用源的独立解码及 SECTION 深度<br>`src` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 独立复制借用源的 SECTION 链最多 20 层，VIDEO 解码另有限制。 | 对照更深链及嵌套视频的复制、取消和释放。 |
| `PlayTrackPreview2Ex` | 借用源与嵌套预览<br>`preview` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 借用源复制最多支持 22 层 SECTION，含画面源需单独验证。 | 分开核对复制、起播、停止和释放。 |
| `PlayTrackPreview2Ex` | measure_align 大于 131072.5<br>`measure_align` | 边界待核 | ReaWebAPI 桥接限制 | 桥接在进入宿主前校验对齐值。 | 比较相同工程条件下起音和实际播放位置。 |
| `plugin_getapi` | 独立扩展的未声明 ABI<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 独立地址调用要求已发布的签名和提供者。 | 核对调用约定、线程和注销后的对象寿命。 |
| `plugin_register` | hwnd_info 三参数及其他未适配的注册载荷<br>`name, infostruct` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 当前窗口信息提供者只绑定双参数回调。 | 逐键核对参数、回调线程和注销后的生命周期。 |
| `projectconfig_var_addr` | 未知偏移和受限标志写入<br>`proj, idx` | 边界待核、待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 只允许有布局依据的字段，部分写入要求当前工程。 | 核对偏移、类型、后台工程和保存重开。 |
| `realloc_cmd_register_buf` | 跨文档的全局注册栈<br>`ptr, ptr_size` | 保留保护 | ReaWebAPI 桥接限制 | 托管注册与清理按文档隔离。 | 核对外部注册顺序并保证清理不误删其他文档的条目。 |
| `ReaperGetPitchShiftAPI` | 返回对象 set_nch 与 Extended | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 通道数限制为 1–64，扩展只接收已声明的载荷。 | 先确认算法的声道上限及第三参数契约。 |
| `screenset_register` | 旧式 void* 回调<br>`callbackFunc, param` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 托管状态和已发布回调使用新版 ABI。 | 取得旧回调约定并核对加载、保存及反注册。 |
| `SendLocalOscMessage` | 深层原始 bundle 和托管非即时标签<br>`msg, msglen` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 原始包最多 64 层，托管展开只接受即时标签。 | 独立验证深度、时间调度与接收顺序。 |
| `WDL_VirtualWnd_ScaledBlitBG` | 背景裁剪、增益及定点混合<br>`destx, desty, destw, desth, clipx, clipy, clipw, cliph, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 桥接预检矩形和混合运算。像素一致性与布尔返回分开判断。 | 对照裁剪边缘、透明分片、增益和原始布尔返回。 |

## 待证索引

按未结范围分组，具体参数见验收数据和 Excel 的「未结模式」。

- 输出与回写、对象归属与有效期（39） `__mergesort`、`CalculatePeaks`、`CalculatePeaksFloatSrcPtr`、`CountProjectMarkers`、`DuplicateCustomizableMenu`、`Envelope_Evaluate`、`GetAudioAccessorHash`、`GetAudioAccessorSamples`、`GetMediaItemTake_Peaks`、`GetMediaSourceLength`、`GetPlayLoopCnt`、`GetProjectTimeSignature2`、`GetTempoMatchPlayRate`、`GetTrackMIDINoteRange`、`GetTrackUIMute`、`GetTrackUIVolPan`、`guidToString`、`HiresPeaksFromSource`、`kbd_formatKeyName`、`kbd_getCommandName`、`MIDI_CountEvts`、`PCM_Source_GetPeaks`、`PCM_Source_GetSectionInfo`、`PlayTrackPreview2`、`TakeFX_GetIOSize`、`TakeFX_GetParam`、`TakeFX_GetParameterStepSizes`、`TakeFX_GetParamEx`、`TakeFX_GetPinMappings`、`TakeFX_GetPresetIndex`、`TimeMap_curFrameRate`、`TimeMap_GetMeasureInfo`、`TimeMap_GetTimeSigAtTime`、`TrackFX_GetIOSize`、`TrackFX_GetParam`、`TrackFX_GetParameterStepSizes`、`TrackFX_GetParamEx`、`TrackFX_GetPinMappings`、`TrackFX_GetPresetIndex`
- 布尔分支（17） `AddCustomizableMenu`、`AddRemoveReaScript`、`CSurf_FlushUndo`、`CSurf_NumTracks`、`DeleteExtState`、`DockWindowAdd`、`DockWindowAddEx`、`Help_Set`、`IsMediaExtension`、`Master_NormalizePlayRate`、`Master_NormalizeTempo`、`MIDIEditor_LastFocused_OnCommand`、`MoveEditCursor`、`PCM_Source_CreateFromFileEx`、`SetExtState`、`ThemeLayout_SetParameter`、`TrackCtl_SetToolTip`
- 对象归属与有效期（201） `AddMediaItemToTrack`、`AddTakeToMediaItem`、`AnyTrackSolo`、`AudioAccessorStateChanged`、`AudioAccessorUpdate`、`AudioAccessorValidateState`、`CalcMediaSrcLoudness`、`CalculateNormalization`、`CountActionShortcuts`、`CountAutomationItems`、`CountEnvelopePoints`、`CountMediaItems`、`CountSelectedMediaItems`、`CountSelectedTracks`、`CountTakeEnvelopes`、`CountTakes`、`CountTCPFXParms`、`CountTempoTimeSigMarkers`、`CountTrackEnvelopes`、`CountTrackMediaItems`、`CreateLocalOscHandler`、`CreateTakeAudioAccessor`、`CreateTrackAudioAccessor`、`CSurf_GetTouchState`、`CSurf_OnFXChange`、`CSurf_OnInputMonitorChange`、`CSurf_OnMuteChange`、`CSurf_OnRecArmChange`、`CSurf_OnSelectedChange`、`CSurf_OnSoloChange`、`CSurf_OnTrackSelection`、`DeleteEnvelopePointRange`、`DeleteTrack`、`DeleteTrackMediaItem`、`DestroyLocalOscHandler`、`Envelope_SortPoints`、`FindTempoTimeSigMarker`、`GetActiveTake`、`GetAllProjectPlayStates`、`GetAudioAccessorEndTime`、`GetAudioAccessorStartTime`、`GetCursorPositionEx`、`GetDisplayedMediaItemColor`、`GetDisplayedMediaItemColor2`、`GetEnvelopePointByTime`、`GetEnvelopeScalingMode`、`GetEnvelopeUIState`、`GetMasterTrack`、`GetMediaItemNumTakes`、`GetMediaItemTake`、`GetMediaItemTake_Item`、`GetMediaItemTake_Track`、`GetMediaItemTakeByGUID`、`GetMediaSourceNumChannels`、`GetMediaSourceParent`、`GetMediaSourceSampleRate`、`GetNumRegionsOrMarkers`、`GetNumTakeMarkers`、`GetParentTrack`、`GetPeaksBitmap`、`GetPlayPosition2Ex`、`GetPlayPositionEx`、`GetPlayStateEx`、`GetProjectLength`、`GetProjectStateChangeCount`、`GetRegionOrMarkerInfo_Value`、`GetSelectedEnvelope`、`GetSelectedMediaItem`、`GetSelectedTrackEnvelope`、`GetSetObjectState`、`GetSetRepeatEx`、`GetSubProjectFromSource`、`GetTakeEnvelopeByName`、`GetTakeName`、`GetTakeNumStretchMarkers`、`GetToggleCommandState2`、`GetToggleCommandStateThroughHooks`、`GetTrackAutomationMode`、`GetTrackColor`、`GetTrackDepth`、`GetTrackEnvelopeByChunkName`、`GetTrackEnvelopeByName`、`GetTrackGUID`、`GetTrackMIDINoteNameEx`、`GetTrackNumMediaItems`、`GetTrackNumSends`、`HasTrackMIDIProgramsEx`、`InsertAutomationItem`、`IsItemTakeActiveForPlayback`、`IsMediaItemSelected`、`IsProjectDirty`、`IsTrackSelected`、`joystick_create`、`joystick_getaxis`、`joystick_getbuttonmask`、`joystick_getpov`、`joystick_update`、`kbd_getTextFromCmd`、`kbd_ProcessActionsMenu`、`kbd_reprocessMenu`、`LICE__GetBits`、`LICE__GetDC`、`LICE__GetHeight`、`LICE__GetRowSpan`、`LICE__GetWidth`、`LICE__IsFlipped`、`LICE__resize`、`LICE__SetBkColor`、`LICE__SetTextColor`、`LICE_Clear`、`LICE_Copy`、`Loop_OnArrow`、`MarkProjectDirty`、`Master_GetPlayRate`、`Master_GetPlayRateAtTime`、`MediaItemDescendsFromTrack`、`MIDI_DisableSort`、`MIDI_GetPPQPos_EndOfMeasure`、`MIDI_GetPPQPos_StartOfMeasure`、`MIDI_GetPPQPosFromProjQN`、`MIDI_GetPPQPosFromProjTime`、`MIDI_GetProjQNFromPPQPos`、`MIDI_GetProjTimeFromPPQPos`、`MIDI_SetItemExtents`、`MIDI_Sort`、`MoveMediaItemToTrack`、`OnPauseButtonEx`、`OnPlayButtonEx`、`OnStopButtonEx`、`PCM_Source_CreateFromSimple`、`realloc_cmd_ptr`、`screenset_unregisterByParam`、`SelectProjectInstance`、`SetActiveTake`、`SetMIDIEditorGrid`、`SetMixerScroll`、`SetOnlyTrackSelected`、`SetProjectGrid`、`SetProjExtState`、`SetRegionOrMarkerInfo_Value`、`SetTrackColor`、`SetTrackMIDINoteNameEx`、`SnapToGrid`、`SplitMediaItem`、`StartPreviewFade`、`StopPreview`、`StopTrackPreview`、`StopTrackPreview2`、`TakeFX_AddByName`、`TakeFX_Delete`、`TakeFX_EndParamEdit`、`TakeFX_GetChainVisible`、`TakeFX_GetCount`、`TakeFX_GetEnabled`、`TakeFX_GetFXGUID`、`TakeFX_GetNumParams`、`TakeFX_GetOffline`、`TakeFX_GetOpen`、`TakeFX_GetParamFromIdent`、`TakeFX_GetParamNormalized`、`TakeFX_NavigatePresets`、`TakeFX_SetParam`、`TakeFX_SetParamNormalized`、`TakeFX_SetPinMappings`、`TakeFX_SetPreset`、`TakeIsMIDI`、`TimeMap2_GetDividedBpmAtTime`、`TimeMap2_GetNextChangeTime`、`TimeMap2_QNToTime`、`TimeMap2_timeToQN`、`TimeMap_QNToTime_abs`、`TimeMap_timeToQN_abs`、`Track_GetPeakInfo`、`TrackFX_Delete`、`TrackFX_EndParamEdit`、`TrackFX_GetChainVisible`、`TrackFX_GetCount`、`TrackFX_GetEnabled`、`TrackFX_GetFXGUID`、`TrackFX_GetInstrument`、`TrackFX_GetNumParams`、`TrackFX_GetOffline`、`TrackFX_GetOpen`、`TrackFX_GetParamFromIdent`、`TrackFX_GetParamNormalized`、`TrackFX_GetRecChainVisible`、`TrackFX_GetRecCount`、`TrackFX_NavigatePresets`、`TrackFX_SetParam`、`TrackFX_SetParamNormalized`、`TrackFX_SetPinMappings`、`TrackFX_SetPreset`、`Undo_CanRedo2`、`Undo_CanUndo2`、`Undo_DoRedo2`、`Undo_DoUndo2`、`Undo_GetCurEntry`、`Undo_GetNumEntries`、`Undo_OnStateChange2`、`Undo_OnStateChange_Item`、`UpdateItemLanes`
- 布尔分支、索引边界、对象归属与有效期（21） `AddProjectMarker`、`AddProjectMarker2`、`AddRegionOrMarker`、`CSurf_OnRecvPanChange`、`CSurf_OnRecvVolumeChange`、`CSurf_OnSendPanChange`、`CSurf_OnSendVolumeChange`、`DeleteProjectMarker`、`GetFXEnvelope`、`GetSelectedTrack2`、`GetSetAutomationItemInfo`、`GetSetTempoTimeSigMarkerBasis`、`GoToMarker`、`GoToRegion`、`SetProjectMarker2`、`SetProjectMarker3`、`SetProjectMarkerByIndex`、`SetTempoTimeSigMarker`、`TakeFX_GetEnvelope`、`TrackFX_SetEQBandEnabled`、`TrackFX_SetEQParam`
- 布尔分支、对象归属与有效期（39） `AddTempoTimeSigMarker`、`CountSelectedTracks2`、`CSurf_OnInputMonitorChangeEx`、`CSurf_OnMuteChangeEx`、`CSurf_OnPanChange`、`CSurf_OnPanChangeEx`、`CSurf_OnRecArmChangeEx`、`CSurf_OnSoloChangeEx`、`CSurf_OnVolumeChange`、`CSurf_OnVolumeChangeEx`、`CSurf_OnWidthChange`、`CSurf_OnWidthChangeEx`、`CSurf_TrackToID`、`GetProjectTimeOffset`、`GetSetObjectState2`、`GetSetProjectInfo`、`IsTrackVisible`、`MIDI_InsertCC`、`MIDI_SelectAll`、`SelectAllMediaItems`、`SetCurrentBPM`、`SetMediaItemLength`、`SetMediaItemPosition`、`SetMediaItemSelected`、`SetTrackSelected`、`TakeFX_CopyToTake`、`TakeFX_CopyToTrack`、`TakeFX_SetEnabled`、`TakeFX_SetOffline`、`TakeFX_SetOpen`、`Track_GetPeakHoldDB`、`TrackFX_AddByName`、`TrackFX_CopyToTake`、`TrackFX_CopyToTrack`、`TrackFX_GetByName`、`TrackFX_GetEQ`、`TrackFX_SetEnabled`、`TrackFX_SetOffline`、`TrackFX_SetOpen`
- 布尔分支、模式值与标志组合（3） `adjustZoom`、`CSurf_OnArrow`、`SetAutomationMode`
- 输出与回写、模式值与标志组合、对象归属与有效期（3） `AdvancePlaybackPosition`、`GetTrackState`、`GetTrackUIPan`
- 有效参数、边界与返回结果（68） `APIExists`、`ArmCommand`、`BypassFxAllTracks`、`ColorToNative`、`CrossfadeEditor_OnCommand`、`CSurf_OnFwd`、`CSurf_OnPlayRateChange`、`CSurf_OnRew`、`CSurf_OnRewFwd`、`CSurf_OnScroll`、`CSurf_OnTempoChange`、`CSurf_OnZoom`、`CSurf_ScrubAmt`、`DB2SLIDER`、`DockWindowActivate`、`DockWindowRefreshForHWND`、`DockWindowRemove`、`ExecProcess`、`file_exists`、`GetConfigWantsDock`、`GetExtState`、`GetInputActivityLevel`、`GetToggleCommandState`、`GetToggleCommandStateEx`、`GetTrackMIDINoteName`、`GSC_mainwnd`、`HasExtState`、`HasTrackMIDIPrograms`、`IsWindowTextField`、`Main_openProject`、`MB`、`midi_init`、`MIDIEditor_GetSetting_int`、`MIDIEditor_SetSetting_int`、`NamedCommandLookup`、`OpenColorThemeFile`、`parse_timestr`、`parsepanstr`、`PCM_Sink_ShowConfig`、`PCM_Source_CreateFromFile`、`PCM_Source_CreateFromType`、`PluginWantsAlwaysRunFx`、`PreventUIRefresh`、`realloc_cmd_clear`、`ReaScriptError`、`RecursiveCreateDirectory`、`RefreshToolbar`、`RefreshToolbar2`、`RenderFileSection`、`ReverseNamedCommandLookup`、`screenset_unregister`、`screenset_updateLastFocus`、`SectionFromUniqueID`、`set_config_var_string`、`SetRenderLastError`、`SetToggleCommandState`、`SetTrackMIDINoteName`、`ShowConsoleMsg`、`ShowMessageBox`、`SLIDER2DB`、`SoloAllTracks`、`ThemeLayout_SetLayout`、`TimeMap_GetDividedBpmAtTime`、`TimeMap_QNToTime`、`TimeMap_timeToQN`、`Undo_OnStateChange`、`update_disk_counters`、`ViewPrefs`
- 布尔分支、模式值与标志组合、对象归属与有效期（13） `ApplyNudge`、`LICE_Arc`、`LICE_Circle`、`LICE_DrawCBezier`、`LICE_FillCBezier`、`LICE_FillCircle`、`LICE_Line`、`LICE_LineInt`、`LICE_RotatedBlit`、`LICE_RoundRect`、`SetTrackUIPan`、`SetTrackUIVolume`、`SetTrackUIWidth`
- 返回值与宿主效果（12） `Audio_IsPreBuffer`、`GetCursorContext`、`GetMainHwnd`、`GetOutputLatency`、`GetPlayState`、`GetTooltipWindow`、`MIDIEditor_GetActive`、`OnPlayButton`、`OnStopButton`、`plugin_getFilterList`、`plugin_getImportableProjectFilterList`、`Splash_GetWnd`
- 布尔分支、输出与回写（2） `Audio_RegHardwareHook`、`GetSet_LoopTimeRange`
- 输出与回写（22） `ColorFromNative`、`DockIsChildOfDock`、`genGuid`、`get_midi_config_var`、`GetFocusedFX`、`GetFocusedFX2`、`GetInputOutputLatency`、`GetLastTouchedFX`、`GetMousePosition`、`GetProjectTimeSignature`、`GetUnderrunTime`、`GetUserFileNameForRead`、`LICE_ClipLine`、`LICE_MeasureText`、`mkpanstr`、`mkvolpanstr`、`mkvolstr`、`PlayPreview`、`PlayTrackPreview`、`projectconfig_var_getoffs`、`screenset_registerNew`、`stringToGuid`
- 索引边界、对象归属与有效期（45） `CountEnvelopePointsEx`、`DeleteActionShortcut`、`DeleteEnvelopePointEx`、`DeleteEnvelopePointRangeEx`、`DeleteProjectMarkerByIndex`、`DeleteTakeMarker`、`DeleteTempoTimeSigMarker`、`EditTempoTimeSigMarker`、`EnumRegionRenderMatrix`、`Envelope_SortPointsEx`、`GetEnvelopePointByTimeEx`、`GetFreeDiskSpaceForRecordPath`、`GetMediaItem`、`GetSelectedTrack`、`GetTake`、`GetTakeEnvelope`、`GetTakeMarkerInfo`、`GetTakeStretchMarkerSlope`、`GetTrack`、`GetTrackEnvelope`、`GetTrackMediaItem`、`kbd_OnMidiEvent`、`kbd_OnMidiList`、`MIDI_DeleteCC`、`MIDI_DeleteEvt`、`MIDI_DeleteNote`、`MIDI_DeleteTextSysexEvt`、`MIDI_EnumSelCC`、`MIDI_EnumSelEvts`、`MIDI_EnumSelNotes`、`MIDI_EnumSelTextSysexEvts`、`RemoveTrackSend`、`SetTakeMarkerInfo`、`SetTakeStretchMarkerSlope`、`SetTrackSendUIPan`、`SetTrackSendUIVol`、`TakeFX_GetFloatingWindow`、`TakeFX_SetPresetByIndex`、`ToggleTrackSendUIMute`、`TrackFX_GetEQBandEnabled`、`TrackFX_GetFloatingWindow`、`TrackFX_SetPresetByIndex`、`Undo_GetEntryDesc`、`Undo_GetEntryTime`、`Undo_IsEntryAltTree`
- 可选值与空值、模式值与标志组合、对象归属与有效期（17） `CountTracks`、`CreateNewMIDIItemInProj`、`CreateTrackSend`、`CSurf_SetAutoMode`、`GetSetTrackMIDISupportFile`、`KBD_OnMainActionEx`、`LICE_Blit`、`LICE_ClearRect`、`LICE_FillConvexPolygon`、`LICE_FillRect`、`LICE_PutPixel`、`LICE_SimpleFill`、`OscLocalMessageToHost`、`SetCursorContext`、`ShowPopupMenu`、`TimeMap2_beatsToTime`、`Undo_EndBlock2`
- 返回对象释放（2） `CreateMIDIInput`、`PeakGet_Create`
- 布尔分支、可选值与空值、模式值与标志组合、返回对象释放（1） `CreateMIDIOutput`
- 可选值与空值、对象归属与有效期（17） `CSurf_OnOscControlMessage`、`CSurf_OnOscControlMessage2`、`CSurf_SetSurfacePan`、`CSurf_SetSurfaceVolume`、`kbd_processMidiEventActionEx`、`kbd_translateAccelerator`、`LICE_Blur`、`LICE_GetPixel`、`LICE_LoadPNG`、`LICE_LoadPNGFromResource`、`LICE_MultiplyAddRect`、`MarkTrackItemsDirty`、`SetMediaItemTake_Source`、`ShowActionList`、`Undo_BeginBlock2`、`ValidatePtr`、`ValidatePtr2`
- 布尔分支、可选值与空值、对象归属与有效期（6） `CSurf_SetPlayState`、`CSurf_SetRepeatState`、`CSurf_SetSurfaceMute`、`CSurf_SetSurfaceRecArm`、`CSurf_SetSurfaceSelected`、`CSurf_SetSurfaceSolo`
- 布尔分支、索引边界（4） `CSurf_TrackFromID`、`InsertTrackAtIndex`、`MIDIEditor_EnumTakes`、`SetProjectMarker`
- 可选值与空值、模式值与标志组合、索引边界、对象归属与有效期（9） `DeleteTakeStretchMarkers`、`MIDI_SetCC`、`MIDI_SetCCShape`、`MIDI_SetNote`、`SetEnvelopePoint`、`SetEnvelopePointEx`、`SetTakeMarker`、`SetTakeStretchMarker`、`Undo_SetCurPos`
- 对象归属与有效期、返回对象释放（7） `DestroyAudioAccessor`、`FreeHeapPtr`、`joystick_destroy`、`LICE__Destroy`、`LICE__DestroyFont`、`MIDI_eventlist_Destroy`、`PCM_Source_Destroy`
- 可选值与空值、索引边界、对象归属与有效期（2） `DoActionShortcutDialog`、`GetRegionOrMarker`
- 模式值与标志组合（22） `Dock_UpdateDockID`、`DockGetPosition`、`EnumPitchShiftSubModes`、`InsertMedia`、`InsertMediaSection`、`LICE_CombinePixels`、`LICE_CreateBitmap`、`Main_OnCommand`、`Main_UpdateLoopInfo`、`parse_timestr_len`、`parse_timestr_pos`、`PromptForAction`、`reduce_open_files`、`Resample_EnumModes`、`ScaleFromEnvelopeMode`、`ScaleToEnvelopeMode`、`SetGlobalAutomationOverride`、`SetMasterTrackVisibility`、`SetMouseModifier`、`StuffMIDIMessage`、`Undo_EndBlock`、`Undo_OnStateChangeEx`
- 索引边界（6） `EnumerateFiles`、`EnumerateSubdirectories`、`GetContextMenu`、`GetInputChannelName`、`GetOutputChannelName`、`ReorderSelectedTracks`
- 输出与回写、索引边界（3） `EnumInstalledFX`、`EnumProjectMarkers`、`PCM_Sink_Enum`
- 输出与回写、模式值与标志组合（6） `EnumPitchShiftModes`、`GetPreferredDiskReadMode`、`GetPreferredDiskReadModePeak`、`GetPreferredDiskWriteMode`、`GetTrackInfo`、`PlayPreviewEx`
- 输出与回写、索引边界、对象归属与有效期（18） `EnumProjectMarkers2`、`EnumProjectMarkers3`、`Envelope_GetParentTake`、`Envelope_GetParentTrack`、`GetEnvelopePoint`、`GetEnvelopePointEx`、`GetLastMarkerAndCurRegion`、`GetTCPFXParm`、`GetTempoTimeSigMarker`、`GetTrackReceiveUIMute`、`GetTrackReceiveUIVolPan`、`GetTrackSendUIMute`、`GetTrackSendUIVolPan`、`kbd_enumerateActions`、`MIDI_GetCC`、`MIDI_GetCCShape`、`MIDI_GetNote`、`TrackFX_GetEQParam`
- 可选值与空值、缓冲容量与写入范围、模式值与标志组合、索引边界（1） `EnumProjects`
- 可选值与空值、缓冲容量与写入范围、模式值与标志组合、索引边界、对象归属与有效期（5） `EnumProjExtState`、`GetTakeMarker`、`MIDI_GetTextSysexEvt`、`MIDI_SetEvt`、`MIDI_SetTextSysexEvt`
- 可选值与空值、输出与回写、模式值与标志组合、索引边界（2） `EnumThemeColors`、`joystick_enum`
- 缓冲容量与写入范围（18） `EnumTrackMIDIProgramNames`、`format_timestr`、`get_config_var_string`、`GetAudioDeviceInfo`、`GetMIDIInputName`、`GetMIDIInputNameNoAlias`、`GetMIDIOutputName`、`GetMIDIOutputNameNoAlias`、`GetPeakFileName`、`GetProjectPath`、`GetThingFromPoint`、`GetUserInputs`、`image_resolve_fn`、`MIDIEditor_GetSetting_str`、`PCM_Sink_GetExtension`、`relative_fn`、`resolve_fn`、`SendMIDIMessageToHardware`
- 缓冲容量与写入范围、对象归属与有效期（35） `EnumTrackMIDIProgramNamesEx`、`Envelope_FormatValue`、`GetEnvelopeName`、`GetMediaFileMetadata`、`GetMediaSourceFileName`、`GetMediaSourceType`、`GetProjectName`、`GetProjectPathEx`、`GetProjExtState`、`GetSetEnvelopeState`、`GetSetItemState`、`GetSetTrackState`、`MIDI_GetAllEvts`、`MIDI_GetScale`、`MIDI_SetAllEvts`、`ResolveWildcards`、`TakeFX_FormatParamValue`、`TakeFX_FormatParamValueNormalized`、`TakeFX_GetFormattedParamValue`、`TakeFX_GetFXName`、`TakeFX_GetParamIdent`、`TakeFX_GetParamName`、`TakeFX_GetParamSectionName`、`TakeFX_GetPreset`、`TakeFX_GetUserPresetFilename`、`TimeMap_GetMetronomePattern`、`TrackFX_FormatParamValue`、`TrackFX_FormatParamValueNormalized`、`TrackFX_GetFormattedParamValue`、`TrackFX_GetFXName`、`TrackFX_GetParamIdent`、`TrackFX_GetParamName`、`TrackFX_GetParamSectionName`、`TrackFX_GetPreset`、`TrackFX_GetUserPresetFilename`
- 缓冲容量与写入范围、模式值与标志组合（5） `format_timestr_len`、`format_timestr_pos`、`GetMouseModifier`、`GetUserFileName`、`Menu_GetHash`
- 缓冲容量与写入范围、索引边界、对象归属与有效期（2） `GetActionShortcutDesc`、`MIDI_GetEvt`
- 可选值与空值、缓冲容量与写入范围（1） `GetArmedCommand`
- 返回对象的归属与释放（4） `GetCurrentProjectInLoadSave`、`LICE_CreateFont`、`MIDI_eventlist_Create`、`Resampler_Create`
- 包络焦点与失焦后的最后有效上下文（1） `GetCursorContext2`
- 属性键与值类型、对象归属与有效期（13） `GetEnvelopeInfo_Value`、`GetMediaItemInfo_Value`、`GetMediaItemTakeInfo_Value`、`GetMediaTrackInfo_Value`、`GetSetMediaItemInfo`、`GetSetMediaItemTakeInfo`、`GetSetMediaTrackInfo`、`GetSetRegionOrMarkerInfo`、`SetMediaItemInfo_Value`、`SetMediaItemTakeInfo_Value`、`SetMediaTrackInfo_Value`、`TakeFX_SetNamedConfigParm`、`TrackFX_SetNamedConfigParm`
- 布尔分支、可选值与空值、缓冲容量与写入范围、模式值与标志组合、对象归属与有效期（3） `GetEnvelopeStateChunk`、`GetItemStateChunk`、`GetTrackStateChunk`
- 可选值与空值、输出与回写、模式值与标志组合（3） `GetItemEditingTime2`、`GetTrackFromPoint`、`ThemeLayout_GetParameter`
- 布尔分支、可选值与空值、输出与回写、模式值与标志组合（1） `GetItemFromPoint`
- 布尔分支、缓冲容量与写入范围（2） `GetPeakFileNameEx`、`GetPeakFileNameEx2`
- 布尔分支、输出与回写、对象归属与有效期（4） `GetSet_ArrangeView2`、`GetSet_LoopTimeRange2`、`GetSetProjectInfo_String`、`GetSetRegionOrMarkerInfo_String`
- 布尔分支、输出与回写、索引边界、对象归属与有效期（1） `GetSetAutomationItemInfo_String`
- 布尔分支、输出与回写、属性键与值类型、对象归属与有效期（4） `GetSetEnvelopeInfo_String`、`GetSetMediaItemInfo_String`、`GetSetMediaItemTakeInfo_String`、`GetSetMediaTrackInfo_String`
- 布尔分支、缓冲容量与写入范围、对象归属与有效期（9） `GetSetEnvelopeState2`、`GetSetItemState2`、`GetSetProjectAuthor`、`GetSetProjectNotes`、`GetSetTrackState2`、`MIDI_GetHash`、`MIDI_GetTrackHash`、`MIDI_InsertEvt`、`MIDI_InsertTextSysexEvt`
- 布尔分支、可选值与空值、输出与回写、模式值与标志组合、对象归属与有效期（1） `GetSetProjectGrid`
- 布尔分支、模式值与标志组合、索引边界、对象归属与有效期（3） `GetSetTempoTimeSigMarkerFlag`、`SetProjectMarker4`、`SetProjectMarkerByIndex2`
- 模式值与标志组合、对象归属与有效期（22） `GetSetTrackGroupMembership`、`GetSetTrackGroupMembershipEx`、`GetSetTrackGroupMembershipHigh`、`LICE__SetTextCombineMode`、`LICE_BorderedRect`、`LICE_DrawChar`、`LICE_DrawGlyph`、`LICE_DrawRect`、`LICE_DrawText`、`LICE_FillTrapezoid`、`LICE_FillTriangle`、`LICE_GradRect`、`Main_OnCommandEx`、`Main_SaveProjectEx`、`SetTrackAutomationMode`、`SetTrackMIDILyrics`、`SetTrackUIInputMonitor`、`SetTrackUIMute`、`SetTrackUIPolarity`、`SetTrackUIRecArm`、`SetTrackUISolo`、`Undo_OnStateChangeEx2`
- 属性键与值类型、索引边界、对象归属与有效期（3） `GetSetTrackSendInfo`、`GetTrackSendInfo_Value`、`SetTrackSendInfo_Value`
- 布尔分支、输出与回写、属性键与值类型、索引边界、对象归属与有效期（1） `GetSetTrackSendInfo_String`
- 可选值与空值、输出与回写、模式值与标志组合、索引边界、对象归属与有效期（1） `GetTakeStretchMarker`
- 可选值与空值、模式值与标志组合（4） `GetThemeColor`、`LocalizeString`、`PitchShiftSubModeMenu`、`SetThemeColor`
- 输出与回写、模式值与标志组合、索引边界（1） `GetTouchedOrFocusedFX`
- 缓冲容量与写入范围、模式值与标志组合、对象归属与有效期（1） `GetTrackMIDILyrics`
- 可选值与空值、缓冲容量与写入范围、对象归属与有效期（2） `GetTrackName`、`ResolveRenderPattern`
- 可选值与空值、缓冲容量与写入范围、索引边界、对象归属与有效期（2） `GetTrackReceiveName`、`GetTrackSendName`
- 可选值与空值、输出与回写（1） `GR_SelectColor`
- 布尔分支、可选值与空值、模式值与标志组合、对象归属与有效期（6） `InsertEnvelopePoint`、`Main_SaveProject`、`MIDI_InsertNote`、`SetEnvelopeStateChunk`、`SetItemStateChunk`、`SetTrackStateChunk`
- 布尔分支、可选值与空值、模式值与标志组合、索引边界、对象归属与有效期（1） `InsertEnvelopePointEx`
- 模式值与标志组合、索引边界、对象归属与有效期（4） `InsertTrackInProject`、`SetRegionRenderMatrix`、`TakeFX_Show`、`TrackFX_Show`
- 可选值与空值、输出与回写、模式值与标志组合、对象归属与有效期（6） `joystick_getinfo`、`kbd_RunCommandThroughHooks`、`LICE__DrawText`、`MIDI_GetGrid`、`TimeMap2_timeToBeats`、`TimeMap_QNToMeasures`
- 可选值与空值、缓冲容量与写入范围、模式值与标志组合（2） `MediaExplorerGetLastPlayedFileInfo`、`resolve_fn2`
- 缓冲容量与写入范围、索引边界（2） `MIDI_GetRecentInputEvent`、`ThemeLayout_GetLayout`
- 可选值与空值（3） `MIDIEditor_GetMode`、`MIDIEditor_GetTake`、`MIDIEditor_OnCommand`
- 布尔分支、输出与回写、模式值与标志组合、对象归属与有效期（1） `MIDIEditorFlagsForTrack`
- 布尔分支、缓冲容量与写入范围、返回对象释放（1） `PCM_Sink_Create`
- 缓冲容量与写入范围、返回对象释放（1） `PCM_Sink_CreateMIDIFile`
- 缓冲容量与写入范围、对象归属与有效期、返回对象释放（1） `PCM_Sink_CreateMIDIFileEx`
- 可选值与空值、对象归属与有效期、返回对象释放（1） `PeakBuild_Create`
- 可选值与空值、模式值与标志组合、对象归属与有效期、返回对象释放（1） `PeakBuild_CreateEx`
- 移动视图及播放中定位（1） `SetEditCurPos`
- 指定工程时移动视图及播放中定位（1） `SetEditCurPos2`
- 缓冲容量与写入范围、属性键与值类型、对象归属与有效期（2） `TakeFX_GetNamedConfigParm`、`TrackFX_GetNamedConfigParm`
- 区分轻量与完整布局调整（1） `TrackList_AdjustWindows`

## 专项用例

按证据记录计数。原生对照通过只确认原生路径。历史尝试保留原判，不计入当前缺口。

| 通过 | 桥接对齐 | 未对齐 | 缺验收条件 | 仅原生对照 | 历史记录 |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1141 | 14 | 1 | 29 | 14 | 0 |

## 桥接限制（1 条）

| 用例 / 路径 | 接口与参数 | 限制来源 | 已确认结果 | 宿主效果 | 范围或后续条件 |
| --- | --- | --- | --- | --- | --- |
| `source-midi-staged-file` / direct | BeginMidiWrite / ADDMIDIEVENTS<br>外部 .mid 不转换，直接分块提交 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 子项对齐。底层 -2、-1 两块直写均返回 0，文件未变。托管会话不接受外部文件源。 | 托管入口受限<br>外部 .mid 未转换为工程内源时不能使用托管跨块会话。原生分块直写后仍为 9 条事件、76 字节。 | 需先验证可写的文件源和跨块失败后的文件回滚。可显式调用 ConvertMidiToInProject。 |

## 已对齐的调用与宿主效果（14 条）

| 用例 / 路径 | 接口与参数 | 限制来源 | 已确认结果 | 宿主效果 | 范围或后续条件 |
| --- | --- | --- | --- | --- | --- |
| `audio-input-activity` / direct | GetInputActivityLevel<br>选择器 0、1024，静音条件 | REAPER 宿主行为、缺少验收条件 | 选择器 0、1024，双通道静音读数均为 −150。 | 未测得非静音电平<br>无可采集的 CoreAudio 输入，历史两端均无明显电平变化。 | 尚无带信号的电平对照。 |
| `audio-input-activity` / script | GetInputActivityLevel<br>选择器 0、1024，静音条件 | REAPER 宿主行为、缺少验收条件 | 选择器 0、1024，双通道静音读数均为 −150。 | 未测得非静音电平<br>无可采集的 CoreAudio 输入，历史两端均无明显电平变化。 | 尚无带信号的电平对照。 |
| `dock-own-window-refresh-effect` / direct | DockWindowRefreshForHWND<br>自身已停靠 Web 窗口 HWND，停靠状态不变 | REAPER 宿主行为 | 已停靠的自身窗口。空闲、桥接和 C++ 的视图失效与 Metal 绘制次数均为 0。 | 未观测到重绘<br>监测停靠 Web 视图及父视图。空闲、桥接调用后、C++ 直调后的失效与 Metal 绘制计数均为 0。未证明重绘。 | 未证明刷新产生了重绘。 |
| `dock-own-window-refresh-effect` / script | DockWindowRefreshForHWND<br>自身已停靠 Web 窗口 HWND，停靠状态不变 | REAPER 宿主行为 | 已停靠的自身窗口。空闲、桥接和 C++ 的视图失效与 Metal 绘制次数均为 0。 | 未观测到重绘<br>监测停靠 Web 视图及父视图。空闲、桥接调用后、C++ 直调后的失效与 Metal 绘制计数均为 0。未证明重绘。 | 未证明刷新产生了重绘。 |
| `joystick-availability` / direct | joystick_enum<br>index=0，无设备时的返回 | REAPER 宿主行为、缺少验收条件 | 无设备时 joystick_enum(0) 两端均返回 null。 | 无可枚举设备<br>C++ 与桥接均未枚举到设备。 | 未核验非空 GUID 和名称。 |
| `joystick-availability` / script | joystick_enum<br>index=0，无设备时的返回 | REAPER 宿主行为、缺少验收条件 | 无设备时 joystick_enum(0) 两端均返回 null。 | 无可枚举设备<br>C++ 与桥接均未枚举到设备。 | 未核验非空 GUID 和名称。 |
| `midi-source-independent-file` / direct | PCM_source::Extended · SETASSECONDARYSOURCE<br>内存或文件源，指定已打开的主 MIDI take 源 | REAPER 宿主行为 | 文件及内存独立源指定主源时均返回 0，状态、关闭后状态均为 0。 | 未挂接<br>补充对照仅由 C++ 对非空 Duplicate 调用。新增非空工程 MIDI 源的独立副本。C++ 指定已打开的主源时返回 0。未建立挂接，关闭后释放成功。 | 需找到直调可建立关联的独立源，核验关联期间的释放保护及关窗后释放。 |
| `midi-source-independent-implicit` / direct | PCM_source::Extended · SETASSECONDARYSOURCE<br>内存或文件源，主源为 null | REAPER 宿主行为 | 文件及内存独立源传 null 主源均返回 0，状态、关闭后状态均为 0。 | 未挂接<br>补充对照仅由 C++ 对非空 Duplicate 调用。同一类独立副本传 null 主源，C++ 返回 0，主编辑器仍打开，独立副本未挂接。 | 需找到直调可建立关联的独立源，核验关联期间的释放保护及关窗后释放。 |
| `midi-source-independent-openeditor` / direct | PCM_source::Extended · OPENEDITOR<br>内存或文件源，主窗 HWND、null、null | REAPER 宿主行为 | 文件及内存独立源传主窗口及两个 null 均返回 0，未打开编辑器。 | 未开窗<br>补充对照仅由 C++ 对非空 Duplicate 调用。非空独立副本调用 OPENEDITOR，主窗口及两个 null 参数。C++ 返回 0，没有打开编辑器，随后释放。 | 需找到直调可建立关联的独立源，核验关联期间的释放保护及关窗后释放。 |
| `midi-source-lower-clef-reopened` / direct | PCM_source::Extended<br>GETNOTATIONSETTINGS(what=2) → clef2，修改下谱表后保存重开 | REAPER 宿主行为 | 保存重开后 what=2 返回 1。C++ 未写入 clef2，桥接以 null 表示未写入。 | 未输出下谱号<br>上下谱号及下谱表变更保存重开后，960 PPQ 的 Alto 事件仍在。C++ 返回 1，只写上谱号 1 字节。下谱号缓冲未写，桥接为 null。 | 记谱事件存在不代表宿主写出了第二谱号。 |
| `source-midi-audition-secondary` / direct | PCM_source::Extended · SHOWMIDIPREVIEW<br>挂接次级源，状态 2，音高 69，列表与停止 | REAPER 宿主行为 | 次级源状态 2。音高 69 列表及空列表停止均返回 0，均无轨道输出。 | 未采到试听信号<br>另测琴键及原生调用。次级源挂接成功，状态 2。主编辑器琴键能发声，次级源同音高、同通道起止及停止均返回 0，未采集到输出。 | 需要能观察到显式列表输出的接收路径，或宿主明确该调用仅用于界面显示。 |
| `source-midi-editor-audition` / direct | PCM_source::Extended · SHOWMIDIPREVIEW<br>内置编辑器琴键与 SDK 列表试听、停止、关窗对照。 仅限活动编辑器独占的工程 MIDI take。 | REAPER 宿主行为 | 主源音高 53，三组列表返回 1，均无 MIDI 或音频。原生琴键另有输出。 | 未采到试听信号<br>另测琴键及原生调用。原生琴键产生音符 55 的 Note On、Off 及音频。SHOWMIDIPREVIEW 返回 1，未测到轨道起音。停止、关闭及释放后无残留。 | 需要能观察到显式列表输出的接收路径，或宿主明确该调用仅用于界面显示。 |
| `source-midi-editor-show-direct` / direct | PCM_source::Extended · SHOWMIDIPREVIEW<br>活动主源提交列表，检查返回与关窗释放 | REAPER 宿主行为 | 主源音高 53，起音、松开、组合列表均返回 1，关闭后编辑器状态均为 0。 | 未采到试听信号<br>另测琴键及原生调用。原生琴键正向对照有效。活动主源提交同音高事件返回 1，停止及释放后无残留，提交期间未采集到实际音频。 | 需要能观察到显式列表输出的接收路径，或宿主明确该调用仅用于界面显示。 |
| `source-midi-write-timing-latency-modes` / direct | PCM_source::Extended · ADDMIDIEVENTS<br>mode=1、65537，latency=±80 ms | REAPER 宿主行为 | 量化模式 1、65537 分别传 0、±80 ms，六组事件逐条相同。 | 未出现 PPQ 位移<br>48 kHz、量化网格 0.5、首事件 10 ms，模式 1 与 65537 分别传 0、±80 ms。六组桥接和 C++ 事件逐条相同，延迟变化未改变 PPQ。 | 不据此推断延迟补偿生效。 |

## 待补条件（29 条）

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
| `midi-source-editor` / direct | PCM_source::Extended<br>ISOPENEDITOR 与 GETNOTATIONSETTINGS(2)，切换 Bass 和 Treble+bass | 缺少验收条件 | 两种入口均已打开记谱视图。六个位置的原生右键事件只打开编辑器菜单，未命中 Default clef，无法核对 Bass 与 Treble+bass。 | 缺目标条件 | 需要能在谱表本身打开默认谱号子菜单并核对勾选状态。 |
| `midi-source-editor` / script | PCM_source::Extended<br>ISOPENEDITOR 与 GETNOTATIONSETTINGS(2)，切换 Bass 和 Treble+bass | 缺少验收条件 | 两种入口均已打开记谱视图。六个位置的原生右键事件只打开编辑器菜单，未命中 Default clef，无法核对 Bass 与 Treble+bass。 | 缺目标条件 | 需要能在谱表本身打开默认谱号子菜单并核对勾选状态。 |
| `project-save-media-external-lock` / direct | Main_SaveProjectEx<br>移动媒体并 releaseCachedFiles，外部句柄阻止删除 | 操作系统限制、缺少验收条件 | 外部进程持有共享锁并禁止目录删除，原件保留 1 份，副本逐字节相等，重开后两处引用均正确。拒删来自目录权限，未证明仅凭文件占用即可阻止 unlink。 | 缺目标条件 | 需有禁止共享删除语义的挂载点，当前仅模拟拒删。 |
| `source-midi-audition-file` / direct | PCM_source::Extended · SHOWMIDIPREVIEW<br>文件型 MIDI 编辑器，匹配琴键的音高、通道并检查停止。 仅限活动编辑器独占的工程 MIDI take。 | REAPER 宿主行为、缺少验收条件 | 子项对齐。文件源音高 65、69 的列表和停止已对照。匹配真实按键音高的试验只有原生结果。 | 未采到试听信号<br>文件源琴键音高 62，通道 1，有 MIDI 和音频。主源起停返回 1，次级源返回 0，均无对应轨道输出，释放后无迟发音符。 | 需要能观察到显式列表输出的接收路径，或宿主明确该调用仅用于界面显示。 需补齐该场景的同条件双端记录。 |
| `source-midi-editor-matched-audition` / direct | PCM_source::Extended · SHOWMIDIPREVIEW<br>按真实琴键音高和声道构造 Note On/Off，再起音并停止。 仅限活动编辑器独占的工程 MIDI take。 | REAPER 宿主行为、缺少验收条件 | 子项对齐。音高 53 普通列表一致。音高 55、力度 127 再次起音只有原生记录。 | 未采到试听信号<br>按琴键的音高 55、通道 1、力度 127 重建列表。起音、松开、再起音和停止均返回 1，未在轨道采到音符或音频。 | 需要能观察到显式列表输出的接收路径，或宿主明确该调用仅用于界面显示。 需补齐该场景的同条件双端记录。 |
| `source-midi-live-latency` / direct | PCM_source::Extended · ADDMIDIEVENTS<br>录音块 latency=±50 ms | REAPER 宿主行为、缺少验收条件 | 子项对齐。受控块的 latency 及事件已对照。实录替换模式的延迟变体只有 C++ 回放。 | 未观测到补偿<br>虚拟键盘驱动实际录音，C++ 分别重放原延迟、0、+50、−50 ms，三个替换模式均未产生事件位移。补偿效果仍缺阳性证据。 | 需能触发延迟补偿的原生录音条件。 需补齐该场景的同条件双端记录。 |
| `source-midi-preview-direct` / direct | PCM_source::Extended · SHOWMIDIPREVIEW + SETPREVIEWTEMPO<br>对照固定 BPM 和 0 BPM 的音符间隔，另核对活动编辑器试听。 | 缺少验收条件 | 子项对齐。固定值与 0 的参数传递及预览启停已对照。目标时钟场景缺双端同条件时序。 | 无法判定跟速<br>琴键有输出，显式列表无输出。两工程固定 120 BPM 均可采 4 个音符，间隔 0.5 秒。0 BPM 预览可启停，无音符可计算间隔。 | 需可响应工程速度图且可捕获音符的预览源。 需补齐该场景的同条件双端记录。 |
| `source-midi-preview-native-clock` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。0 与 1.75 秒起点，对比固定 BPM、工程时钟和播放位置通知。 | 缺少验收条件 | 子项对齐。固定值与 0 的参数传递及预览启停已对照。目标时钟场景缺双端同条件时序。 | 无法判定跟速<br>文件型 MIDI 分别从 0 和 1.75 秒预览。0 BPM 时两起点都无音符，固定 120 BPM 对照间隔为 0.5 秒。 | 需采集随工程速度变化的 MIDI 输出。可显式指定固定 BPM。 需补齐该场景的同条件双端记录。 |
| `source-midi-preview-project-binding` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。在两个不同速度图的工程中，从 120、60、90、150 BPM 段起播。 | 缺少验收条件 | 子项对齐。固定值与 0 的参数传递及预览启停已对照。目标时钟场景缺双端同条件时序。 | 无法判定跟速<br>两个工程，四个起播位置的实际速度为 120、60、90、150 BPM。直调启动、设置速度、停止均返回 1。0 BPM 均无音符，未证明时钟绑定。 | 需采集随工程速度变化的 MIDI 输出。可显式指定固定 BPM。 需补齐该场景的同条件双端记录。 |
| `source-midi-record-replacement` / direct | PCM_source::Extended · ADDMIDIEVENTS<br>全替换、触键替换、锁存替换的 latency | REAPER 宿主行为、缺少验收条件 | 子项对齐。受控块的 latency 及事件已对照。实录替换模式的延迟变体只有 C++ 回放。 | 未观测到补偿<br>虚拟键盘录制全替换、触键替换、锁存替换，分别捕获 53、48、48 块。原值、0、±50 ms 的 C++ 回放均与实录逐事件一致。修改延迟未改变位置。 | 实录回放已核对，需触发实际延迟补偿的输入和录音环境。 需补齐该场景的同条件双端记录。 |
| `source-midi-tempo-context` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。转发源跟踪项目时间、BPM 与解码结果。 | 缺少验收条件 | 子项对齐。固定值与 0 的参数传递及预览启停已对照。目标时钟场景缺双端同条件时序。 | 无法判定跟速<br>转发源在 0.25、1.625 秒起播分别收到 232、248 个解码块，绝对时间递增，首末 force_bpm 均为 0。没有 MIDI 输出块。固定 110 BPM 可采 4 个音符。 | 需采集随工程速度变化的 MIDI 输出。可显式指定固定 BPM。 需补齐该场景的同条件双端记录。 |
| `source-midi-tempo-explicit-notify` / direct | PCM_source::Extended · NOTIFYPREVIEWPLAYPOS<br>传入位置指针或 null，工程 take 和副本 | REAPER 宿主行为、缺少验收条件 | 子项对齐。工程和文件源的位置指针及 null 停止均返回 0。独立副本尚缺桥接同条件读回。 | 无法判定跟速<br>在 0.125、1.375 秒分别通知位置，再以 null 停止。工程源与文件源的原生通知及桥接均返回 0。零速度下无输出。返回值不证明位置生效。 | 位置与 null 停止均可传递。跟速效果仍需宿主正向响应。 需补齐该场景的同条件双端记录。 |
| `source-midi-tempo-file-context` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。含独立速度表的 MIDI 文件，与工程速度及固定速度对照。 | 缺少验收条件 | 子项对齐。固定值与 0 的参数传递及预览启停已对照。目标时钟场景缺双端同条件时序。 | 无法判定跟速<br>带独立速度表的文件对照 130→65 和 84→151 BPM 工程。两个起点固定 108 BPM 均有音符，0 BPM 时均无音符。 | 需采集随工程速度变化的 MIDI 输出。可显式指定固定 BPM。 需补齐该场景的同条件双端记录。 |
| `source-midi-tempo-follow` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。工程从 120 变为 60 BPM，比较起播及跨点音符间隔。 | 缺少验收条件 | 子项对齐。固定值与 0 的参数传递及预览启停已对照。目标时钟场景缺双端同条件时序。 | 无法判定跟速<br>从 0.25 秒起播，原生解码时间越过 1.5 秒的 120→60 BPM 速度点，没有输出音符。固定 110 BPM 的三段间隔约为 0.545 秒。 | 需采集随工程速度变化的 MIDI 输出。可显式指定固定 BPM。 需补齐该场景的同条件双端记录。 |
| `source-midi-tempo-take-context` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>midiTempo=0。工程 take 与独立副本在 0 BPM 下的上下文对照。 | 缺少验收条件 | 子项对齐。固定值与 0 的参数传递及预览启停已对照。目标时钟场景缺双端同条件时序。 | 无法判定跟速<br>工程 take 与 Duplicate 副本分别从 0.25 及 1.625 秒解码。两者均接受 0，未产生音符。副本固定 110 BPM 时两起点均有输出。 | 需采集随工程速度变化的 MIDI 输出。可显式指定固定 BPM。 需补齐该场景的同条件双端记录。 |
| `source-slice-preview-clock` / direct | PCM_source::Extended · SETPREVIEWTEMPO / PlayTrackPreview2Ex<br>sliceTempo=0。固定速度对照，0 BPM 从 1.75 秒起播或随工程播放跨过速度点。 | REAPER 宿主行为、缺少验收条件 | REX2 素材在该平台被识别为零长度 WAVE，无法比较切片跟速。 | 缺解码器 | 需支持 REX2 的本机解码器及实际变速时序。 |
| `windows-audit-evidence-background-disjoint` / direct | WDL_VirtualWnd_ScaledBlitBG<br>整图与裁剪区不相交，检查像素和 bool | SDK 公开约定不足、尚待确认 | 子项对齐。整图不相交裁剪像素一致，无法判定 bool。 | 返回语义未定<br>像素一致，ARM64 直调返回非规范布尔字节。SDK 声明 bool，WDL 实现为 void。 | 等待稳定返回约定或另做 Intel 对照。绘图效果可读像素，不能推断布尔值。 需补齐该场景的同条件双端记录。 |
| `windows-audit-evidence-background-disjoint` / script | WDL_VirtualWnd_ScaledBlitBG<br>整图与裁剪区不相交，检查像素和 bool | SDK 公开约定不足、尚待确认 | 子项对齐。整图不相交裁剪像素一致，无法判定 bool。 | 返回语义未定<br>像素一致，ARM64 直调返回非规范布尔字节。SDK 声明 bool，WDL 实现为 void。 | 等待稳定返回约定或另做 Intel 对照。绘图效果可读像素，不能推断布尔值。 需补齐该场景的同条件双端记录。 |
| `windows-audit-evidence-background-sliced-disjoint` / direct | WDL_VirtualWnd_ScaledBlitBG<br>分块背景与裁剪区不相交，检查像素和 bool | SDK 公开约定不足、尚待确认 | 子项对齐。分块不相交裁剪像素一致，无法判定 bool。 | 返回语义未定<br>像素一致，ARM64 直调返回非规范布尔字节。SDK 声明 bool，WDL 实现为 void。 | 需确认宿主返回约定。当前环境缺 Rosetta，Intel 对照未完成。 需补齐该场景的同条件双端记录。 |
| `windows-audit-evidence-background-sliced-disjoint` / script | WDL_VirtualWnd_ScaledBlitBG<br>分块背景与裁剪区不相交，检查像素和 bool | SDK 公开约定不足、尚待确认 | 子项对齐。分块不相交裁剪像素一致，无法判定 bool。 | 返回语义未定<br>像素一致，ARM64 直调返回非规范布尔字节。SDK 声明 bool，WDL 实现为 void。 | 需确认宿主返回约定。当前环境缺 Rosetta，Intel 对照未完成。 需补齐该场景的同条件双端记录。 |

## 仅原生对照（14 条）

| 用例 / 路径 | 接口与参数 | 限制来源 | 已确认结果 | 宿主效果 | 范围或后续条件 |
| --- | --- | --- | --- | --- | --- |
| `midi-source-activewindow-docked` / direct | SWELL SetActiveWindow<br>停靠编辑器，双向切换 | REAPER 宿主行为、缺少验收条件 | C++ 4 次均未切换，挂接保持。 | 仅原生观察 | 可换原生激活策略，MIDIEditor_GetActive 仅作读回。 |
| `midi-source-activewindow-floating` / direct | SWELL SetActiveWindow<br>浮动编辑器，前台与遮挡条件 | 缺少验收条件 | Mac 缺固定位置遮挡对照。 | 仅原生观察 | 需稳定摆放双窗后比对活动 take，不据此判断查询接口缺失。 |
| `midi-source-directed-docked` / direct | SWELL 定向鼠标消息<br>停靠编辑器子窗口，验证实际激活 | 缺少验收条件 | Mac 缺消息投递和切换证据。 | 仅原生观察 | 需接收窗口与活动 take 的同步记录。 |
| `midi-source-directed-floating` / direct | SWELL 定向鼠标消息<br>浮动编辑器子窗口，验证焦点、Undo 及挂接 | 缺少验收条件 | Mac 缺投递与状态读回。 | 仅原生观察 | 验证目标控件是否消费消息，单独核对原生策略。 |
| `midi-source-editor-reopen-floating` / direct | REAPER 原生打开动作<br>重开目标浮动编辑器并恢复选区 | REAPER 宿主行为、缺少验收条件 | 4 次均保留窗口、选区和挂接，但未激活。 | 仅原生观察 | 另验显式焦点策略。原生重开不保证激活。 |
| `midi-source-save-as-callbacks` / direct | REAPER 原生另存面板<br>MarkProjectDirty 后观察 pre2、pre、确认及写盘 | 缺少验收条件 | 面板已打开且有前置回调，未操作到确认控件，RPP 未落盘。 | 仅原生观察 | 补齐系统保存面板操作并核对文件和回调顺序。 |
| `source-media-explorer-loopback` / direct | Media Explorer<br>媒体浏览器起播和跨速度点的音频采集 | 缺少验收条件 | 缺可录制浏览器输出的音频回环。 | 仅原生观察 | 建立独立回环。SetTempoTimeSigMarker 仅构建速度图。 |
| `source-media-explorer-midi-clock` / direct | Media Explorer<br>MIDI 预听与工程时钟对照 | 缺少验收条件 | 原有媒体浏览器时序探针仅覆盖 Windows。 | 仅原生观察 | 移植探针并捕获起播及跨速度点事件。 |
| `source-media-explorer-midi-late` / direct | Media Explorer<br>从速度点后开始 MIDI 试听 | 缺少验收条件 | 原有媒体浏览器时序探针仅覆盖 Windows。 | 仅原生观察 | 移植探针，核对起播点及首个音符。 |
| `source-media-explorer-tempo` / direct | Media Explorer<br>试听速度与工程变速点 | 缺少验收条件 | 原有媒体浏览器时序探针仅覆盖 Windows。 | 仅原生观察 | 采集浏览器实际时序，不能用设置速度图成功替代。 |
| `source-midi-editor-drag-native-trace` / direct | REAPER MIDI 编辑器<br>原生拖动的试听调用追踪 | 缺少验收条件 | 缺本平台拖动和路由跟踪。 | 仅原生观察 | 移植事件探针并观察是否经过 SHOWMIDIPREVIEW。 |
| `source-midi-editor-drag-render-trace` / direct | REAPER MIDI 编辑器<br>拖动时跟踪音频渲染和事件 | 缺少验收条件 | 缺本平台渲染跟踪。 | 仅原生观察 | 同步记录解码、MIDI 和轨道音频。 |
| `source-midi-editor-drag-stock` / direct | REAPER MIDI 编辑器<br>未包装源的真实音符拖动 | 缺少验收条件 | 未获得本平台原生阳性对照。 | 仅原生观察 | 先建立可发声的宿主拖动基线。 |
| `source-midi-editor-insert-route` / direct | REAPER MIDI 编辑器<br>在网格插入音符，追踪宿主试听路径 | 缺少验收条件 | 缺本平台插入操作的事件探针。 | 仅原生观察 | 跟踪宿主是否使用公开试听操作。 |
