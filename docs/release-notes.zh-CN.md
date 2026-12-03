# ReaWebAPI

## 版本更新

- 构建 Linux 扩展目标时同步构建同版本的 WebView 助手。

- `PCM_Sink_CreateEx` 的 WAVE 峰值构建与文件创建采用相同的采样率和声道限制。
- 宿主默认使用 WAVE 时，`PCM_Sink_CreateEx` 的扩展采样率和声道数支持空配置。
- `PCM_Sink_CreateEx` 的显式 AIFF、CAF 和 WavPack 配置支持扩展采样率、最多 512 声道及峰值生成。
- `PCM_Sink_CreateEx` 支持由已安装的原生编码器声明的扩展参数组合，按配置、声道数、采样率和峰值标志校验。
- 支持为借用的 WavPack 和最多 19 层 `SECTION` 源构建峰值缓存，并回收失效的解码器副本。
- `PCM_Source_BuildPeaks` 支持使用已校验的 MIDI take 副本。
- 支持 1–999 Hz 的 FLAC 输出及峰值构建。
- 默认 MP3 和 Opus 配置接受 800–999 Hz 输入，保留宿主编码器的重采样行为，单独计量编码器的写入耗时。
- `LICE_FillConvexPolygon` 可在 WDL 边搜索预算内按物理像素坐标保留扫描行极值或凸包顶点，绘制更大的多边形。少量顶点的大坐标多边形按物理边斜率校验裁剪。
- `LICE_ScaledBlit` 支持跨倍率复制通道，翻转源按目标裁剪后实际访问的物理像素校验边界。单点采样支持接近定点上限的源步幅。
- 修复 `LICE_ThickFLine` 满覆盖粗线在不透明复制或加法混合时误报工作量超限的问题，覆盖斜线跨角点、双端裁剪和向内取整造成的少量副轴偏差。
- 支持查询原生变调器的最小和最大乘积。
- `WDL_VirtualWnd_ScaledBlitBG` 支持大尺寸九宫格背景的边距重分配、缩放后重叠边距、分块裁剪和区域跳过标志。
- 修复 `SetItemStateChunk` 加载较慢时已生效却返回超时的问题。
- 支持 `PlayTrackPreview2Ex` 的反相增益，以及播放中的增益更新。
