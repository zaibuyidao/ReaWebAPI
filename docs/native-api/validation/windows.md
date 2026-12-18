# Windows Native SDK 验收

[维护说明](README.md) · [验收数据](windows.json) · [三平台对照](comparison.md)

ReaWebAPI 0.3.10.17 · REAPER 7.86/Windows-x64 · SDK `61cc0d4ada1e`

| SDK API | 已对齐 | 未对齐 | 待证 | 声明参数 |
| ---: | ---: | ---: | ---: | ---: |
| 879 | 861 | 18 | 0 | 2554 |

原审查已对齐 861 项、未对齐 18 项、待证 0 项。保留 8263 条历史记录。固定样例不足以证明带参 API 的完整模式。

## 证据范围

样本数独立于整项结论。Excel「待证分支」按形参和无参接口的返回或效果列出补核目标。

| 统计范围 | 数量 |
| --- | ---: |
| 专项用例及历史尝试 | 6077 |
| 其中仅供追溯 | 1046 |
| 按名称与路径去重 | 4719 |
| 宿主效果记录 | 1209 |
| 有输入或输出样本的形参 | 2364 |
| 未定位样本的形参 | 190 |
| 有取值摘录的形参 | 2363 |
| 待证 API 的关联形参 | 0 |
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

未对齐 API 中，SDK 公开约定不足 12 项，REAPER 宿主行为 15 项，两者均涉及 10 项，涉及任一来源 17 项。来源可涉及已对齐的子项，不等同于外部缺陷或首要任务。

## 限制来源

有 C++ 直调一致记录的 API 共 479 项。桥接对齐只覆盖列出的调用范围。各来源按 API 去重，同一 API 可涉及多类来源。

| 限制来源 | 涉及 API | 判定依据 |
| --- | ---: | --- |
| ReaWebAPI 桥接限制 | 18 | 桥接预检、类型适配、对象或生命周期规则明确限制了部分模式。 |
| SDK 公开约定不足 | 12 | 公开声明未给出所需布局、签名、有效期或一致的返回约定。 |
| REAPER 宿主行为 | 42 | 记录原生实测结果，包括空值、未写入和无可见效果。不能据此推断宿主缺陷。 |
| 操作系统限制 | 0 | 仅限记录中的平台接口、文件语义或设备环境。 |
| 缺少验收条件 | 3 | 缺可用设备、工程场景、同条件双端记录或可观察的效果。 |
| 尚待确认 | 2 | 参数、模式或差异归因的证据不足。 |

## SDK、平台和宿主记录

下列记录用于确认约定和环境。单独出现时不计入桥接待修。

| API | 来源 | 处理性质 | 范围 | 依据 |
| --- | --- | --- | --- | --- |
| `LICE_ScaledBlit` | REAPER 宿主行为 | 宿主观察 | 可见采样游标与混合算术边界 | 历史 out-of-bound-blend 组合中 C++ 改写 2 个像素，当前安全范围须分组合复核。 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 宿主观察 | 编码器扩展配置与采样率、声道组合 | 完整 Vorbis 配置在 1.6 MHz 下未创建编码器。 999 Hz 64、128 声道与 800 Hz 96 声道的 Vorbis 以不同块长提交相同样本，C++ 直调解码摘要随块长变化。 1536000 Hz、255 声道直调未创建编码器。该组合的每秒双精度样本字节数也超过 INT32_MAX，桥接在调用前拒绝。 192001 Hz、129 声道可重开解码。另七组 256000 至 1536000 Hz 配置在 C++ 和桥接两端均未创建编码器。 四字节 vggo 在 1536000 Hz、129 声道时两端均未创建编码器。 四字节标记和完整配置的 5 组 1536001 至 4000000 Hz 请求均未创建编码器。两端空结果一致。 扩展采样率的 5 组多声道 MP3 请求均得到双声道写入器。3 组高采样率 FLAC 请求均未创建编码器。 完整对话框配置下，MP3 多声道请求仍报告双声道，FLAC 的 1536001、1600000、4000000 Hz 请求均返回空。 |
| `PCM_Source_BuildPeaks` | REAPER 宿主行为 | 宿主观察 | 超过十六层 SECTION 的 VIDEO、无有效音轨及其他借用实例 | 独立副本的同步释放耗时超过 31 秒。峰值构建完成且读回 8 个点，仅 C++ 直调。 REX 源模式 0 返回 0，释放独立副本后原源仍可读取 7 个峰值点（请求 8 个）。 一层 SECTION 的 REX 源模式 0 同样返回 0，释放副本后原源请求 8 点并返回 8 点。 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 宿主观察 | 超过 22 层的音频源与超过十六层 SECTION 的 VIDEO 预览 | 23 层副本启动后位置停在 0.125 秒，轨道电平为零。 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 宿主观察 | measure_align 大于 1048576.5 | 6 组多标签大对齐值下，两端首次检出电平均早于构造边界。回调 output_nch 为 0，设备报告 2 路。按设备通道计数取输出缓冲，峰值均为 0.03125。 切换工程后 524289、1048576、1048576.5 三组目标轨道与设备峰值均与 C++ 一致。首次电平观测差值小于 0.3 秒，未判定采样级对齐。 |
| `plugin_register` | REAPER 宿主行为 | 宿主观察 | file_in_project_ex2 另存重命名后的注销 | 另存已复制并发出重命名通知，后续试验中断，未确定注销行为。 |
| `plugin_register` | REAPER 宿主行为 | 宿主观察 | hwnd_info 三参数非空 MSG | 三参数 hwnd_info 仅观察到空 MSG。 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 宿主观察 | 未知偏移和未覆盖标志写入 | 网格显示在内存中切换 3326 和 3327。C++ 与桥接保存的 RPP 均记录 GRID 3198 和 3199。 动作 40771 改变 GROUPOVERRIDE 的第二个值，projgroupover 和 projgroupsel 均未随之改变。 锁定关闭时，原生动作 40573 会同时开启锁定，重复调用没有恢复原掩码。 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 宿主观察 | 写入工程速度与帧率的适用范围 | 仅写入帧率时，两端都未新增可撤销操作。撤销与重做均返回 0，读回值保持不变。保存重开恢复写入值。光标在 5 秒时 SetCurrentBPM 新增第三个标记，基础速度仍为 120 BPM。 10001 的三种帧率模式和 12000 的分数丢帧模式均先按 10000 限制有效基数，RPP 仍保存输入值。 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 宿主观察 | 跳过静音分轨与录音长度的实际效果 | 原生未生成分轨目标，主轨静音时两端均写文件。 |
| `realloc_cmd_register_buf` | REAPER 宿主行为 | 宿主观察 | 跨文档清理注册缓冲 | 原生 clear 会清理全局栈的后续注册，无法只撤销指定外部条目。 |
| `ReaperGetPitchShiftAPI` | REAPER 宿主行为 | 宿主观察 | 返回对象超过 64 声道 | 算法声道上限查询返回 0，未给出可用上限。 |
| `screenset_register` | REAPER 宿主行为 | 宿主观察 | 旧入口 void* 回调 | 隔离窗口组保存和加载未触发旧回调。 |
| `ReaperGetPitchShiftAPI` | REAPER 宿主行为 | 待外部契约 | 返回对象超过 64 声道 | 超过 64 声道须由算法提供可验证的声道范围，不能将查询返回 0 当作无限制。 |
| `get_config_var` | SDK 公开约定不足 | 待外部契约 | g_config_project | 待确认 g_config_project 的实际类型、长度和借用期。非空地址不能按工程指针读取。 |
| `GetColorThemeStruct` | SDK 公开约定不足 | 待外部契约 | 颜色主题后段未定型的 288 个位置 | 按公开成员声明或可独立验证的字段映射，确认余下位置的宽度、类型与有效期。SDK 按索引返回整数不能证明其为颜色。 |
| `GetIconThemePointer` | SDK 公开约定不足 | 待外部契约 | 未知资源的返回类型和借用期 | 未知资源缺少非空对象类型、复制时机和失效约定。 |
| `GetIconThemePointerForDPI` | SDK 公开约定不足 | 待外部契约 | 未知资源的返回对象 | 未知条目需要明确对象类型和借用期。空条目不代表已验证非空对象。 |
| `GetIconThemeStruct` | SDK 公开约定不足 | 待外部契约 | 未公开的图标主题结构字段 | 待取得图标结构成员布局和嵌套指针有效期。 |
| `PCM_Source_BuildPeaks` | SDK 公开约定不足 | 待外部契约 | 超过十六层 SECTION 的 VIDEO、无有效音轨及其他借用实例 | 任意借用源和无有效音轨的实例尚缺可核验的复制及释放依据。 |
| `plugin_getapi` | SDK 公开约定不足 | 待外部契约 | 独立扩展导出 | 独立导出需由提供者声明 ABI、线程、返回值归属和注销时机。 |
| `plugin_register` | SDK 公开约定不足 | 待外部契约 | 其他注册键的载荷和回调 | 按注册键取得载荷签名、线程要求和注销契约。 |
| `projectconfig_var_addr` | SDK 公开约定不足 | 待外部契约 | 未知偏移和未覆盖标志写入 | 未公开偏移或宽度的字段不可解引用。 |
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
| `EnumPitchShiftModes` | REAPER 宿主行为 | 模式 0–15、空名称、输出回写与终止值。0–15 返回 true，其中 1、3、4、5、12 的名称为空。16 返回 false。JS 传 null 分配输出槽，C++ 直接省略 strOut 则隔离进程异常退出。 | probe-sdk-params EnumPitchShiftModes<br>windows-audit-params-EnumPitchShiftModes |
| `EnumPitchShiftSubModes` | REAPER 宿主行为 | 16 个主模式的 16 位子模式范围、间断区间、空值边界和越界主模式。C++ 扫描 0–65535。17570 个有名槽位在两路径逐一匹配，另核对 47 个空值。模式 15 首个空值为 8576，9216 起还有 7 段，末个有效索引为 15743。 | probe-sdk-params EnumPitchShiftSubModes + PitchRanges<br>windows-audit-params-EnumPitchShiftSubModes |
| `EnumPitchShiftSubModes` | REAPER 宿主行为 | 模式 15 在首个空值以后还有 2688 个有名槽位。 | windows-0.3.10.14-parameters-02.json / PitchRanges<br>windows-audit-params-EnumPitchShiftSubModes-sparse |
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
| `GoToRegion` | REAPER 宿主行为 | 本工程中两端均连续播放至第二区域，未观察到第一区域结束时跳转。采样轨迹最大相邻步长小于 0.07 秒。 | windows-0.3.10.15-parameters-02.json / extra<br>windows-audit-params-GoToRegion-playing |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 16 点波形，输出模式 1。频谱点数为 0，原生未写频谱字，桥接读回 0 字节。 | hires-spectral-parity |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 40 及 48000 两档的高分辨率频谱为 0，缓存频谱为 16，未改变绘图像素。 | peak-waveform-bitmap |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 96 kHz FLAC 读取 32 个峰值，高分辨率频谱两端均为 0 点。 | audio-cache-minima |
| `HiresPeaksFromSource` | REAPER 宿主行为 | 核对两槽扩展输出。s 两槽均为 0，g、G 首槽均为 8 点，第二槽均为 0。 | windows-audit-evidence-hires-extra-slots |
| `InsertTrackAtIndex` | REAPER 宿主行为 | 带默认包络的插轨和索引边界。wantDefaults=true 时新轨包含 1 条默认包络，未加载默认 FX。三轨工程中索引 1 插入第二轨，99 和 −1 均追加。以新轨身份核对位置，并验证删除后恢复。 | probe-sdk-read InsertTrackAtIndex<br>windows-audit-params-InsertTrackAtIndex |
| `IsMediaExtension` | REAPER 宿主行为 | 媒体与其他扩展名。11 种输入分别比较 wantOthers 两值。WAV、MID 和 RPP 两种模式都为 true，TXT 两种都为 false，含点、空串和未知类型返回 false。 | probe-sdk-read IsMediaExtension<br>windows-audit-params-IsMediaExtension |
| `LICE_ScaledBlit` | REAPER 宿主行为 | mode 低字节 6–239，缩放及带源 Alpha 的整数路径。234 个操作值共 468 次绘制，6×236 软件位图含边框的摘要与 C++ 同为 2444747141，改写 0 像素。 | probe-scaled-blit-reserved<br>windows-audit-scaled-blit-reserved |
| `LICE_ScaledBlit` | REAPER 宿主行为 | 双线性缩放 0.25→0.5 倍，源 4×4。独立 Windows 系统位图。复制、加法和减淡各测 ±45000，改写像素数为 0、16、16、16、16、16。负增益复制时未写入像素。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-scaled-dpi64-128<br>windows-audit-bound-scaled-dpi64-128 |
| `LICE_ScaledBlit` | REAPER 宿主行为 | 双线性缩放 0.25→1.5 倍，源 4×4。独立 Windows 系统位图。复制、加法和减淡各测 ±45000，改写像素数为 0、156、156、156、156、156。负增益复制时未写入像素。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-scaled-dpi64-384<br>windows-audit-bound-scaled-dpi64-384 |
| `LICE_ScaledBlit` | REAPER 宿主行为 | 双线性缩放 0.25→0.5 倍，源 4×4。独立 Windows 系统位图。复制、加法和减淡各测 ±45000，改写像素数为 0、16、16、16、16、16。负增益复制时未写入像素。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-scaled-dpi64-128<br>windows-audit-bound-scaled-dpi64-128 |
| `LICE_ScaledBlit` | REAPER 宿主行为 | 双线性缩放 0.25→1.5 倍，源 4×4。独立 Windows 系统位图。复制、加法和减淡各测 ±45000，改写像素数为 0、156、156、156、156、156。负增益复制时未写入像素。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-scaled-dpi64-384<br>windows-audit-bound-scaled-dpi64-384 |
| `LICE_ScaledBlit` | REAPER 宿主行为 | 双线性缩放 0.125→0.5 倍，源 8×8。独立 Windows 系统位图。复制、加法和减淡各测 ±45000，改写像素数为 0、16、16、16、16、16。负增益复制时未写入像素。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-scaled-eight-dpi32-128<br>windows-audit-bound-scaled-eight-dpi32-128 |
| `LICE_ScaledBlit` | REAPER 宿主行为 | 双线性缩放 0.125→1.5 倍，源 8×8。独立 Windows 系统位图。复制、加法和减淡各测 ±45000，改写像素数为 0、156、156、156、156、156。负增益复制时未写入像素。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-scaled-eight-dpi32-384<br>windows-audit-bound-scaled-eight-dpi32-384 |
| `LICE_ScaledBlit` | REAPER 宿主行为 | 双线性缩放 0.125→0.5 倍，源 8×8。独立 Windows 系统位图。复制、加法和减淡各测 ±45000，改写像素数为 0、16、16、16、16、16。负增益复制时未写入像素。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-scaled-eight-dpi32-128<br>windows-audit-bound-scaled-eight-dpi32-128 |
| `LICE_ScaledBlit` | REAPER 宿主行为 | 双线性缩放 0.125→1.5 倍，源 8×8。独立 Windows 系统位图。复制、加法和减淡各测 ±45000，改写像素数为 0、156、156、156、156、156。负增益复制时未写入像素。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-scaled-eight-dpi32-384<br>windows-audit-bound-scaled-eight-dpi32-384 |
| `MarkTrackItemsDirty` | REAPER 宿主行为 | 保存后的工程脏标志和状态计数两端均未改变。 | track-item-dirty-state |
| `Master_GetPlayRateAtTime` | REAPER 宿主行为 | 工程重开并核实包络点后，停止时五点均为 1，播放时依次为 1、0.625、0.625、1.75、1.75。 | windows-0.3.10.15-parameters-02.json / extra<br>windows-audit-params-Master_GetPlayRateAtTime-envelope |
| `MIDI_RefreshEditors` | REAPER 宿主行为 | 事件列表已提前更新，两端均未另触发重绘。 | MIDI_RefreshEditors |
| `MIDIEditor_GetMode` | REAPER 宿主行为 | 没有活动编辑器时的原生返回值，不含错误角色句柄。 | windows-audit-evidence-midi-editor-absent-MIDIEditor_GetMode |
| `MIDIEditor_GetTake` | REAPER 宿主行为 | 没有活动编辑器时的原生返回值，不含错误角色句柄。 | windows-audit-evidence-midi-editor-absent-MIDIEditor_GetTake |
| `MIDIEditor_OnCommand` | REAPER 宿主行为 | 没有活动编辑器时的原生返回值，不含错误角色句柄。 | windows-audit-evidence-midi-editor-absent-MIDIEditor_OnCommand |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | Vorbis 999 Hz × 64 声道，每块 64 帧。重开后解码为 999 Hz、64 声道，读取 256 帧，采样摘要 1035066284，峰值文件 282922 字节。同块长的解码摘要和峰值文件大小与 C++ 相同。同一输入按 64 帧和 256 帧写入时，两端均随块长改变解码摘要。 | windows-0.3.10.15-boundaries-03.json / cases / windows-bound-blocks-call / windows-audit-bound-vorbis-999-64-chunks<br>windows-audit-bound-vorbis-999-64-chunks |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | Vorbis 800 Hz × 96 声道，每块 64 帧。重开后解码为 800 Hz、96 声道，读取 256 帧，采样摘要 271404875，峰值文件 434346 字节。同块长的解码摘要和峰值文件大小与 C++ 相同。同一输入按 64 帧和 256 帧写入时，两端均随块长改变解码摘要。 | windows-0.3.10.15-boundaries-03.json / cases / windows-bound-blocks-call / windows-audit-bound-vorbis-800-96-chunks<br>windows-audit-bound-vorbis-800-96-chunks |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | Vorbis 999 Hz × 128 声道，每块 64 帧。重开后解码为 999 Hz、128 声道，读取 256 帧，采样摘要 4052787067，峰值文件 565802 字节。同块长的解码摘要和峰值文件大小与 C++ 相同。同一输入按 64 帧和 256 帧写入时，两端均随块长改变解码摘要。 | windows-0.3.10.15-boundaries-03.json / cases / windows-bound-blocks-call / windows-audit-bound-vorbis-999-128-chunks<br>windows-audit-bound-vorbis-999-128-chunks |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | Vorbis 999 Hz × 64 声道，每块 64 帧。重开后解码为 999 Hz、64 声道，读取 256 帧，采样摘要 1035066284，峰值文件 282922 字节。同块长的解码摘要和峰值文件大小与 C++ 相同。同一输入按 64 帧和 256 帧写入时，两端均随块长改变解码摘要。 | windows-0.3.10.15-boundaries-03.json / cases / windows-bound-blocks-run / windows-audit-bound-vorbis-999-64-chunks<br>windows-audit-bound-vorbis-999-64-chunks |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | Vorbis 800 Hz × 96 声道，每块 64 帧。重开后解码为 800 Hz、96 声道，读取 256 帧，采样摘要 271404875，峰值文件 434346 字节。同块长的解码摘要和峰值文件大小与 C++ 相同。同一输入按 64 帧和 256 帧写入时，两端均随块长改变解码摘要。 | windows-0.3.10.15-boundaries-03.json / cases / windows-bound-blocks-run / windows-audit-bound-vorbis-800-96-chunks<br>windows-audit-bound-vorbis-800-96-chunks |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | Vorbis 999 Hz × 128 声道，每块 64 帧。重开后解码为 999 Hz、128 声道，读取 256 帧，采样摘要 4052787067，峰值文件 565802 字节。同块长的解码摘要和峰值文件大小与 C++ 相同。同一输入按 64 帧和 256 帧写入时，两端均随块长改变解码摘要。 | windows-0.3.10.15-boundaries-03.json / cases / windows-bound-blocks-run / windows-audit-bound-vorbis-999-128-chunks<br>windows-audit-bound-vorbis-999-128-chunks |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 256000 Hz × 160 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-call / windows-audit-bound-vorbis-256000-160<br>windows-audit-bound-vorbis-256000-160 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 384000 Hz × 192 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-call / windows-audit-bound-vorbis-384000-192<br>windows-audit-bound-vorbis-384000-192 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 512000 Hz × 224 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-call / windows-audit-bound-vorbis-512000-224<br>windows-audit-bound-vorbis-512000-224 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 768000 Hz × 255 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-call / windows-audit-bound-vorbis-768000-255<br>windows-audit-bound-vorbis-768000-255 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 1000000 Hz × 255 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-call / windows-audit-bound-vorbis-1000000-255<br>windows-audit-bound-vorbis-1000000-255 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 1048576 Hz × 255 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-call / windows-audit-bound-vorbis-1048576-255<br>windows-audit-bound-vorbis-1048576-255 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 1536000 Hz × 129 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-call / windows-audit-bound-vorbis-1536000-129<br>windows-audit-bound-vorbis-1536000-129 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 256000 Hz × 160 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-run / windows-audit-bound-vorbis-256000-160<br>windows-audit-bound-vorbis-256000-160 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 384000 Hz × 192 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-run / windows-audit-bound-vorbis-384000-192<br>windows-audit-bound-vorbis-384000-192 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 512000 Hz × 224 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-run / windows-audit-bound-vorbis-512000-224<br>windows-audit-bound-vorbis-512000-224 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 768000 Hz × 255 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-run / windows-audit-bound-vorbis-768000-255<br>windows-audit-bound-vorbis-768000-255 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 1000000 Hz × 255 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-run / windows-audit-bound-vorbis-1000000-255<br>windows-audit-bound-vorbis-1000000-255 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 1048576 Hz × 255 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-run / windows-audit-bound-vorbis-1048576-255<br>windows-audit-bound-vorbis-1048576-255 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 1536000 Hz × 129 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-paired-run / windows-audit-bound-vorbis-1536000-129<br>windows-audit-bound-vorbis-1536000-129 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 四字节 Vorbis 标记 1536000 Hz × 129 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-extended-call / windows-audit-bound-vorbis-tag-1536000-129<br>windows-audit-bound-vorbis-tag-1536000-129 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 四字节 Vorbis 标记 1536000 Hz × 129 声道。原生未创建可写编码器，未得到音频或峰值文件。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-extended-run / windows-audit-bound-vorbis-tag-1536000-129<br>windows-audit-bound-vorbis-tag-1536000-129 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 四字节 Vorbis 标记 1536001 Hz × 8 声道。原生未创建编码器。未验证编码或解码。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-vorbis-tag-1536001-8<br>windows-audit-bound-vorbis-tag-1536001-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 四字节 Vorbis 标记 2000000 Hz × 32 声道。原生未创建编码器。未验证编码或解码。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-vorbis-tag-2000000-32<br>windows-audit-bound-vorbis-tag-2000000-32 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 四字节 Vorbis 标记 4000000 Hz × 1 声道。原生未创建编码器。未验证编码或解码。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-vorbis-tag-4000000-1<br>windows-audit-bound-vorbis-tag-4000000-1 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 2000000 Hz × 96 声道。原生未创建编码器。未验证编码或解码。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-vorbis-2000000-96<br>windows-audit-bound-vorbis-2000000-96 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 4000000 Hz × 2 声道。原生未创建编码器。未验证编码或解码。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-vorbis-4000000-2<br>windows-audit-bound-vorbis-4000000-2 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 四字节 Vorbis 标记 1536001 Hz × 8 声道。原生未创建编码器。未验证编码或解码。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-vorbis-tag-1536001-8<br>windows-audit-bound-vorbis-tag-1536001-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 四字节 Vorbis 标记 2000000 Hz × 32 声道。原生未创建编码器。未验证编码或解码。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-vorbis-tag-2000000-32<br>windows-audit-bound-vorbis-tag-2000000-32 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 四字节 Vorbis 标记 4000000 Hz × 1 声道。原生未创建编码器。未验证编码或解码。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-vorbis-tag-4000000-1<br>windows-audit-bound-vorbis-tag-4000000-1 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 2000000 Hz × 96 声道。原生未创建编码器。未验证编码或解码。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-vorbis-2000000-96<br>windows-audit-bound-vorbis-2000000-96 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | 完整 Vorbis 配置 4000000 Hz × 2 声道。原生未创建编码器。未验证编码或解码。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-vorbis-4000000-2<br>windows-audit-bound-vorbis-4000000-2 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 四字节标记 800 Hz × 3 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 335757517，峰值文件 13482 字节。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-mp3-800-3<br>windows-audit-bound-mp3-800-3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 四字节标记 800 Hz × 6 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 335757517，峰值文件 13482 字节。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-mp3-800-6<br>windows-audit-bound-mp3-800-6 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 四字节标记 999 Hz × 8 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 3756029649，峰值文件 10802 字节。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-mp3-999-8<br>windows-audit-bound-mp3-999-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 四字节标记 1600000 Hz × 3 声道。写入器报告 2 声道。重开解码 48000 Hz、2 声道，256 帧摘要 1248445946，峰值文件 482 字节。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-mp3-1600000-3<br>windows-audit-bound-mp3-1600000-3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 四字节标记 1600000 Hz × 6 声道。写入器报告 2 声道。重开解码 24000 Hz、2 声道，256 帧摘要 3300991449，峰值文件 482 字节。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-mp3-1600000-6<br>windows-audit-bound-mp3-1600000-6 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 四字节标记 1536001 Hz × 1 声道。原生未创建编码器，未验证编码或解码。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-flac-1536001-1<br>windows-audit-bound-flac-1536001-1 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 四字节标记 1600000 Hz × 2 声道。原生未创建编码器，未验证编码或解码。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-flac-1600000-2<br>windows-audit-bound-flac-1600000-2 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 四字节标记 4000000 Hz × 8 声道。原生未创建编码器，未验证编码或解码。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-flac-4000000-8<br>windows-audit-bound-flac-4000000-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 四字节标记 800 Hz × 3 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 335757517，峰值文件 13482 字节。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-mp3-800-3<br>windows-audit-bound-mp3-800-3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 四字节标记 800 Hz × 6 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 335757517，峰值文件 13482 字节。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-mp3-800-6<br>windows-audit-bound-mp3-800-6 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 四字节标记 999 Hz × 8 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 3756029649，峰值文件 10802 字节。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-mp3-999-8<br>windows-audit-bound-mp3-999-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 四字节标记 1600000 Hz × 3 声道。写入器报告 2 声道。重开解码 48000 Hz、2 声道，256 帧摘要 1248445946，峰值文件 482 字节。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-mp3-1600000-3<br>windows-audit-bound-mp3-1600000-3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 四字节标记 1600000 Hz × 6 声道。写入器报告 2 声道。重开解码 24000 Hz、2 声道，256 帧摘要 3300991449，峰值文件 482 字节。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-mp3-1600000-6<br>windows-audit-bound-mp3-1600000-6 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 四字节标记 1536001 Hz × 1 声道。原生未创建编码器，未验证编码或解码。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-flac-1536001-1<br>windows-audit-bound-flac-1536001-1 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 四字节标记 1600000 Hz × 2 声道。原生未创建编码器，未验证编码或解码。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-flac-1600000-2<br>windows-audit-bound-flac-1600000-2 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 四字节标记 4000000 Hz × 8 声道。原生未创建编码器，未验证编码或解码。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-flac-4000000-8<br>windows-audit-bound-flac-4000000-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 宿主完整配置 800 Hz × 3 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 335757517，峰值文件 13482 字节。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-finish-run / windows-audit-bound-mp3-full-800-3<br>windows-audit-bound-mp3-full-800-3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 宿主完整配置 800 Hz × 6 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 335757517，峰值文件 13482 字节。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-finish-run / windows-audit-bound-mp3-full-800-6<br>windows-audit-bound-mp3-full-800-6 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 宿主完整配置 999 Hz × 8 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 3756029649，峰值文件 10802 字节。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-finish-run / windows-audit-bound-mp3-full-999-8<br>windows-audit-bound-mp3-full-999-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 宿主完整配置 1600000 Hz × 3 声道。写入器报告 2 声道。重开解码 48000 Hz、2 声道，256 帧摘要 1248445946，峰值文件 482 字节。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-finish-run / windows-audit-bound-mp3-full-1600000-3<br>windows-audit-bound-mp3-full-1600000-3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 宿主完整配置 1600000 Hz × 6 声道。写入器报告 2 声道。重开解码 24000 Hz、2 声道，256 帧摘要 3300991449，峰值文件 482 字节。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-finish-run / windows-audit-bound-mp3-full-1600000-6<br>windows-audit-bound-mp3-full-1600000-6 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 宿主完整配置 1536001 Hz × 1 声道。C++ 工厂未创建编码器，未验证编码或解码。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-finish-run / windows-audit-bound-flac-full-1536001-1<br>windows-audit-bound-flac-full-1536001-1 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 宿主完整配置 1600000 Hz × 2 声道。C++ 工厂未创建编码器，未验证编码或解码。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-finish-run / windows-audit-bound-flac-full-1600000-2<br>windows-audit-bound-flac-full-1600000-2 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 宿主完整配置 4000000 Hz × 8 声道。C++ 工厂未创建编码器，未验证编码或解码。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-finish-run / windows-audit-bound-flac-full-4000000-8<br>windows-audit-bound-flac-full-4000000-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 宿主完整配置 800 Hz × 3 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 335757517，峰值文件 13482 字节。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-pairs-call / windows-audit-bound-mp3-full-800-3<br>windows-audit-bound-mp3-full-800-3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 宿主完整配置 800 Hz × 6 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 335757517，峰值文件 13482 字节。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-pairs-call / windows-audit-bound-mp3-full-800-6<br>windows-audit-bound-mp3-full-800-6 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 宿主完整配置 999 Hz × 8 声道。写入器报告 2 声道。重开解码 8000 Hz、2 声道，256 帧摘要 3756029649，峰值文件 10802 字节。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-pairs-call / windows-audit-bound-mp3-full-999-8<br>windows-audit-bound-mp3-full-999-8 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 宿主完整配置 1600000 Hz × 3 声道。写入器报告 2 声道。重开解码 48000 Hz、2 声道，256 帧摘要 1248445946，峰值文件 482 字节。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-pairs-call / windows-audit-bound-mp3-full-1600000-3<br>windows-audit-bound-mp3-full-1600000-3 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | MP3 宿主完整配置 1600000 Hz × 6 声道。写入器报告 2 声道。重开解码 24000 Hz、2 声道，256 帧摘要 3300991449，峰值文件 482 字节。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-pairs-call / windows-audit-bound-mp3-full-1600000-6<br>windows-audit-bound-mp3-full-1600000-6 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 宿主完整配置 1536001 Hz × 1 声道。C++ 工厂未创建编码器，未验证编码或解码。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-pairs-call / windows-audit-bound-flac-full-1536001-1<br>windows-audit-bound-flac-full-1536001-1 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 宿主完整配置 1600000 Hz × 2 声道。C++ 工厂未创建编码器，未验证编码或解码。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-pairs-call / windows-audit-bound-flac-full-1600000-2<br>windows-audit-bound-flac-full-1600000-2 |
| `PCM_Sink_CreateEx` | REAPER 宿主行为 | FLAC 宿主完整配置 4000000 Hz × 8 声道。C++ 工厂未创建编码器，未验证编码或解码。 | windows-0.3.10.17-boundaries-01.json / cases / windows-bound-pairs-call / windows-audit-bound-flac-full-4000000-8<br>windows-audit-bound-flac-full-4000000-8 |
| `PCM_Source_BuildPeaks` | REAPER 宿主行为 | 借用文件型 REX 源的峰值请求。独立副本模式 0 返回 0，无需继续构建。释放副本后对原源请求 8 点，返回 7 点，最大 0.353149，最小 −0.295654。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-rex-peaks<br>windows-audit-bound-rex-peaks |
| `PCM_Source_BuildPeaks` | REAPER 宿主行为 | 借用文件型 REX 源的峰值请求。独立副本模式 0 返回 0，无需继续构建。释放副本后对原源请求 8 点，返回 7 点，最大 0.353149，最小 −0.295654。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-rex-peaks<br>windows-audit-bound-rex-peaks |
| `PCM_Source_BuildPeaks` | REAPER 宿主行为 | 单层 SECTION 的文件型 REX 源 · 峰值请求。独立副本模式 0 返回 0，无需继续构建。释放副本后对原源请求 8 点，返回 8 点，最大 0.353149，最小 −0.295654。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-call / windows-audit-bound-rex-section-peaks<br>windows-audit-bound-rex-section-peaks |
| `PCM_Source_BuildPeaks` | REAPER 宿主行为 | 单层 SECTION 的文件型 REX 源 · 峰值请求。独立副本模式 0 返回 0，无需继续构建。释放副本后对原源请求 8 点，返回 8 点，最大 0.353149，最小 −0.295654。 | windows-0.3.10.15-boundaries-09.json / cases / windows-bound-pairs-run / windows-audit-bound-rex-section-peaks<br>windows-audit-bound-rex-section-peaks |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 轨道预览对齐值 262144。C++ 首次检出电平时工程位置 26213.022 秒，早于构造边界 26214.400 秒。桥接在 26212.882 秒检出，峰值 0.031249。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-align-call / windows-audit-bound-align-262144<br>windows-audit-bound-align-262144 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 轨道预览对齐值 262144.25。C++ 首次检出电平时工程位置 26213.070 秒，早于构造边界 26214.425 秒。桥接在 26212.930 秒检出，峰值 0.031249。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-align-call / windows-audit-bound-align-262144.25<br>windows-audit-bound-align-262144.25 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 轨道预览对齐值 131072.75。C++ 首次检出电平时工程位置 13105.873 秒，早于构造边界 13107.275 秒。桥接在 13105.780 秒检出，峰值 0.031249。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-align-run / windows-audit-bound-align-131072.75<br>windows-audit-bound-align-131072.75 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 轨道预览对齐值 262144。C++ 首次检出电平时工程位置 26212.998 秒，早于构造边界 26214.400 秒。桥接在 26212.905 秒检出，峰值 0.031249。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-align-run / windows-audit-bound-align-262144<br>windows-audit-bound-align-262144 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 轨道预览对齐值 262144.25。C++ 首次检出电平时工程位置 26213.023 秒，早于构造边界 26214.425 秒。桥接在 26212.861 秒检出，峰值 0.031249。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-align-run / windows-audit-bound-align-262144.25<br>windows-audit-bound-align-262144.25 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 轨道预览对齐值 131072.75。C++ 首次检出电平时工程位置 13105.873 秒，早于构造边界 13107.275 秒。桥接在 13105.780 秒检出，峰值 0.031249。 | windows-0.3.10.15-boundaries-06.json / cases / windows-bound-retry-call / windows-audit-bound-align-131072.75<br>windows-audit-bound-align-131072.75 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 262144.5。C++ 首次检出电平时工程位置 26213.041 秒，早于构造边界 26214.450 秒。桥接在 26212.881 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-extended-call / windows-audit-bound-tabs-align-262144.5<br>windows-audit-bound-tabs-align-262144.5 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 524288。C++ 首次检出电平时工程位置 52427.381 秒，早于构造边界 52428.800 秒。桥接在 52427.263 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-extended-call / windows-audit-bound-tabs-align-524288<br>windows-audit-bound-tabs-align-524288 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 524288.5。C++ 首次检出电平时工程位置 52427.463 秒，早于构造边界 52428.850 秒。桥接在 52427.313 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-extended-call / windows-audit-bound-tabs-align-524288.5<br>windows-audit-bound-tabs-align-524288.5 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 262144.5。C++ 首次检出电平时工程位置 26213.052 秒，早于构造边界 26214.450 秒。桥接在 26212.892 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-extended-run / windows-audit-bound-tabs-align-262144.5<br>windows-audit-bound-tabs-align-262144.5 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 524288。C++ 首次检出电平时工程位置 52427.381 秒，早于构造边界 52428.800 秒。桥接在 52427.274 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-extended-run / windows-audit-bound-tabs-align-524288<br>windows-audit-bound-tabs-align-524288 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 524288.5。C++ 首次检出电平时工程位置 52427.441 秒，早于构造边界 52428.850 秒。桥接在 52427.281 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-extended-run / windows-audit-bound-tabs-align-524288.5<br>windows-audit-bound-tabs-align-524288.5 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 131072.75。C++ 首次检出电平时工程位置 13105.888 秒，早于构造边界 13107.275 秒。桥接在 13105.728 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-output-call / windows-audit-bound-tabs-align-131072.75<br>windows-audit-bound-tabs-align-131072.75 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 262144。C++ 首次检出电平时工程位置 26213.013 秒，早于构造边界 26214.400 秒。桥接在 26212.874 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-output-call / windows-audit-bound-tabs-align-262144<br>windows-audit-bound-tabs-align-262144 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 262144.25。C++ 首次检出电平时工程位置 26213.006 秒，早于构造边界 26214.425 秒。桥接在 26212.856 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-output-call / windows-audit-bound-tabs-align-262144.25<br>windows-audit-bound-tabs-align-262144.25 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 131072.75。C++ 首次检出电平时工程位置 13105.866 秒，早于构造边界 13107.275 秒。桥接在 13105.706 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-output-run / windows-audit-bound-tabs-align-131072.75<br>windows-audit-bound-tabs-align-131072.75 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 262144。C++ 首次检出电平时工程位置 26212.991 秒，早于构造边界 26214.400 秒。桥接在 26212.885 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-output-run / windows-audit-bound-tabs-align-262144<br>windows-audit-bound-tabs-align-262144 |
| `PlayTrackPreview2Ex` | REAPER 宿主行为 | 多标签轨道预览对齐值 262144.25。C++ 首次检出电平时工程位置 26213.016 秒，早于构造边界 26214.425 秒。桥接在 26212.856 秒检出，峰值 0.031250。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-output-run / windows-audit-bound-tabs-align-262144.25<br>windows-audit-bound-tabs-align-262144.25 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 主轨静音渲染，两端均生成文件，插入数和字节数一致。未涵盖分轨。 | windows-audit-project-render-insertion-silence |
| `projectconfig_var_addr` | REAPER 宿主行为 | 基准帧率保存重开及独立撤销。1199 丢帧和 1002 非丢帧的字段、时码、撤销与重做结果均与 C++ 相同。仅写入帧率时，两端都未新增可撤销操作。撤销与重做均返回 0，读回值保持不变。保存重开恢复写入值。 | windows-0.3.10.15-boundaries-01.json / cases / windows-audit-bound-clock-history<br>windows-audit-bound-clock-history |
| `projectconfig_var_addr` | REAPER 宿主行为 | 阶跃速度图的基础速度。停播且编辑光标在零点时，将 120 BPM 改为 142.5 BPM。两处速度标记和工程起点后 8 拍的位置 3.368421 秒均与 C++ 一致。 | windows-0.3.10.15-boundaries-02.json / cases / windows-audit-bound-tempo-map<br>windows-audit-bound-tempo-map |
| `projectconfig_var_addr` | REAPER 宿主行为 | 阶跃速度图的非零编辑光标。光标分别置于 1.25、5 秒，首标记由 120 改为 142.5 BPM，保留拍号、阶跃和第二标记的 90 BPM。光标拍位不变，秒数随速度图改变。 | windows-0.3.10.15-boundaries-04.json / cases / windows-bound-paired-call / windows-audit-bound-tempo-cursor<br>windows-audit-bound-tempo-cursor |
| `projectconfig_var_addr` | REAPER 宿主行为 | 线性渐变速度图的非零编辑光标。光标分别置于 1.25、5 秒，首标记由 120 改为 142.5 BPM，保留拍号、线性渐变和第二标记的 90 BPM。光标拍位不变，秒数随速度图改变。 | windows-0.3.10.15-boundaries-04.json / cases / windows-bound-paired-call / windows-audit-bound-tempo-cursor-ramp<br>windows-audit-bound-tempo-cursor-ramp |
| `projectconfig_var_addr` | REAPER 宿主行为 | 阶跃速度图的非零编辑光标。光标分别置于 1.25、5 秒，首标记由 120 改为 142.5 BPM，保留拍号、阶跃和第二标记的 90 BPM。光标拍位不变，秒数随速度图改变。 | windows-0.3.10.15-boundaries-04.json / cases / windows-bound-paired-run / windows-audit-bound-tempo-cursor<br>windows-audit-bound-tempo-cursor |
| `projectconfig_var_addr` | REAPER 宿主行为 | 线性渐变速度图的非零编辑光标。光标分别置于 1.25、5 秒，首标记由 120 改为 142.5 BPM，保留拍号、线性渐变和第二标记的 90 BPM。光标拍位不变，秒数随速度图改变。 | windows-0.3.10.15-boundaries-04.json / cases / windows-bound-paired-run / windows-audit-bound-tempo-cursor-ramp<br>windows-audit-bound-tempo-cursor-ramp |
| `projectconfig_var_addr` | REAPER 宿主行为 | 9601 和 9999 各一组，10000 三组。实际帧率、时码和工程文件一致。 | windows-0.3.10.15-boundaries-05.json / cases / windows-bound-paired-call / windows-audit-bound-clock-ultra<br>windows-audit-bound-clock-ultra |
| `projectconfig_var_addr` | REAPER 宿主行为 | 9601 和 9999 各一组，10000 三组。实际帧率、时码和工程文件一致。 | windows-0.3.10.15-boundaries-05.json / cases / windows-bound-paired-run / windows-audit-bound-clock-ultra<br>windows-audit-bound-clock-ultra |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的网格线显示。C++ 动作 40145 切换 projshowgrid 的最低位，3327→3326→3327。另一标签的标志不变。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-tabs-call / windows-audit-bound-grid-0<br>windows-audit-bound-grid-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的网格线显示。C++ 动作 40145 切换 projshowgrid 的最低位，3327→3326→3327。另一标签的标志不变。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-tabs-call / windows-audit-bound-grid-1<br>windows-audit-bound-grid-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的网格线显示。C++ 动作 40145 切换 projshowgrid 的最低位，3327→3326→3327。另一标签的标志不变。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-tabs-run / windows-audit-bound-grid-0<br>windows-audit-bound-grid-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的网格线显示。C++ 动作 40145 切换 projshowgrid 的最低位，3327→3326→3327。另一标签的标志不变。 | windows-0.3.10.15-boundaries-07.json / cases / windows-bound-tabs-run / windows-audit-bound-grid-1<br>windows-audit-bound-grid-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的媒体项分组。C++ 动作 1156，projgroupover 0→1→0。RPP 保存为 GROUPOVERRIDE 1 0 0 0 和 GROUPOVERRIDE 0 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-grid-item-0<br>windows-audit-bound-grid-item-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的媒体项分组。C++ 动作 1156，projgroupover 0→1→0。RPP 保存为 GROUPOVERRIDE 1 0 0 0 和 GROUPOVERRIDE 0 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-grid-item-1<br>windows-audit-bound-grid-item-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的锁定。C++ 动作 1135，projsellock 1→16385→1。RPP 保存为 LOCK 16385 和 LOCK 1。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-grid-lock-0<br>windows-audit-bound-grid-lock-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的锁定。C++ 动作 1135，projsellock 1→16385→1。RPP 保存为 LOCK 16385 和 LOCK 1。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-grid-lock-1<br>windows-audit-bound-grid-lock-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的帧网格。C++ 动作 41885，projgridframe 0→1→0。RPP 保存为 GRID 3199 8 1 8 1 0 1 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-grid-frame-0<br>windows-audit-bound-grid-frame-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的帧网格。C++ 动作 41885，projgridframe 0→1→0。RPP 保存为 GRID 3199 8 1 8 1 0 1 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-grid-frame-1<br>windows-audit-bound-grid-frame-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的小节网格。C++ 动作 40725，projgridframe 0→64→0。RPP 保存为 GRID 3199 8 1 8 1 0 64 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-grid-measure-0<br>windows-audit-bound-grid-measure-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的小节网格。C++ 动作 40725，projgridframe 0→64→0。RPP 保存为 GRID 3199 8 1 8 1 0 64 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-grid-measure-1<br>windows-audit-bound-grid-measure-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的摇摆网格。C++ 动作 42304，projgridframe 0→8→0。RPP 保存为 GRID 3199 8 1 8 1 0 8 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-grid-swing-0<br>windows-audit-bound-grid-swing-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的摇摆网格。C++ 动作 42304，projgridframe 0→8→0。RPP 保存为 GRID 3199 8 1 8 1 0 8 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-call / windows-audit-bound-grid-swing-1<br>windows-audit-bound-grid-swing-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的媒体项分组。C++ 动作 1156，projgroupover 0→1→0。RPP 保存为 GROUPOVERRIDE 1 0 0 0 和 GROUPOVERRIDE 0 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-grid-item-0<br>windows-audit-bound-grid-item-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的媒体项分组。C++ 动作 1156，projgroupover 0→1→0。RPP 保存为 GROUPOVERRIDE 1 0 0 0 和 GROUPOVERRIDE 0 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-grid-item-1<br>windows-audit-bound-grid-item-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的锁定。C++ 动作 1135，projsellock 1→16385→1。RPP 保存为 LOCK 16385 和 LOCK 1。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-grid-lock-0<br>windows-audit-bound-grid-lock-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的锁定。C++ 动作 1135，projsellock 1→16385→1。RPP 保存为 LOCK 16385 和 LOCK 1。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-grid-lock-1<br>windows-audit-bound-grid-lock-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的帧网格。C++ 动作 41885，projgridframe 0→1→0。RPP 保存为 GRID 3199 8 1 8 1 0 1 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-grid-frame-0<br>windows-audit-bound-grid-frame-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的帧网格。C++ 动作 41885，projgridframe 0→1→0。RPP 保存为 GRID 3199 8 1 8 1 0 1 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-grid-frame-1<br>windows-audit-bound-grid-frame-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的小节网格。C++ 动作 40725，projgridframe 0→64→0。RPP 保存为 GRID 3199 8 1 8 1 0 64 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-grid-measure-0<br>windows-audit-bound-grid-measure-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的小节网格。C++ 动作 40725，projgridframe 0→64→0。RPP 保存为 GRID 3199 8 1 8 1 0 64 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-grid-measure-1<br>windows-audit-bound-grid-measure-1 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 前台工程的摇摆网格。C++ 动作 42304，projgridframe 0→8→0。RPP 保存为 GRID 3199 8 1 8 1 0 8 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-grid-swing-0<br>windows-audit-bound-grid-swing-0 |
| `projectconfig_var_addr` | REAPER 宿主行为 | 后台工程的摇摆网格。C++ 动作 42304，projgridframe 0→8→0。RPP 保存为 GRID 3199 8 1 8 1 0 8 0 和 GRID 3199 8 1 8 1 0 0 0。 | windows-0.3.10.15-boundaries-08.json / cases / windows-bound-pairs-run / windows-audit-bound-grid-swing-1<br>windows-audit-bound-grid-swing-1 |
| `ReaperGetPitchShiftAPI` | REAPER 宿主行为 | 乘积边界、可省略的输出及状态值。quality=0 时状态为 0，上下界均为空。非空第三参数单列。 | windows-audit-evidence-pitch-products |
| `SendLocalOscMessage` | REAPER 宿主行为 | 原始 OSC 包的过去及未来 NTP 标签，两端即时和延后读回均为 0。仅核对该包，未验证定时调度。 | windows-audit-osc-wall-clock |
| `SendLocalOscMessage` | REAPER 宿主行为 | 深层原始 OSC 报文。原始 67、99、127、128 层包各发送一次。C++ 与桥接即刻及 250 ms 后均未触发轨道静音。 | windows-0.3.10.15-boundaries-01.json / cases / windows-audit-bound-osc<br>windows-audit-bound-osc |
| `SendLocalOscMessage` | REAPER 宿主行为 | 文档容量内的最深原始 OSC 空包。838861 层，最内层为空包。16 MiB 报文摘要均为 1310438997，调用返回，轨道静音状态不变。 | windows-0.3.10.15-boundaries-02.json / cases / windows-audit-bound-osc-capacity<br>windows-audit-bound-osc-capacity |
| `SendLocalOscMessage` | REAPER 宿主行为 | 原始 OSC 报文与时间标签。129、131、1024、8192、52429 层包的字节长度和摘要相同。C++ 和桥接发送后即刻读回均未静音。 | windows-0.3.10.15-boundaries-02.json / cases / windows-audit-bound-osc-depth<br>windows-audit-bound-osc-depth |
| `SetEditCurPos` | REAPER 宿主行为 | 移动视图与播放中定位。在播放中分别打开 moveview、seekplay 和两者，核对 27.125 秒目标光标、视区包含关系与播放跳转。自动滚屏开启时，播放跳转也会移动视图。 | probe-sdk-read SetEditCurPos<br>windows-audit-params-SetEditCurPos |
| `SetEditCurPos2` | REAPER 宿主行为 | 指定工程的视图与播放定位。显式活动工程下分别打开 moveview、seekplay 和两者，核对目标光标、视区和播放跳转。开启自动滚屏时复核宿主跟随。 | probe-sdk-read SetEditCurPos2<br>windows-audit-params-SetEditCurPos2 |
| `StartPreviewFade` | REAPER 宿主行为 | 已启动的旧版 PlayTrackPreview，两端均拒绝淡出。 | legacy-track-preview-fade |
| `StartPreviewFade` | REAPER 宿主行为 | 通过句柄请求旧版轨道预览淡出，两端均拒绝。 | legacy-track-preview-fade-handle |
| `TrackCtl_SetToolTip` | REAPER 宿主行为 | 非置顶提示与清空文本。topmost=false，在 (240,180) 和 (420,260) 核对文本、位置与窗口样式。空串清空文本，窗口当时仍可见。true 沿用历史证据。 | probe-sdk-read TrackCtl_SetToolTip / call<br>windows-audit-params-TrackCtl_SetToolTip |
| `TrackCtl_SetToolTip` | REAPER 宿主行为 | 非置顶提示与清空文本。topmost=false，在 (240,180) 和 (420,260) 核对文本、位置与窗口样式。空串清空文本，窗口当时仍可见。true 沿用历史证据。 | probe-sdk-read TrackCtl_SetToolTip / run<br>windows-audit-params-TrackCtl_SetToolTip |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 已测不相交裁剪的布尔读回值和像素数与 C++ 一致，仅限该构建。 | windows-audit-evidence-background-disjoint |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 已测不相交裁剪的布尔读回值和像素数与 C++ 一致，仅限该构建。 | windows-audit-evidence-background-sliced-disjoint |
| `WDL_VirtualWnd_ScaledBlitBG` | REAPER 宿主行为 | 已测不相交裁剪的布尔读回值和像素数与 C++ 一致，仅限该构建。 | windows-audit-evidence-background-wide-disjoint |

## 未对齐的参数和模式

| API | 参数或模式 | 处理性质 | 限制来源 | 依据与边界 | 后续验收 |
| --- | --- | --- | --- | --- | --- |
| `get_config_var` | g_config_project<br>`name, szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | g_config_project 在 C++ 中地址非空、宽度为 0，与当前工程指针不同。缺少可解引用的公开布局，桥接拒绝读取。空返回另见 C++ 对照。 | 核实指针类型、可读范围及有效期后再转换。 |
| `GetColorThemeStruct` | 颜色主题后段未定型的 288 个位置<br>`szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 结构长 2912 字节，字体槽 60 字节。前 244 个索引含 229 个整数和 15 个播放状态字体位置。351 个颜色键逐项修改和恢复，另确认 136 个具名颜色位置。未定型的 288 个位置返回 null。 | 按公开成员声明或可独立验证的字段映射，确认余下位置的宽度、类型与有效期。SDK 按索引返回整数不能证明其为颜色。 |
| `GetIconThemePointer` | 未知资源的返回类型和借用期<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 已核验的旋钮可复制。隔离主题中的箭头两端均为空，尚不能推定未知非空资源的类型与借用期。 | 核实非空资源的类型、布局和借用期，比较像素及切换主题后的副本。 |
| `GetIconThemePointerForDPI` | 未知资源的返回对象<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | C++ 直查箭头为空，不能推断非空资源的对象类型。 | 核实每类返回对象的布局、所有权和安全复制时机。 |
| `GetIconThemeStruct` | 未公开的图标主题结构字段<br>`szOut` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 宿主返回 27456 字节总长，公开头文件不含该结构定义。 | 核实字段偏移、类型及成员指针生命周期。 |
| `GetMediaItemTake_Source` | 返回源的 BeginMidiWrite / 外部 MIDI | 保留保护 | ReaWebAPI 桥接限制 | 取得 take 源与调用托管方法分开判断。未转换的文件源不能直接进入写入会话。 | 用可写独立文件验证多块提交及失败回滚。可先显式转换为工程内源。 |
| `LICE_ScaledBlit` | 可见采样游标与混合算术边界<br>`srcx, srcy, srcw, srch, dstw, dsth, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 4×4 源按 0.25 倍和 8×8 源按 0.125 倍缩为 1×1 物理像素时，负增益复制无写入，其他混合操作有像素变化。两端输出相同。可见采样游标及混合算术仍受限。 双线性源 Alpha 的 8 组异比例位图（最低 1/256 倍），48 组操作与增益的像素摘要、覆盖数均与 C++ 一致。 软件位图与 0.5、1.5、2 倍系统位图双向混合，36 组双线性采样的像素摘要和覆盖数均与 SDK 一致。 | 重叠存储、可见区域的定点采样游标和混合中间值仍受限。 |
| `LICE_ThickFLine` | 倒置存储位图上的超宽笔画、极端增益和累计工作量<br>`dest, x1, y1, x2, y2, wid, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 未缩放软件位图与自上而下存储的托管 Windows 系统位图（含缩放位图）的轴向和斜向超宽笔画在混合模式 0 至 5 下支持扩展预算。仍检查实际工作量及存储边界。 倒置存储的 4096×2304 位图上，4 组超宽笔画逐像素相同，行填充和首尾保护行完整。 | 倒置系统位图的扩展预算、极端增益及更高工作量仍需核对寻址、混合和主线程耗时。 |
| `PCM_Sink_CreateEx` | 编码器扩展配置与采样率、声道组合<br>`cfg, cfg_sz, nch, srate` | 边界待核、保留保护 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 完整 Vorbis 配置在 1.6 MHz 下未创建编码器。四字节 Vorbis 格式标记或完整配置在 1–4000000 Hz 可请求最多 255 声道，字节率须在有符号 32 位范围内。能否创建取决于编码器。MP3 四字节标记或完整对话框配置在扩展采样率下可请求最多 8 声道，WriteDoubles 须使用 GetNumChannels 返回的实际声道数。四字节 FLAC 标记或完整对话框配置在高于 1.536 MHz 至 4 MHz 时可请求最多 8 声道，创建结果由编码器决定。 Vorbis 1 Hz，64、128、255 声道按写入器实际声道数单次写入 256 帧，重开后的样本摘要、峰值文件长度与 C++ 一致。257 帧超限请求已拒绝。 | 核对其他编码器及受支持字节率内超过 8 声道的 MP3、Opus 请求，先确认写入器的声道布局和输入缓冲要求。 |
| `PCM_Source_BuildPeaks` | 借用源超过 20 层 SECTION<br>`src` | 边界待核、保留保护 | ReaWebAPI 桥接限制、缺少验收条件 | WAVE 21 层准备及 C++ 对照耗时过长，两条路径均超过 265 秒验收窗口，未取得桥接峰值。22 层 WAVE 与深层 CAF 未完成准备。 | 需在可控耗时内完成副本创建、峰值读回和释放。windows-0.3.10.17-parameters-peaks-preview.json |
| `PCM_Source_BuildPeaks` | 超过十六层 SECTION 的 VIDEO、无有效音轨及其他借用实例<br>`src` | 边界待核、待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | C++ 直调 17 层 H.264/AAC 视频，复制 6908 ms，峰值三阶段合计约 14 ms，释放副本 31601 ms。原源身份保持，桥接仍限 16 层。 | 确认深层 VIDEO 的复制和释放是否有可中断的宿主接口。其他借用源需核实有效期。 多层 REX 尚需核对独立解码和逐层释放。 |
| `PlayTrackPreview2Ex` | 超过 22 层的音频源与超过十六层 SECTION 的 VIDEO 预览<br>`preview` | 边界待核、保留保护 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 23 层副本获准启动，但位置停在 0.125 秒且轨道电平为零。 | 分别核对源复制、播放进度、实际输出和停止释放。 多层 REX 须核对裁切、进度及释放后静音。 |
| `PlayTrackPreview2Ex` | measure_align 大于 1048576.5<br>`measure_align` | 边界待核 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 切换工程后 524289、1048576、1048576.5 三组目标轨道与设备峰值均与 C++ 一致。首次电平观测差值小于 0.3 秒，未判定采样级对齐。 | 大于 1048576.5 的值仍受限。需用音频块内的起始采样核对精确时序。 |
| `plugin_getapi` | 独立扩展导出<br>`name` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | SDK 别名可用地址和签名核对，独立地址无法表明调用约定。 | 核实 ABI、执行线程、返回值所有权及注销时机。 |
| `plugin_register` | hwnd_info 三参数非空 MSG<br>`name, infostruct` | 待补条件 | ReaWebAPI 桥接限制、REAPER 宿主行为、缺少验收条件 | SDK 触发过空 MSG，未复现非空消息调度。 | 捕获非空 MSG 的实际回调并确认调用线程和消息有效期。 |
| `plugin_register` | 其他注册键的载荷和回调<br>`name, infostruct` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 注册键不共享统一的载荷和线程约定。 | 逐键核对签名、宿主调度和注销契约。 |
| `projectconfig_var_addr` | 未知偏移和未覆盖标志写入<br>`proj, idx` | 边界待核、待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | 活动和后台工程的 autoxfade、projshowgrid 最低位均有对照。8 个渲染尾部及区间候选字段未返回偏移或宽度。 新核对 3 个字段的前台、后台写入和独立保存值，其他工程未变化。 锁定开启时，13 个子项的前后台单独切换、状态及保存结果一致。 前后台工程在总锁开启及关闭时均可写入组合掩码，动作状态、另一标签和保存值与 C++ 直调一致。 前台、后台各 18 种网格切换的返回值、动作状态、另一标签和 RPP 保存值与 C++ 一致。重复写 72 保持原值，2、65、73 被拒绝。 | 全轨分组动作 40771 缺少独立命名偏移。未知锁定位缺少标志定义，保留原值。 |
| `projectconfig_var_addr` | 写入工程速度与帧率的适用范围<br>`proj, idx` | 边界待核 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 仅写入帧率时，两端都未新增可撤销操作。撤销与重做均返回 0，读回值保持不变。保存重开恢复写入值。光标在 5 秒时 SetCurrentBPM 新增第三个标记，基础速度仍为 120 BPM。 非零光标改用 SetTempoTimeSigMarker 更新零秒处首标记，未插入标记。光标保留拍位，秒数随速度图改变。 工程文件可保存 10001、12000，但实际帧率按基数 10000 计算。桥接拒绝超过 10000 的写入。 | 复核首个标记不在零秒或与基础速度不同的工程。 |
| `realloc_cmd_register_buf` | 跨文档清理注册缓冲<br>`ptr, ptr_size` | 保留保护 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 原生 clear 会清理全局栈后续注册，无法单独撤销外部条目。 | 需可隔离清理的 SDK 契约，验证其他文档的缓冲不受影响。 |
| `ReaperGetPitchShiftAPI` | 返回对象的扩展乘积查询第三参数非空 | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足 | 公开 SDK 缺少该载荷的类型、长度和用途。 | 先确认扩展参数契约，再比较缓冲写入及边界。 |
| `ReaperGetPitchShiftAPI` | 返回对象超过 64 声道 | 待外部契约 | ReaWebAPI 桥接限制、REAPER 宿主行为 | 算法声道上限查询返回 0，宿主未给出可用上限。 | 取得受支持声道范围，逐算法核对分配、处理和释放。 |
| `screenset_register` | 旧入口 void* 回调<br>`callbackFunc, param` | 待外部契约 | ReaWebAPI 桥接限制、SDK 公开约定不足、REAPER 宿主行为 | 隔离窗口组保存及加载未触发旧回调，公开签名不足。 | 取得旧回调 ABI 并验证保存、加载及注销。可用 screenset_registerNew。 |
| `WDL_VirtualWnd_ScaledBlitBG` | 裁剪、定点混合和透明度组合<br>`destx, desty, destw, desth, clipx, clipy, clipw, cliph, alpha, mode` | 边界待核、保留保护 | ReaWebAPI 桥接限制 | 整图双线性采样支持物理像素范围有效的托管 Windows 系统位图。分块透明度组合及极端裁剪中间值仍受限。 双线性源 Alpha 的 8 组异比例位图（最低 1/256 倍），48 组操作与增益的像素摘要、覆盖数均与 C++ 一致。未据此认定布尔返回值。 软件位图与 0.5、1.5、2 倍系统位图双向混合，36 组双线性采样的像素摘要和覆盖数均与 SDK 一致。仅核对像素。 | 透明分块、复杂裁剪和混合算术仍需核对。布尔返回契约另核。 |

## 另需确认的约定与条件

| API | 参数或模式 | 限制来源 | 观察 | 后续验收 |
| --- | --- | --- | --- | --- |
| `plugin_register` | file_in_project_ex2 另存重命名后的注销 | REAPER 宿主行为、缺少验收条件、尚待确认 | 原生另存已复制和通知，后续中断，注销键及回调存续未确认。 | 跟踪重命名后注销顺序、回调失效及工程关闭。 |
| `projectconfig_var_addr` | 跳过静音分轨与录音长度的实际效果 | REAPER 宿主行为、缺少验收条件 | 原生未产生分轨目标，主轨置零时两端均写文件。长度限值仅验证了播放。 | 建立实际分轨目标并观察跳过结果，补录音到达长度限值的对照。 |
| `WDL_VirtualWnd_ScaledBlitBG` | 布尔返回约定 | SDK 公开约定不足、尚待确认 | SDK 声明 bool，公开 WDL 实现为 void。像素一致不能证明布尔返回语义。 | 需可核验的宿主返回契约，独立对照返回值和绘制效果。 |

## 待证索引

按未结范围分组，具体参数见验收数据和 Excel 的「未结模式」。


## 专项用例

按证据记录计数。原生对照通过只确认原生路径。历史尝试保留原判，不计入当前缺口。

| 通过 | 桥接对齐 | 未对齐 | 缺验收条件 | 仅原生对照 | 历史记录 |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 4970 | 61 | 0 | 0 | 0 | 1046 |

「逐项用例」保留原始执行路径及历史尝试。「实测证据」另含基线、固定样例和条件审查。未定位版本的记录仅作历史依据。宿主效果单列，未填表示没有独立登记。
