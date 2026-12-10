# ReaWebAPI

## 版本更新

- 修复大位图 `LICE_Clear` 耗尽 JavaScript 执行时限的问题，并限制单次 Native 执行的累计清除工作量。
- 修复托管读取大块原生变调输出时的超时。
- macOS 和 Linux 的工程媒体移动支持 `releaseCachedFiles` 选项。
- 修复 MIDI 峰值绘图在同位置的 `min` 大于 `max` 时被桥接拒绝的问题。
- macOS 和 Linux 支持将次级 MIDI 源移到已验证的非活动编辑器，并在清空次级列表时保留其他编辑器也在使用的源。
- macOS 支持激活已验证的停靠 MIDI 编辑器。
