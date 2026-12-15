# ReaWebAPI

## 版本更新

- 透传 `GetIconThemePointerForDPI` 的有符号缩放值和 `LICE_ScaledBlit` 的混合操作 6–239。
- macOS 和 Linux 支持 32 位有符号窗口及视口坐标，`OpenMediaExplorer` 可返回借用窗口句柄。
- macOS 支持通过 `ActivateMidiEditor` 激活浮动 MIDI 编辑器。
- 支持通过 `{share: true}` 在两个 MIDI 编辑器间共享次级 take。
- `ADDMIDIEVENTS` 支持透传 `latency`，工程 MIDI take 支持提交试听事件列表。
- 新增预览位置通知。MIDI 和切片预览可传入 `0` BPM 请求跟随工程速度。
- `WRITE_METADATA` 支持标志 `0` 和 `1`，允许原地更新。默认仍为 `2`（另存）。
