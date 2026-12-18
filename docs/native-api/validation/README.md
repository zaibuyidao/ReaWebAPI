# Native SDK 三平台验收

[三平台对照](comparison.md) 按同一 SDK 提交和 API 名称并列显示结论。每个平台独立核对 879 个 API、2,554 个声明参数。三份 Excel 均包含同一张对照表。

| 平台 | 验收摘要与未结模式 | 维护数据 |
| --- | --- | --- |
| Windows | [windows.md](windows.md) | [windows.json](windows.json) |
| macOS | [macos.md](macos.md) | [macos.json](macos.json) |
| Linux | [linux.md](linux.md) | [linux.json](linux.json) |

## 统一判定

| API 结论 | 判定依据 |
| --- | --- |
| `restricted` 未对齐 | 至少一个适用模式有明确限制，可定位到桥接实现或同条件对照结果 |
| `pending` 待证 | 暂无已确定的差异，参数、模式、执行路径或观察结果仍需补证 |
| `aligned` 已对齐 | 现有审查支持适用参数和模式，直调及脚本路径均有依据，无未结限制 |

按表中顺序判定，每个 API 仅计一次。三类之和应等于该版 SDK 的 API 总数。三平台均为 `aligned` 才计入共同已对齐数。对照页列出各自的 ReaWebAPI 版本、REAPER 版本和架构。

- 对象方法按返回该对象的 API 归档。例如 `GetMediaItemTake_Source` 可成功取源，返回源的 `BeginMidiWrite` 对未转换的外部 MIDI 仍有限制。方法差异不代表取源失败。
- 同平台同条件下比较 C++ SDK 与 `reaper.native.run()` 的返回值、输出、实际效果及释放。两端同为空值时只确认该分支一致，宿主未产生的效果另记。
- 直调与脚本的固定读回只用于无额外模式的无参单一读取。其他调用须有专项依据。基础返回、参数样本数或其他平台的通过记录不能单独确认整项对齐。
- 共享代码的显式拒绝可按源码登记。平台专用分支按目标平台判断。保留源码位置、适用参数和复验条件，宿主观察仍以各自平台的记录为准。

## 未对齐项的处理性质

「限制来源」说明观察到了什么，「处理性质」决定下一步。仅对未对齐 API 统计首要任务。多个模式按下表从上到下取第一类，每个平台合计等于未对齐数。其他任务在「处理清单」逐模式保留。三平台合并时按 API 名称去重。

| `handling` | 处理性质 | 判定及后续工作 |
| --- | --- | --- |
| `fix` | 桥接待修 | 可单独调整的参数预检或返回映射。允许根据源码立项，修复前核对本平台原生行为。 |
| `probe` | 边界待核 | 涉及实际算术、资源、编解码或调度风险。先对照原生效果，确认安全范围再改。 |
| `contract` | 待外部契约 | 等待 SDK、宿主或扩展给出可核验的布局、能力范围、签名或有效期。 |
| `platform` | 平台适配 | 依赖特定平台对象，需要本平台的等效表示和所有权依据。 |
| `protect` | 保留保护 | 维护存储边界、资源隔离或事务完整性。无等效保障时保留限制。 |
| `conditions` | 待补条件 | 需要补齐触发场景、设备或可观察效果。一般待证项另计。 |

「桥接待修」只计已定位的局部适配任务。例如 `GetIconThemePointerForDPI` 已透传有符号缩放值，未知资源类型仍待外部契约。首要任务完成后，删除已解决的模式或对应任务并保留实测证据，按剩余模式重新归类。

各平台 JSON 的 `reviews.<API>.open_modes` 和受限的 `cases` 使用 `handling` 对象，键为上表代码，值为处理依据与范围。独立参数使用不同模式。明确的宿主观察填入 `host_observation`。Excel「SDK 与宿主」单列外部约定、平台条件、原生观察和已对齐范围，不按明细条数统计待修 API。

## 限制来源与 C++ 对照

「API 清单」和「三平台对照」按 API 汇总来源。「未结模式」列出未解决的范围。「对照与限制」按同平台、同条件的实测范围登记桥接对齐和剩余限制。来源可多选，每类按 API 去重，不能相加作为未对齐总数。横线表示该行未登记限制。

| `limit_sources` | 判定依据 |
| --- | --- |
| `bridge` | ReaWebAPI 拒绝或改变部分参数、返回值、对象操作或调用模式 |
| `sdk` | SDK 公开约定不足，缺少可核实的布局、签名、有效期或返回语义 |
| `host` | REAPER 原生实测行为，含空返回、未写入或没有预期效果 |
| `os` | 有平台接口、文件语义或设备环境的依据 |
| `conditions` | 缺少设备、场景、可观察效果或同条件对照 |
| `unknown` | 参数或模式证据不足，尚不能确定来源 |

SDK 和宿主记录本身不判定为缺陷。SDK 未声明的参数不增加验收项，无参接口按返回及效果验收。例如原生未写入 `clef2`、桥接返回 `null` 时，该读回可登记为桥接对齐。若同一接口另有桥接拦截，整项仍为未对齐。

在 `open_modes` 和未结专项中填写 `limit_sources`。对照一致时，在对应 `history` 或 `cases` 记录中填写 `cpp_match.scope`，仅在 `cpp_match.limit_sources` 标注已证范围内的宿主行为或外部条件。部分一致用 `partial: true`，多接口用例只对照部分接口时用 `cpp_match.apis` 指定。原始结果和未结条件单独保留。仅原生记录、桥接双路径一致或其他平台的结果均不能充当本平台 C++ 对照。

## 证据范围

0.3.10.14 的增量记录包含三平台的图标缩放、位图混合操作和媒体浏览器窗口生命周期，以及 macOS 和 Linux 的窗口矩形与视口。Windows 的 `windows-audit-params-` 用例按本地构建摘要登记，仅覆盖所列参数和效果。跨平台复用的用例名保留原有 `windows-audit-` 前缀，实测平台以宿主和插件摘要为准。

Windows 沿用 0.3.10.6 原表的参数映射、模式审查与历史记录，`original` 保留原判。0.3.10.15 增量覆盖 `FindTempoTimeSigMarker` 至 `Undo_IsEntryAltTree` 的 155 项待证 API。其中 48 项沿用改版号前的工作区对照，另外 107 项使用 0.3.10.15 构建。每条新增记录均保留实测版本与构建摘要。

Windows 的 `windows-audit-bound-` 用例覆盖 8 个 API 的新增边界。`SendLocalOscMessage` 按 SDK 原始报文接口登记，包含时间标签和 16 MiB 缓冲边界。深层报文未触发静音、单独写入帧率未产生撤销项等结果另列为宿主观察。

0.3.10.15 的 58 组边界对照覆盖其余 7 项。锁定总开关启用后逐一切换 13 个子项，并核对前后台工程保存值。关闭状态下原生动作 40573 会同时开启锁定。四字节标记的 5 组多声道 MP3 请求均得到双声道写入器，3 组高采样率 FLAC 请求均返回空。

绘图对照包含 0.125 倍与 0.5、1.5 倍系统位图双向缩放的全图摘要，以及未缩放系统位图上超宽笔画的抽样扫描行。文件型 REX 源包裹一层 `SECTION` 时，独立副本的峰值构建模式 0 返回 0。释放副本后原源请求 8 点并返回 8 点，峰谷逐点一致。删除原媒体项后预览仍有进度和电平，释放后电平回落。

0.3.10.17 在 Windows REAPER 7.86 上首批补充 24 组对照，每组分别核对桥接直调和脚本路径。

- `PCM_Sink_CreateEx` 使用完整对话框配置。5 组 MP3 多声道请求按实际双声道写入，重开后核对 256 帧解码摘要和峰值文件大小。3 组高采样率 FLAC 请求仅确认与 C++ 同样返回空。
- `projectconfig_var_addr` 在前台和后台工程各写入 6 个 `projsellock` 掩码，核对 14 个动作状态、另一标签和 RPP 保存值。组合掩码一次写入，避免逐个调用动作改变总开关。
- `LICE_ThickFLine` 在 0.75、1.25、2 倍缩放的 Windows 系统位图上对照 14 组超宽笔画。每组取两档增益，各核对 9 至 40 个扫描行的像素摘要和改写数。脚本另核对超预算时保留首笔。

视频峰值冷构建按路径和嵌套深度区分文件。素材与峰值文件的修改时间差包含工程准备时间。工程时码分开核对 `TIMEMODE` 存储值和实际帧率，超过 10000 的原始基数在 REAPER 7.86 中按 10000 计算。

Windows 已对齐 861 项，未对齐 18 项，待证 0 项。未对齐项中有 7 项边界待核、9 项需外部契约、2 项保留保护。结论限于登记的参数和模式。没有独立取值摘录的形参在「参数明细」中单列。外部 MIDI 写入限制归入返回源的托管方法。

0.3.10.17 在 macOS 和 Linux 的 REAPER 7.86 上首批各核对 12 个 API、65 组对照，每组包含直调和脚本两条路径。切换工程后因轨道句柄失效而中断的 3 组用例已在独立工程复验，中断记录不计入通过数。Windows 补测了主题字体、发布字体和大位图分配。

- `GetColorTheme` 的 35 个颜色索引与 2 个字体索引均与 C++ 一致。`GetColorThemeStruct('fonts')` 仅确认时间线和媒体项字体，其他槽位及字段仍需核实布局。
- `SendLocalOscMessage` 的原始报文与 C++ 一致，包括过去、未来时间标签和 16 MiB 嵌套包。宿主未触发静音。显式即时展开按逐条发送核对。
- `PlayTrackPreview2Ex` 单工程首次观测到电平的工程位置比 C++ 对照早 106.7–170.7 ms（macOS）及 106.7–160.0 ms（Linux）。多标签切回原工程后，`measure_align` 为 262144.5、524288、524288.5 时的目标轨道和设备输出峰值与 C++ 一致。首次观测差值在 0.3 秒窗口内，不能据此判断采样级同步。
- `LICE__SetFromHFont` 对照 SWELL 引用复制、借用、预计算和单次移交的字形像素，核对重复赋值、撤销、替换及销毁。`LICE_CreateBitmap` 的两种 SDK 模式沿用已有读写证据，补验大型系统位图缩放后的末像素及分配预算。
- 系统位图的缩放、背景混合和超宽笔画各按像素或扫描行比较。Linux 创建和缩放超时的 3 条路径已复验通过。每个用例按最终结果计一次。
- `projectconfig_var_addr` 补验两标签的网格显示、编组覆盖、帧、小节及摇摆设置。`PCM_Sink_CreateEx` 补验 16 组编码器输入。Vorbis 标签在 1536001 Hz、8 声道时与 C++ 同样返回空，其余 15 组完成写入及解码。

0.3.10.17 的网格和媒体专项在 macOS、Linux 各补验 78 组直调及脚本用例，其中 76 组对照 C++，另 2 组只检查 Vorbis 声道保护。

- 三平台分别在前台、后台工程核对 `projgridframe` 的 18 种切换。帧位和小节位互斥，摇摆位可单独切换。两条路径的动作状态、工程隔离和 RPP 保存值一致。macOS、Linux 另核对 13 个单项锁定开关。
- 两平台各补验 18 组跨比例位图混合、4 组超宽笔画、5 组借用源峰值和 6 组嵌套预览。背景绘制只比较像素。删除原媒体项后，预览副本继续输出并可停止。
- 28 个编码器组合中，26 个写入并重开解码。只传 Vorbis 标签时，2000000 Hz 的 32 声道和 4000000 Hz 的单声道在两端均返回空。256 声道只核对桥接拒绝，未推断编码器行为。

后续在 macOS 和 Linux 各补齐 50 个 API 的参数与模式。每条路径有 756 组本机 C++ 对照，覆盖工程与轨道计数、标记枚举、包络、媒体源、MIDI 和路由。对象移除与工程关闭另按 `OwnerState`、`ReadLifetime` 两个用例登记。

- macOS 的 `GetTrackMIDINoteRange` 在插入 0 和 127 后立即读取，C++ 和桥接均返回 0–0。独立用例读回 36、84 两个音符并刷新媒体项，250 ms 后两者均返回 36–84。Linux 的即时结果均为 0–127。
- `PCM_Source_BuildPeaks` 在 macOS 和 Linux 核对 21、22 层 WAVE、OPUS、WAVPACK 的独立副本、逐层边界和反向状态、8 点峰值及提前释放。深层复制耗时较长。Windows 21 层 WAVE 在两条路径的 265 秒窗口内均未完成对照，保留 20 层限制。
- 三平台的 `PlayTrackPreview2Ex` 在切换工程后补验 524289、1048576、1048576.5，目标轨道与设备输出均与 C++ 一致。首次观测电平的位置差在 0.3 秒以内，不作为采样级同步证据。

下一批从 `__mergesort` 到 `CSurf_OnRecArmChange`，两端各补齐 50 个 API、135 个形参。macOS 核对 54 组用例，Linux 核对 55 组，均覆盖直调和脚本路径。脚本另核对排序比较器异常回滚。

- `CreateMIDIOutput` 在三平台核对 8 组越界参数，均与 C++ 一样返回空。CoreMIDI 和 JACK 另核对流式与即时发送、延迟空值与数值及句柄释放，未据此判定实际延迟精度。
- Linux 的 JACK 端口重开后须重新连接。C++ 直读的 300 条 CC 与桥接按 256、44 分页读出的事件顺序和字节一致。
- `CSurf_OnFwd` 仅核对停止状态下的光标位置。`CalcMediaSrcLoudness` 对照同一 take 的干运行结果，响度读数沿用已有专项。

0.3.10.17 的 `CSurf_OnRecArmChangeEx` 至 `DockWindowAddEx` 共 50 个待证 API，涉及 129 个形参。macOS 和 Linux 各完成 60 组双路径对照，Windows 补测 9 组控制面通知。`DockWindowAddEx` 在 `allowShow=false` 时首次加入与再次加入的可见状态不同，按相同初始状态对照后与 C++ SDK 一致。

0.3.10.17 的 `DockWindowRefreshForHWND` 至 `GetFocusedFX` 共 50 个待证 API，涉及 117 个形参。macOS 和 Linux 各完成 58 组双路径对照。macOS 的 take FX 窗口可见时，`GetFocusedFX` 与 C++ 同样返回 0。Linux 的 `ExecProcess` 已核对 75 ms 超时和不存在的绝对路径。Windows 补测了区域渲染矩阵、活动 take 和跨工程播放状态。

0.3.10.17 的 `GetFocusedFX2` 至 `GetProjectPathEx` 共 50 个待证 API、119 个形参。macOS 和 Linux 各完成 63 组双路径对照，包含四种媒体项拖动和虚拟 MIDI 设备别名。macOS 的 take FX 焦点返回值与 C++ 同为 0。Linux 的音频延迟通过固定缓冲区的 JACK 设备核对。`GetPlayLoopCnt` 在三平台均已核对可选输出和 64 位计数。

0.3.10.17 的 `GetProjectStateChangeCount` 至 `GetTake` 共 50 个待证 API、177 个形参。macOS 和 Linux 各完成 69 组双路径对照。`I_TAKEFX_NCH` 写入 4 后，空 FX 链返回 2，加入 FX 后返回 4，与 C++ 一致。子工程使用独立 RPP 副本核对实例切换、旧句柄和源移除。

0.3.10.17 的 `GetTakeEnvelope` 至 `LICE_Arc` 共 100 个待证 API、270 个形参。macOS 和 Linux 各完成 91 组双路径对照，覆盖 92 个 API、257 个形参。8 个手柄 API、13 个形参保留待证。`GetTakeStretchMarker` 按位置查找和 `GetTrackInfo` 省略标志输出均已在三平台对照。高分辨率峰值的第二扩展槽在本组素材中与 C++ 同为 0 点。

0.3.10.17 的 `LICE_Blit` 至 `MIDIEditor_GetTake` 共 100 个待证 API、497 个形参。两个平台各完成 160 组双路径验收，macOS 新增对齐 98 项，Linux 新增对齐 99 项。多编辑器的活动窗口读回与 C++ 一致，宿主切换效果单列。

- 两平台 `Main_SaveProjectEx` 的 options 0–15 均已对照。macOS 另用两个本机 WebDAV 挂载点核对 `releaseCachedFiles`。外部客户端持有 WAV 时，同目录对照文件可删除，原件返回 423。副本字节一致，重开后两处引用均正确，解除锁后可删除原件。
- macOS 的 `MarkProjectDirty` 在原生另存 40022 时，C++ 与桥接均依次触发 pre2、pre、config、post。新 RPP 中的 MIDI 引用均位于扩展块前。可用 `clang -fobjc-arc -framework Cocoa -framework ApplicationServices tests/macos_sdk_save_panel.m -o /tmp/reaweb-save-panel` 编译辅助工具。对 `midi-source-save-as-callbacks` 指定 `--observe-ui --mac-file-panel-helper /tmp/reaweb-save-panel`，C++ 对照另加 `--cpp-setup`。

0.3.10.17 的 `MIDIEditor_LastFocused_OnCommand` 至 `SetMouseModifier` 共 100 个待证 API、241 个形参。macOS 完成 106 组双路径对照，Linux 完成 108 组，均新增对齐 100 项。Linux 另补钢琴卷帘的两条命令，macOS 沿用已通过的常规命令记录。`reduce_open_files(2)` 在缓存预热后，两平台的桥接与 C++ 均关闭 6 个文件，重新解码成功。

0.3.10.17 的 `SetOnlyTrackSelected` 至 `ThemeLayout_SetParameter` 共 100 个待证 API、363 个形参。macOS 和 Linux 各完成 104 组双路径对照，新增对齐 99 项。`SetTempoTimeSigMarker` 的写入和读回与 C++ 一致，关联试听时钟的核对范围见下文。`TakeFX_GetParamSectionName` 在声明分区的 CLAP 上两端均返回空字符串，非空输出未实测。

0.3.10.17 的 `TimeMap2_beatsToTime` 至 `ViewPrefs` 共 95 个待证 API、290 个形参。macOS 和 Linux 各完成 102 组双路径对照。另各复核 5 个历史待证 API。三平台的 `ValidatePtr2` 均按 30 组指针及工程组合核对。SWELL 工具提示标题和 CLAP 参数分区名为空，按 C++ 实际返回登记。磁盘警告以录音时上报错误码触发。

Linux 在 WSL 的 DrvFs 卷验证 `Main_SaveProjectEx`。外部进程以 `FileShare.ReadWrite` 持有原件，目录保持可写。启用 `releaseCachedFiles` 后，WAV 和 AIFF 均返回一个保留文件，副本字节一致，重开工程后两处引用均正确。Windows 补测占用、备份保护和解除后的重试。

Linux 的 `ExecProcess` 对缺失路径分别等待 0、250 ms。修复子进程误清理宿主资源后，直调和脚本均返回与 C++ 一致的文本，宿主继续运行。返回首行 0 不能证明程序已启动。

`SetTempoTimeSigMarker` 在 1.5 秒处由 120 切至 60 BPM。两平台的媒体浏览器输出与 C++ 对照一致。音频从 1.75 秒起播约每秒一次，播放中跨点仍为每半秒一次。MIDI 首轮事件及相对间隔一致。Linux 使用独立 JACK 回环。macOS 使用 ReaWebClock 独立采集隔离 REAPER 进程的 48 kHz CoreAudio 输出。工程播放对照各采到 4 个脉冲。媒体浏览器匹配关闭、开启、晚起播及跨点四组共 24 个相邻脉冲间隔，桥接、C++ 直调与宿主回调逐帧一致。原生切片测试源均可起停，真实 RX2 均回退到不可用的 WAVE，未验证实际解码变速。

macOS 在同一 take 切换 Bass、Treble+bass 后重开菜单确认选中项。直调和脚本路径的编辑器状态、谱号读数均与 C++ 一致。两种设置下宿主均未写入第二谱号，`clef2` 返回 `null`。

macOS arm64 的 `WDL_VirtualWnd_ScaledBlitBG` 有 448 组返回值对照。整图的返回低字节随位图实例变化，分块空裁剪时随横坐标变化。SDK 声明 `bool`，WDL 参考实现声明 `void`。像素结果和返回值分开登记。

主题等专项在 macOS 和 Linux 各记录 32 组双路径对照和 4 条仅 C++ 记录。三平台的 `GetColorThemeStruct` 均核对了 229 个前段整数位置和 136 个后段具名颜色位置。后段其余 288 个位置缺成员类型依据。Windows 的主题专项仅补测共用索引读取。图标副本和缩略图只覆盖已识别的条目，窗口集保存、加载和注销只验证已发布的新版回调。

7 项边界待核的位图、工程标志及编解码专项在 macOS 和 Linux 各含 72 组双路径用例和 8 条 C++ 基线。Windows 对共用改动补验 32 组双路径用例。

- `LICE_ScaledBlit` 和 `WDL_VirtualWnd_ScaledBlitBG` 各核对 8 组异比例系统位图与 6 组软件和系统位图混用，共 84 个混合组合。最低比例为 1/256。背景接口只核对像素。
- 三平台核对倒置位图的 4 组超宽笔画，Linux 脚本超时已修复。macOS 和 Linux 另核对 4608×3968 倒置软件位图上的 4 组笔画，逐像素一致，行填充及保护行完整。
- macOS 和 Linux 的 `PlayTrackPreview2Ex` 在 23 层 WAVE、OPUS 和 WAVPACK 上核对复制、移除原项后持续播放、释放和静音。深层复制可能阻塞宿主线程数秒。Windows 仍限 22 层。
- 两平台分别核对前后台工程的 `projsellock` 组合位。24 组 Vorbis 中 14 组写入并重开，10 组与 C++ 同为空。三平台另核对 1 Hz 下按 64、128、255 声道写入 256 帧和超限拒绝。

macOS 和 Linux 各有 853 项已对齐、18 项未对齐、8 项待证。待证项均为手柄接口。未对齐项中，7 项边界待核、9 项需外部契约、2 项保留保护。历史专项按用例名和执行路径关联，单个模式通过不代表整项对齐。

三平台 Excel 的工作表和判定口径一致。

- 「实测证据」按 API 保留原记录及类别。Windows 的 `API#序号` 对应 `history` 中从 1 开始的位置。基础返回、固定样例和条件审查不计为专项。
- 「逐项用例」分列参数、桥接返回与回写、C++ 记录、一致范围、宿主效果及版本适用范围。Windows 仅合并用例、路径、构建、版本、结果和证据相同的跨 API 记录。其他历史尝试分行保留。累计版本表示证据归档时间范围，不能据此确定实际运行的插件版本。
- 「宿主效果」汇集 `host_effect`、明确标注宿主行为的 C++ 对照及未结模式中的 `host_observation`。模式审查没有独立执行次数。空白表示没有单列观察，不能推断为无效果。
- 「待证分支」按待核形参列出样本、专项路径和建议场景。已有明确范围时只列相关形参，无参接口单列返回与效果。建议场景用于选择补验条件，不能作为未实现的依据。两路径各有记录不保证每个取值均经双路径验证。

| 用例状态 | 含义 |
| --- | --- |
| `passed` | 所列路径在记录场景中通过。原生路径通过只确认原生结果 |
| `aligned` | 该调用与 C++ 对照一致，宿主效果另列 |
| `restricted` | 该操作有明确桥接限制 |
| `pending` | 缺同条件对照、设备或有效样本 |
| `native_only` | 仅有原生对照，尚缺完成该对照的条件 |
| `archive` | Windows 历史尝试或旧结论，保留原始状态，不判定当前构建 |

缺条件合计包括 `pending` 和 `native_only`。相同用例可能涉及多个 API。`api_baseline` 中 `both` 表示两路径有历史返回，`unverified` 表示缺基础记录。

## 参数和模式

`reviews` 以 SDK 名称索引。`status` 为整项结论，`scope` 记录已核范围或待补方向。`open_modes` 按模式列出 `parameters`、`host_effect`、`follow_up`，可附 `source`。参数名必须对应 SDK 声明。返回值及对象方法可以使用空列表。

`parameter_samples` 以 `API.形参名` 记录去重后的输入、输出样本数与来源摘录。输入包含占位参数，输出仅统计显式回写。0 表示选用的归档中未找到该样本，不能推断该形参从未测试。SDK 名称、顺序、类型、方向和头文件说明由仓库 SDK 与注册规则生成。某个参数关联未结模式时，结合「未结模式」查看具体取值或组合。

增量样本单独去重。旧批次有样本时保存在 `previous`，避免跨归档重复相加。`comparison_case` 指向本平台有双路径 C++ 对照的专项。「已核对所列模式」只确认该项覆盖的参数组合。

用例的 `trace.apis` 按 API 记录同一用例的实参和返回摘录，`trace.source` 标明日志或原表来源。参数的 `trace` 分别保留路径、取值、回写和可辨认的布尔分支。长文本、数组和对象仅显示摘要，同一列的多个值不表示参数间的组合关系。历史归档仅有计数时，按输入、输出分别保留可确认的较大计数并标明来源。输出占位不能证明实际回写。

- Windows 从版本归档按宿主、签名、用例、路径和插件摘要前缀匹配。`sources` 和 `sample_archive` 标明工作簿和样本来源。更晚的独立审查仍可保存在 `history`。
- macOS 保留原表已有样本。Linux 使用本平台已通过用例的签名匹配归档及可关联的日志。来源仅列代表性记录。跨版本选用证据时检查 SDK 声明、桥接规则和运行条件。
- `readback` 表示相同输入在直调与脚本路径读回一致。`case` 指向已核对的双路径专项，`observations` 和 `observation_sha256` 按历史路径 `call`、`run` 记录结果和插件摘要。旧路径名称分别对应当前直调和脚本执行方式。

0.3.10.17 的 MIDI 位置通知、预览时钟、活动编辑器试听和录音替换共补齐 macOS、Linux 各 12 条用例。独立副本的设置和位置通知由测试观察器调用桥接方法，音符由 C++ 逐块读取。固定 BPM 有输出，0 BPM 和显式试听列表均未采到音符。琴键阳性对照可发声。效果单列，不能据此确认自动跟速。

三平台的 `source-midi-replacement-latency-paired` 对照全替换、触键替换、锁存替换及零掩码输入。macOS 使用本机录音，Linux 和 Windows 使用 Linux 录音。相同模式的连续块合成完整音符区间，保留帧偏移、截止值和声道掩码。每条路径 16 组，核对事件位置、标志与字节。录音原值、0、±50 ms 的结果一致，未验证原始跨块活动位或延迟补偿生效。

## 续验和更新

1. 在「三平台对照」筛选 API，在「未结模式」查看限制，在「待证分支」选择补验目标。先检查「逐项用例」和「宿主效果」，再按「参数明细」和「SDK 约定」补核缺失分支。
2. 更新对应平台 JSON。Windows 向 `history` 追加 `case`、`path`、`result`、`detail`，注明实测版本。macOS 和 Linux 在 `cases` 按 `name`、`path` 更新专项。不同条件使用独立名称。记录版本、关联 API、操作、参数、观察和复验条件。同条件 C++ 对照保留 `references`。
3. 更新样本和逐项审查。移除已解决的模式，保留其证据。macOS 和 Linux 的新增双路径观察填写 `evidence_version`，原归档默认为 0.3.10.3 累计。共享代码发生变化时复验受影响的平台和路径。
4. 在仓库根目录生成并校验。JSON 为维护源，Markdown 和 Excel 由同一脚本导出。

```sh
python tools/generate_native_validation.py
python tools/generate_native_validation.py --check
```

默认刷新全部 Markdown 和 `outputs/native-validation/` 下的三份 Excel。Excel 不入库。`--platform windows`、`macos` 或 `linux` 只导出指定平台的 Excel，横向比较仍读取三份数据。分享三份表前执行完整导出。`--markdown-only` 跳过 Excel。`--check` 校验数据和 Markdown，不运行 REAPER。

校验与 Markdown 生成需要 Python 3.10+。Excel 导出另需 Node.js 22.12+ 和 `@oai/artifact-tool`，默认从 `~/.cache/codex-runtimes/codex-primary-runtime/dependencies/node` 加载。可用 `CODEX_NODE_RUNTIME` 指定含 `node_modules` 的目录。

SDK 更新后核对新增、移除、签名及方向变化。同步修订审查、参数和关联证据，再更新 `sdk_commit` 和 `sdk_fingerprint`。摘要只用于清单一致性校验。
