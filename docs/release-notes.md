# ReaWebAPI

## Release Notes

- `reaper.fs.readTextBatch()` reads up to 128 UTF-8 files from one directory (4 MiB total) and returns text or an error for each file in order.
- `reaper.fs.readDirectory(path, { versions: true })` can return file change tokens so apps can skip rereading unchanged files.
