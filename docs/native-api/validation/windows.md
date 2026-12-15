# Windows Native SDK 验收

[维护说明](README.md) · [验收数据](windows.json) · [三平台对照](comparison.md)

ReaWebAPI 0.3.10.14 · REAPER 7.86/Windows-x64 · SDK `61cc0d4ada1e`

| SDK API | 已对齐 | 未对齐 | 待证 | 声明参数 |
| ---: | ---: | ---: | ---: | ---: |
| 879 | 665 | 19 | 195 | 2554 |

原审查已对齐 861 项、未对齐 18 项、待证 0 项。保留 6496 条历史记录。固定样例不足以证明带参 API 的完整模式。

## 证据范围

样本数独立于整项结论。Excel「待证分支」按形参和无参接口的返回或效果列出补核目标。

| 统计范围 | 数量 |
| --- | ---: |
| 专项用例及历史尝试 | 4564 |
| 其中仅供追溯 | 887 |
| 按名称与路径去重 | 3372 |
| 宿主效果记录 | 121 |
| 有输入或输出样本的形参 | 1952 |
| 未定位样本的形参 | 602 |
| 有取值摘录的形参 | 1951 |
| 待证 API 的关联形参 | 450 |
| 仅核返回与效果的待证 API | 0 |

## 未对齐项的处理性质

按每个 API 的首要任务计数。次要任务保留在未结模式和 Excel「处理清单」。

| 处理性质 | API 数 | 接口 |
| --- | ---: | --- |
| 桥接待修 | 0 | — |
| 边界待核 | 8 | `LICE_ScaledBlit`、`LICE_ThickFLine`、`PCM_Sink_CreateEx`、`PCM_Source_BuildPeaks`、`PlayTrackPreview2Ex`、`projectconfig_var_addr`、`SendLocalOscMessage`、`WDL_VirtualWnd_ScaledBlitBG` |
| 待外部契约 | 9 | `get_config_var`、`GetColorThemeStruct`、`GetIconThemePointer`、`GetIconThemePointerForDPI`、`GetIconThemeStruct`、`plugin_getapi`、`plugin_register`、`ReaperGetPitchShiftAPI`、`screenset_register` |
| 平台适配 | 0 | — |
| 保留保护 | 2 | `GetMediaItemTake_Source`、`realloc_cmd_register_buf` |
| 待补条件 | 0 | — |

未对齐 API 中，SDK 公开约定不足 12 项，REAPER 宿主行为 15 项，两者均涉及 9 项，涉及任一来源 18 项。来源可涉及已对齐的子项，不等同于外部缺陷或首要任务。

## 限制来源

有 C++ 直调一致记录的 API 共 275 项。桥接对齐只覆盖列出的调用范围。各来源按 API 去重，同一 API 可涉及多类来源。

| 限制来源 | 涉及 API | 判定依据 |
| --- | ---: | --- |
| ReaWebAPI 桥接限制 | 19 | 桥接预检、类型适配、对象或生命周期规则明确限制了部分模式。 |
| SDK 公开约定不足 | 12 | 公开声明未给出所需布局、签名、有效期或一致的返回约定。 |
| REAPER 宿主行为 | 32 | 记录原生实测结果，包括空值、未写入和无可见效果。不能据此推断宿主缺陷。 |
| 操作系统限制 | 0 | 仅限记录中的平台接口、文件语义或设备环境。 |
| 缺少验收条件 | 3 | 缺可用设备、工程场景、同条件双端记录或可观察的效果。 |
| 尚待确认 | 197 | 参数、模式或差异归因的证据不足。 |

## SDK、平台和宿主记录

下列记录用于确认约定和环境。单独出现时不计入桥接待修。

| API | 来源 | 处理性质 | 范围 | 依据 |
| --- | --- | --- | --- | --- |
| `LICE_ScaledBlit` | REAPER 宿主行为 | 宿主观察 | 可见采样游标与混合算术边界 | 历史 out-of-bound-blend 组合中 C++ 改写 2 个像素，当前安全范围须分组合复核。 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 宿主观察 | 编码器扩展配置与采样率、声道组合 | 完整 Vorbis 配置在 1.6 MHz 下未创建编码器。 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 宿主观察 | 深层 SECTION 与含画面的 VIDEO 预览 | 23 层副本启动后位置停在 0.125 秒，轨道电平为零。 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 宿主观察 | measure_align 大于 131072.5 | 大对齐值试验的起音早于构造的拍位边界。 |
| `plugin_register` | REAPER 宿主行为 | 宿主观察 | file_in_project_ex2 另存重命名后的注销 | 另存已复制并发出重命名通知，后续试验中断，未确定注销行为。 |
| `plugin_register` | REAPER 宿主行为 | 宿主观察 | hwnd_info 三参数非空 MSG | 三参数 hwnd_info 仅观察到空 MSG。 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 宿主观察 | 未知偏移、后台工程及未覆盖标志写入 | 8 个渲染尾部和区间候选字段未取得可用偏移或宽度。 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 宿主观察 | 跳过静音分轨与录音长度的实际效果 | 原生未生成分轨目标，主轨静音时两端均写文件。 |
| `realloc_cmd_register_buf` | REAPER 宿主行为 | 宿主观察 | 跨文档清理注册缓冲 | 原生 clear 会清理全局栈的后续注册，无法只撤销指定外部条目。 |
| `ReaperGetPitchShiftAPI` | REAPER 宿主行为 | 宿主观察 | 返回对象超过 64 声道 | 算法声道上限查询返回 0，未给出可用上限。 |
| `screenset_register` | REAPER 宿主行为 | 宿主观察 | 旧入口 void* 回调 | 隔离窗口组保存和加载未触发旧回调。 |
| `SendLocalOscMessage` | REAPER 宿主行为 | 宿主观察 | 原始 bundle 超过 64 层及托管非即时标签 | 65、96、128 层原始包未触发静音。带时间标签的已测原始包两端均无预期效果。 |
| `ReaperGetPitchShiftAPI` | REAPER 宿主行为 | 待外部契约 | 返回对象超过 64 声道 | 超过 64 声道须由算法提供可验证的声道范围，不能将查询返回 0 当作无限制。 |
| `get_config_var` | SDK 公开约定不足 | 待外部契约 | g_config_project | 待确认 g_config_project 的实际类型、长度和借用期。非空地址不能按工程指针读取。 |
| `GetColorThemeStruct` | SDK 公开约定不足 | 待外部契约 | 未公开的颜色主题结构字段 | 需要当前平台的字段偏移、宽度及字体布局。结构总长不能证明成员类型。 |
| `GetIconThemePointer` | SDK 公开约定不足 | 待外部契约 | 未知资源的返回类型和借用期 | 未知资源缺少非空对象类型、复制时机和失效约定。 |
| `GetIconThemePointerForDPI` | SDK 公开约定不足 | 待外部契约 | 未知资源的返回对象 | 未知条目需要明确对象类型和借用期。空条目不代表已验证非空对象。 |
| `GetIconThemeStruct` | SDK 公开约定不足 | 待外部契约 | 未公开的图标主题结构字段 | 待取得图标结构成员布局和嵌套指针有效期。 |
| `PCM_Source_BuildPeaks` | SDK 公开约定不足 | 待外部契约 | SECTION 包裹的 VIDEO、无可用音轨及其他借用实例 | 任意借用源、嵌套 VIDEO 及无有效音轨实例缺少独立复制和释放约定。 |
| `plugin_getapi` | SDK 公开约定不足 | 待外部契约 | 独立扩展导出 | 独立导出需由提供者声明 ABI、线程、返回值归属和注销时机。 |
| `plugin_register` | SDK 公开约定不足 | 待外部契约 | 其他注册键的载荷和回调 | 按注册键取得载荷签名、线程要求和注销契约。 |
| `projectconfig_var_addr` | SDK 公开约定不足 | 待外部契约 | 未知偏移、后台工程及未覆盖标志写入 | 未公开偏移或宽度的字段不可解引用。 |
| `ReaperGetPitchShiftAPI` | SDK 公开约定不足 | 待外部契约 | 返回对象的扩展乘积查询第三参数非空 | Extended 乘积查询的非空第三参数缺少类型、容量和用途约定。 |
| `screenset_register` | SDK 公开约定不足 | 待外部契约 | 旧入口 void* 回调 | 旧 void* 回调缺少独立的参数和有效期约定。已声明类型的新版入口另计。 |
| `WDL_VirtualWnd_ScaledBlitBG` | SDK 公开约定不足 | 待外部契约 | 布尔返回约定 | SDK 声明 bool，WDL 实现为 void。实测像素及特定构建的读回不能定义返回语义。 |

## 桥接对齐的宿主观察

完整对照范围及原始记录见 Excel 的「对照与限制」和「实测证据」。

| API | 限制来源 | 同条件 C++ 对照 | 记录 |
| --- | --- | --- | --- |
| `ClearPeakCache` | REAPER 宿主行为 | 新解码器在桥接和 C++ 清缓存后均读到约 0.250008，仅核对读回结果。 | ClearPeakCache |
| `ClearPeakCache` | REAPER 宿主行为 | 原子替换后，两端清缓存均读到约 0.250008，未验证最后一个读者释放前能刷新。 | ClearPeakCache-atomic |
| `ClearPeakCache` | REAPER 宿主行为 | 读者存续时两端均读到约 0.250008。释放最后一个读者后约为 0.125004。 | ClearPeakCache-peak-reader |
| `CreateMIDIInput` | REAPER 宿主行为 | 超出设备范围的输入编号和 -1 均未打开端口。 | windows-audit-evidence-midi-input-edge |
| `CSurf_OnOscControlMessage` | REAPER 宿主行为 | 未学习该绑定时，两端的控制面入口均未改变 /track/1/mute。 | osc-track-direct |
| `CSurf_OnOscControlMessage` | REAPER 宿主行为 | 未学习该绑定时，两端的控制面入口均未改变 /track/1/mute。 | osc-track-direct-configured |
| `CSurf_OnOscControlMessage2` | REAPER 宿主行为 | 未学习该绑定时，两端的控制面入口均未改变 /track/1/mute。 | osc-track-direct2 |
| `CSurf_OnOscControlMessage2` | REAPER 宿主行为 | 未学习该绑定时，两端的控制面入口均未改变 /track/1/mute。 | osc-track-direct2-configured |
| `EnumTrackMIDIProgramNames` | REAPER 宿主行为 | 枚举至列表末端，状态 0、空文本、输出 0 字节。 | windows-audit-evidence-midiprogram-end |
| `EnumTrackMIDIProgramNamesEx` | REAPER 宿主行为 | 枚举至列表末端，状态 0、空文本、输出 0 字节。 | windows-audit-evidence-midiprogramex-end |
| `get_config_var` | REAPER 宿主行为 | 本次查询有 549 个值及字节宽度一致。__linux_rt_prio、projdefrecpath、projdefrecpath2 和测试缺键均为空。afxcfg、rendercfg2 初次也为空，另有配置变更后的非空对照。 | windows-audit-config-layouts |
| `get_config_var` | REAPER 宿主行为 | afxcfg 和 rendercfg2 从空变为 12 字节，按当前配置读取。bouncecfg 地址非空、宽度为 0。 | windows-audit-config-raw-formats |
| `get_midi_config_var` | REAPER 宿主行为 | midi、midiins、midiouts 和缺键对照，空指针与输出长度一致。 | windows-audit-midi-config-empty |
| `GetAudioAccessorHash` | REAPER 宿主行为 | 已解码的音频经旧接口查询，两端均为空哈希。 | accessor-hash-positive |
| `GetAudioAccessorHash` | REAPER 宿主行为 | 轨道音频已解码，旧接口两端均为空哈希。 | track-accessor-hash-positive |
| `GetIconThemePointer` | REAPER 宿主行为 | 主轨发送旋钮尺寸及像素摘要一致。隔离主题 mcp_master_sendlist_arrows 两端均为空。 | windows-audit-icon-background-populated-master-send |
| `GetIconThemePointerForDPI` | REAPER 宿主行为 | 主轨发送旋钮尺寸及像素摘要一致。隔离主题 mcp_master_sendlist_arrows 两端均为空。 | windows-audit-icon-background-populated-master-send |
| `GetIconThemeStruct` | REAPER 宿主行为 | 主轨发送旋钮尺寸及像素摘要一致。隔离主题 mcp_master_sendlist_arrows 两端均为空。 | windows-audit-icon-background-populated-master-send |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 内置 MIDI 文本第一槽为 32 点、32 字节。第二槽为 0 点、0 字节。 | peak-managed-midi-text |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 40 及 48000 两档的高分辨率频谱为 0，缓存频谱为 16，未改变绘图像素。 | peak-waveform-bitmap |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 两份 MusicXML 的调号图与谱号一致，未写入的 clef2 返回 null。 | notation-outputs-bridge |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 仅对照更改下谱表前后的谱号输出。C++ 未写入 clef2，桥接均返回 null。 | midi-source-lower-clef-save |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 双成员池化 MIDI，文本第一槽 32 点，第二槽两端均为 0 点、0 字节。 | pooled-midi-second-slot |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 下谱表独立修改后，原生未写入 clef2，桥接返回 null。 | midi-source-lower-clef |
| `GetMediaItemTake_Source` | REAPER 宿主行为 | 重开后下谱表改动保留，原生仍未写入 clef2，桥接返回 null。 | midi-source-lower-clef-reopened |
| `GetPeaksBitmap` | REAPER 宿主行为 | 该波形样本带最小值时的像素和省略最小值时的空绘制。 | peak-waveform-mode |
| `GetPeaksBitmap` | REAPER 宿主行为 | 96 kHz FLAC 缓存波形，省略 min 两端均未绘制，提供 min 时均有像素改变。 | audio-cache-minima |
| `GetSubProjectFromSource` | REAPER 宿主行为 | 普通 WAV 源返回空工程，不含句柄过期校验。 | windows-audit-sdk-non-subproject-source |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 16 点波形，输出模式 1。频谱点数为 0，原生未写频谱字，桥接读回 0 字节。 | hires-spectral-parity |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 40 及 48000 两档的高分辨率频谱为 0，缓存频谱为 16，未改变绘图像素。 | peak-waveform-bitmap |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 96 kHz FLAC 读取 32 个峰值，高分辨率频谱两端均为 0 点。 | audio-cache-minima |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 核对两槽扩展输出。s 两槽均为 0，g、G 首槽均为 8 点，第二槽均为 0。 | windows-audit-evidence-hires-extra-slots |
| `LICE_ScaledBlit` | REAPER 宿主行为 | mode 低字节 6–239，缩放及带源 Alpha 的整数路径。234 个操作值共 468 次绘制，6×236 软件位图含边框的摘要与 C++ 同为 2444747141，改写 0 像素。 | probe-scaled-blit-reserved<br>windows-audit-scaled-blit-reserved |
| `MarkTrackItemsDirty` | REAPER 宿主行为 | 保存后的工程脏标志和状态计数两端均未改变。 | track-item-dirty-state |
| `MIDI_RefreshEditors` | REAPER 宿主行为 | 事件列表已提前更新，两端均未另触发重绘。 | MIDI_RefreshEditors |
| `MIDIEditor_GetMode` | REAPER 宿主行为 | 没有活动编辑器时的原生返回值，不含错误角色句柄。 | windows-audit-evidence-midi-editor-absent-MIDIEditor_GetMode |
| `MIDIEditor_GetTake` | REAPER 宿主行为 | 没有活动编辑器时的原生返回值，不含错误角色句柄。 | windows-audit-evidence-midi-editor-absent-MIDIEditor_GetTake |
| `MIDIEditor_OnCommand` | REAPER 宿主行为 | 没有活动编辑器时的原生返回值，不含错误角色句柄。 | windows-audit-evidence-midi-editor-absent-MIDIEditor_OnCommand |
| `projectconfig_var_addr` | REAPER 宿主行为 | 主轨静音渲染，两端均生成文件，插入数和字节数一致。未涵盖分轨。 | windows-audit-project-render-insertion-silence |
| `ReaperGetPitchShiftAPI` | REAPER 宿主行为 | 乘积边界、可省略的输出及状态值。quality=0 时状态为 0，上下界均为空。非空第三参数单列。 | windows-audit-evidence-pitch-products |
| `SendLocalOscMessage` | REAPER 宿主行为 | 原始 OSC 包的过去及未来 NTP 标签，两端即时和延后读回均为 0。仅核对该包，未验证定时调度。 | windows-audit-osc-wall-clock |
| `StartPreviewFade` | REAPER 宿主行为 | 已启动的旧版 PlayTrackPreview，两端均拒绝淡出。 | legacy-track-preview-fade |
| `StartPreviewFade` | REAPER 宿主行为 | 通过句柄请求旧版轨道预览淡出，两端均拒绝。 | legacy-track-preview-fade-handle |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 已测不相交裁剪的布尔读回值和像素数与 C++ 一致，仅限该构建。 | windows-audit-evidence-background-disjoint |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 已测不相交裁剪的布尔读回值和像素数与 C++ 一致，仅限该构建。 | windows-audit-evidence-background-sliced-disjoint |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 已测不相交裁剪的布尔读回值和像素数与 C++ 一致，仅限该构建。 | windows-audit-evidence-background-wide-disjoint |

## 未对齐的参数和模式

| API | 参数或模式 | 处理性质 | 限制来源 | 依据与边界 | 后续验收 |
| --- | --- | --- | --- | --- | --- |
| `get_config_var` | g_config_project<br>`name, szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | g_config_project 在 C++ 中地址非空、宽度为 0，与当前工程指针不同。缺少可解引用的公开布局，桥接拒绝读取。空返回另见 C++ 对照。 | 核实指针类型、可读范围及有效期后再转换。 |
| `GetColorThemeStruct` | 未公开的颜色主题结构字段<br>`szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 返回结构地址与 2912 字节总长，公开 SDK 缺 icontheme.h。 | 取得字段偏移、宽度及类型，按字段对照读回。 |
| `GetIconThemePointer` | 未知资源的返回类型和借用期<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 已核验的旋钮可复制。隔离主题中的箭头两端均为空，尚不能推定未知非空资源的类型与借用期。 | 核实非空资源的类型、布局和借用期，比较像素及切换主题后的副本。 |
| `GetIconThemePointerForDPI` | 未知资源的返回对象<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | C++ 直查箭头为空，不能推断非空资源的对象类型。 | 核实每类返回对象的布局、所有权和安全复制时机。 |
| `GetIconThemeStruct` | 未公开的图标主题结构字段<br>`szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 宿主返回 27456 字节总长，公开头文件不含该结构定义。 | 核实字段偏移、类型及成员指针生命周期。 |
| `GetMediaItemTake_Source` | 返回源的 BeginMidiWrite / 外部 MIDI | 保留保护 | ReaWebAPI 桥接限制 | 取得 take 源与调用托管方法分开判断。未转换的文件源不能直接进入写入会话。 | 用可写独立文件验证多块提交及失败回滚。可先显式转换为工程内源。 |
| `LICE_ScaledBlit` | 可见采样游标与混合算术边界<br>`srcx, srcy, srcw, srch, dstw, dsth, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 历史 extended-blend 对照中 out-of-bound-blend 在 C++ 改写 2 个像素，桥接返回 INVALID_ARGUMENT。后续新增支持范围见实测证据。 | 只复核仍被拒绝的定点运算和混合组合，比较像素及越界情况。 |
| `LICE_ThickFLine` | 超宽笔画的陡斜线、其他混合或缩放位图<br>`dest, x1, y1, x2, y2, wid, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 轴向、跨角及反向浅斜线有一致记录，绘制工作量仍有上限。 | 按裁剪后实际工作量对照像素、耗时及脚本累计预算。 |
| `PCM_Sink_CreateEx` | 编码器扩展配置与采样率、声道组合<br>`cfg, cfg_sz, nch, srate` | 边界待核、保留保护 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 完整 Vorbis 配置在 1.6 MHz 下未创建编码器。低采样率通过范围见原判定。 | 按编码器取得完整配置，比较创建、写入、关闭及重开后的实际文件。 |
| `PCM_Source_BuildPeaks` | 借用源超过 20 层 SECTION<br>`src` | 边界待核、保留保护 | ReaWebAPI 桥接限制、缺少验收条件 | 21、22 层 WAVE 在安装阶段超时，CAF 未完成准备，均未证明峰值构建失败。 | 分阶段验证安装、复制、构建和释放。 |
| `PCM_Source_BuildPeaks` | SECTION 包裹的 VIDEO、无可用音轨及其他借用实例<br>`src` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 已验证可复制且有音轨的非嵌套 VIDEO，任意原实例的借用期未确认。 | 核对音轨、源及副本身份和生命周期，验证构建取消及释放。 |
| `PlayTrackPreview2Ex` | 深层 SECTION 与含画面的 VIDEO 预览<br>`preview` | 边界待核、保留保护 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 23 层副本获准启动，但位置停在 0.125 秒且轨道电平为零。 | 分别核对源复制、播放进度、实际输出和停止释放。 |
| `PlayTrackPreview2Ex` | measure_align 大于 131072.5<br>`measure_align` | 边界待核 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 已有大值试验的起音早于构造的拍位边界。 | 比较相同拍位条件下的实际起音和播放位置。 |
| `plugin_getapi` | 独立扩展导出<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | SDK 别名可用地址和签名核对，独立地址无法表明调用约定。 | 核实 ABI、执行线程、返回值所有权及注销时机。 |
| `plugin_register` | hwnd_info 三参数非空 MSG<br>`name, infostruct` | 待补条件 | ReaWebAPI 桥接限制、REAPER 宿主行为、缺少验收条件 | SDK 触发过空 MSG，未复现非空消息调度。 | 捕获非空 MSG 的实际回调并确认调用线程和消息有效期。 |
| `plugin_register` | 其他注册键的载荷和回调<br>`name, infostruct` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 注册键不共享统一的载荷和线程约定。 | 逐键核对签名、宿主调度和注销契约。 |
| `projectconfig_var_addr` | 未知偏移、后台工程及未覆盖标志写入<br>`proj, idx` | 边界待核、待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | 活动工程 autoxfade 最低位已有对照。8 个渲染尾部及区间候选字段未返回偏移或宽度。 | 确认字段类型、偏移、生命周期和宿主写入副作用。 |
| `projectconfig_var_addr` | 写入工程速度与帧率的适用范围<br>`proj, idx` | 边界待核 | ReaWebAPI 桥接限制 | 已有对照限无速度标记的 projbpm 及已验证的帧率和时码。 | 核对速度标记、帧率边界、保存重开和撤销。 |
| `realloc_cmd_register_buf` | 跨文档清理注册缓冲<br>`ptr, ptr_size` | 保留保护 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 原生 clear 会清理全局栈后续注册，无法单独撤销外部条目。 | 需可隔离清理的 SDK 契约，验证其他文档的缓冲不受影响。 |
| `ReaperGetPitchShiftAPI` | 返回对象的扩展乘积查询第三参数非空 | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 公开 SDK 缺少该载荷的类型、长度和用途。 | 先确认扩展参数契约，再比较缓冲写入及边界。 |
| `ReaperGetPitchShiftAPI` | 返回对象超过 64 声道 | 待外部契约 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 算法声道上限查询返回 0，宿主未给出可用上限。 | 取得受支持声道范围，逐算法核对分配、处理和释放。 |
| `screenset_register` | 旧入口 void* 回调<br>`callbackFunc, param` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | 隔离窗口组保存及加载未触发旧回调，公开签名不足。 | 取得旧回调 ABI 并验证保存、加载及注销。可用 screenset_registerNew。 |
| `SendLocalOscMessage` | 原始 bundle 超过 64 层及托管非即时标签<br>`msg, msglen` | 边界待核、保留保护 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 65、96、128 层原始包均未触发静音。带时间标签的测试包在两端均无预期效果。 | 对照原始包的深度及时间调度，分开验证只接受标签 1 的即时模式。 |
| `WDL_VirtualWnd_ScaledBlitBG` | 裁剪、定点混合和透明度组合<br>`destx, desty, destw, desth, clipx, clipy, clipw, cliph, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 已验证的分片增益不覆盖所有裁剪与透明度组合。 | 按分片比较裁剪边界、混合像素和定点中间值。 |

## 另需确认的约定与条件

| API | 参数或模式 | 限制来源 | 观察 | 后续验收 |
| --- | --- | --- | --- | --- |
| `plugin_register` | file_in_project_ex2 另存重命名后的注销 | REAPER 宿主行为、缺少验收条件、尚待确认 | 原生另存已复制和通知，后续中断，注销键及回调存续未确认。 | 跟踪重命名后注销顺序、回调失效及工程关闭。 |
| `projectconfig_var_addr` | 跳过静音分轨与录音长度的实际效果 | REAPER 宿主行为、缺少验收条件 | 原生未产生分轨目标，主轨置零时两端均写文件。长度限值仅验证了播放。 | 建立实际分轨目标并观察跳过结果，补录音到达长度限值的对照。 |
| `WDL_VirtualWnd_ScaledBlitBG` | 布尔返回约定 | SDK 公开约定不足、尚待确认 | SDK 声明 bool，公开 WDL 实现为 void。像素一致不能证明布尔返回语义。 | 需可核验的宿主返回契约，独立对照返回值和绘制效果。 |

## 待证索引

按未结范围分组，具体参数见验收数据和 Excel 的「未结模式」。

- 布尔分支（33） `adjustZoom`、`ApplyNudge`、`CSurf_FlushUndo`、`CSurf_NumTracks`、`CSurf_OnArrow`、`CSurf_OnInputMonitorChangeEx`、`CSurf_OnRecArmChangeEx`、`CSurf_OnRecvPanChange`、`CSurf_OnRecvVolumeChange`、`CSurf_OnSendPanChange`、`CSurf_OnSendVolumeChange`、`CSurf_OnWidthChange`、`CSurf_OnWidthChangeEx`、`CSurf_TrackFromID`、`GetSelectedTrack2`、`GetSet_LoopTimeRange`、`GetSet_LoopTimeRange2`、`GoToMarker`、`GoToRegion`、`Help_Set`、`InsertTrackAtIndex`、`IsMediaExtension`、`Master_NormalizePlayRate`、`Master_NormalizeTempo`、`MIDIEditor_LastFocused_OnCommand`、`MoveEditCursor`、`SetAutomationMode`、`SetCurrentBPM`、`SetTrackUIPan`、`SetTrackUIVolume`、`SetTrackUIWidth`、`ThemeLayout_SetParameter`、`TrackCtl_SetToolTip`
- 对象归属与有效期（79） `AnyTrackSolo`、`CountAutomationItems`、`CountEnvelopePoints`、`CountMediaItems`、`CountSelectedMediaItems`、`CountSelectedTracks`、`CountTakeEnvelopes`、`CountTakes`、`CountTCPFXParms`、`CountTempoTimeSigMarkers`、`CountTrackEnvelopes`、`CountTrackMediaItems`、`FindTempoTimeSigMarker`、`GetCursorPositionEx`、`GetDisplayedMediaItemColor`、`GetDisplayedMediaItemColor2`、`GetEnvelopePointByTime`、`GetEnvelopeScalingMode`、`GetEnvelopeUIState`、`GetMediaItemNumTakes`、`GetMediaSourceNumChannels`、`GetMediaSourceSampleRate`、`GetNumRegionsOrMarkers`、`GetNumTakeMarkers`、`GetProjectLength`、`GetTakeName`、`GetTakeNumStretchMarkers`、`GetTrackAutomationMode`、`GetTrackColor`、`GetTrackDepth`、`GetTrackMIDINoteNameEx`、`GetTrackNumMediaItems`、`GetTrackNumSends`、`HasTrackMIDIProgramsEx`、`IsMediaItemSelected`、`IsProjectDirty`、`IsTrackSelected`、`Master_GetPlayRate`、`Master_GetPlayRateAtTime`、`MediaItemDescendsFromTrack`、`MIDI_GetPPQPos_EndOfMeasure`、`MIDI_GetPPQPos_StartOfMeasure`、`MIDI_GetPPQPosFromProjQN`、`MIDI_GetPPQPosFromProjTime`、`MIDI_GetProjQNFromPPQPos`、`MIDI_GetProjTimeFromPPQPos`、`SnapToGrid`、`TakeFX_GetChainVisible`、`TakeFX_GetCount`、`TakeFX_GetEnabled`、`TakeFX_GetFXGUID`、`TakeFX_GetNumParams`、`TakeFX_GetOffline`、`TakeFX_GetOpen`、`TakeFX_GetParamFromIdent`、`TakeFX_GetParamNormalized`、`TakeIsMIDI`、`TimeMap2_GetDividedBpmAtTime`、`TimeMap2_GetNextChangeTime`、`TimeMap2_QNToTime`、`TimeMap2_timeToQN`、`TimeMap_QNToTime_abs`、`TimeMap_timeToQN_abs`、`TrackFX_GetChainVisible`、`TrackFX_GetCount`、`TrackFX_GetEnabled`、`TrackFX_GetFXGUID`、`TrackFX_GetInstrument`、`TrackFX_GetNumParams`、`TrackFX_GetOffline`、`TrackFX_GetOpen`、`TrackFX_GetParamFromIdent`、`TrackFX_GetParamNormalized`、`TrackFX_GetRecChainVisible`、`TrackFX_GetRecCount`、`Undo_CanRedo2`、`Undo_CanUndo2`、`Undo_GetCurEntry`、`Undo_GetNumEntries`
- 有效参数、边界与返回结果（12） `APIExists`、`DB2SLIDER`、`GetToggleCommandState`、`GetToggleCommandStateEx`、`GetTrackMIDINoteName`、`HasTrackMIDIPrograms`、`parse_timestr`、`parsepanstr`、`SLIDER2DB`、`TimeMap_GetDividedBpmAtTime`、`TimeMap_QNToTime`、`TimeMap_timeToQN`
- 索引边界、对象归属与有效期（10） `CountEnvelopePointsEx`、`GetEnvelopePointByTimeEx`、`MIDI_EnumSelCC`、`MIDI_EnumSelEvts`、`MIDI_EnumSelNotes`、`MIDI_EnumSelTextSysexEvts`、`TrackFX_GetEQBandEnabled`、`Undo_GetEntryDesc`、`Undo_GetEntryTime`、`Undo_IsEntryAltTree`
- 输出与回写、对象归属与有效期（23） `CountProjectMarkers`、`Envelope_Evaluate`、`GetMediaSourceLength`、`GetProjectTimeSignature2`、`GetTrackMIDINoteRange`、`GetTrackUIMute`、`GetTrackUIVolPan`、`MIDI_CountEvts`、`TakeFX_GetIOSize`、`TakeFX_GetParam`、`TakeFX_GetParameterStepSizes`、`TakeFX_GetParamEx`、`TakeFX_GetPinMappings`、`TakeFX_GetPresetIndex`、`TimeMap_curFrameRate`、`TimeMap_GetMeasureInfo`、`TimeMap_GetTimeSigAtTime`、`TrackFX_GetIOSize`、`TrackFX_GetParam`、`TrackFX_GetParameterStepSizes`、`TrackFX_GetParamEx`、`TrackFX_GetPinMappings`、`TrackFX_GetPresetIndex`
- 布尔分支、对象归属与有效期（4） `CountSelectedTracks2`、`CSurf_TrackToID`、`GetProjectTimeOffset`、`IsTrackVisible`
- 输出与回写、模式值与标志组合（3） `EnumPitchShiftModes`、`GetPreferredDiskReadMode`、`GetPreferredDiskReadModePeak`
- 模式值与标志组合（5） `EnumPitchShiftSubModes`、`parse_timestr_len`、`parse_timestr_pos`、`ScaleFromEnvelopeMode`、`ScaleToEnvelopeMode`
- 输出与回写、索引边界（1） `EnumProjectMarkers`
- 输出与回写、索引边界、对象归属与有效期（17） `EnumProjectMarkers2`、`EnumProjectMarkers3`、`Envelope_GetParentTake`、`Envelope_GetParentTrack`、`GetEnvelopePoint`、`GetEnvelopePointEx`、`GetLastMarkerAndCurRegion`、`GetTCPFXParm`、`GetTempoTimeSigMarker`、`GetTrackReceiveUIMute`、`GetTrackReceiveUIVolPan`、`GetTrackSendUIMute`、`GetTrackSendUIVolPan`、`MIDI_GetCC`、`MIDI_GetCCShape`、`MIDI_GetNote`、`TrackFX_GetEQParam`
- 包络焦点与失焦后的最后有效上下文（1） `GetCursorContext2`
- 属性键与值类型、对象归属与有效期（1） `GetEnvelopeInfo_Value`
- 输出与回写（1） `GetProjectTimeSignature`
- 输出与回写、模式值与标志组合、对象归属与有效期（2） `GetTrackState`、`GetTrackUIPan`
- 移动视图及播放中定位（1） `SetEditCurPos`
- 指定工程时移动视图及播放中定位（1） `SetEditCurPos2`
- 区分轻量与完整布局调整（1） `TrackList_AdjustWindows`

## 专项用例

按证据记录计数。原生对照通过只确认原生路径。历史尝试保留原判，不计入当前缺口。

| 通过 | 桥接对齐 | 未对齐 | 缺验收条件 | 仅原生对照 | 历史记录 |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 3640 | 37 | 0 | 0 | 0 | 887 |

「逐项用例」保留原始执行路径及历史尝试。「实测证据」另含基线、固定样例和条件审查。未定位版本的记录仅作历史依据。宿主效果单列，未填表示没有独立登记。
