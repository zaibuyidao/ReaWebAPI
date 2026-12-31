# ReaWebAPI

- 新增 `reaper.audio.openSource()`，可按时间或帧位置读取音频，自选输出采样率和声道数。
- 长音频支持分块读取 PCM，可中途取消。关闭或重载页面会自动释放解码器。
