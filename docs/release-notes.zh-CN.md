# ReaWebAPI

## 版本更新

- 修复 MIDI 替换写入拒绝零声道掩码，以及未启用量化时拒绝录音块截止值的问题。
- 修复 `LICE_ThickFLine` 在复制模式下绘制超宽笔画后可能返回脚本超时的问题，放宽系统位图按源 Alpha 混合时的增益限制，支持异比例及与未缩放软件位图混用。
- macOS 和 Linux 的 WAVE、Opus 和 WavPack 峰值构建支持 22 层 `SECTION`，轨道预览支持 23 层。
- 低采样率 Vorbis 按编码器报告的声道数写入时，支持单次写入 256 帧。
- macOS 和 Linux 的 `GetColorThemeStruct` 支持读取结构字段、索引和更多字体。三平台均新增 136 个具名颜色索引。
- 修复 Linux 上 `ExecProcess` 启动失败时子进程清理宿主资源，导致 REAPER 卡住或退出的问题。

- `GetTakeStretchMarker` 支持按媒体项内位置或源位置查找拉伸标记。
- `GetTrackInfo` 支持省略 `flags` 输出。
- 修复 `ValidatePtr2` 跨工程查询借用的 `PCM_source*` 时误报无效的问题。
- 修复 `Main_SaveProjectEx` 在较慢挂载卷上移动媒体时可能写盘成功却返回脚本超时的问题。
- `GetPlayLoopCnt` 支持用 `{omit: true}` 省略渲染跳过计数输出。
- 修复 `CreateMIDIOutput` 在设备编号越界时报错的问题，现按 SDK 行为返回 `null`。
- macOS 和 Linux 的 `PCM_Source_BuildPeaks` 支持借用最多嵌套 22 层 `SECTION` 的 WAVE 源。
- `PlayTrackPreview2Ex` 的 `measure_align` 上限提高至 `1048576.5`。
- `PCM_Sink_CreateEx` 使用宿主对话框的完整配置时，扩展采样率下的 MP3 可请求最多 8 声道，FLAC 可请求高于 1.536 MHz 至 4 MHz 的采样率。实际输出由编码器决定。
- `projectconfig_var_addr` 支持在前台或后台工程批量修改锁定选项、直接切换网格模式，并为帧网格或小节网格启用摇摆。
- `LICE_ThickFLine` 扩大了自上而下存储的托管系统位图上超宽笔画的绘制预算。macOS 和 Linux 的缩放绘制和背景绘制支持按源 Alpha 校验增益。
- 修复创建或缩放大型系统位图时可能触发的 Native 超时。
- macOS 和 Linux 支持 `LICE__SetFromHFont` 复制、借用和接收已发布的原生字体。
- macOS 和 Linux 支持通过 `GetColorTheme` 和 `GetColorThemeStruct('fonts')` 读取时间线和媒体项字体。
