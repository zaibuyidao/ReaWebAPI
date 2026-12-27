# ReaWebAPI

- 新增 `reaper.fs.readTextBatch()`，一次可读取同一目录下最多 128 个 UTF-8 文件（合计上限 4 MiB），按顺序逐个返回文本或错误。
- `reaper.fs.readDirectory(path, { versions: true })` 可返回文件变更标记，方便应用在增量刷新时跳过未变化的文件。
