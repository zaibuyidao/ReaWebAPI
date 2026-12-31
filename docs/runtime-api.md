# Runtime API

[Runtime API 完整清单 / Complete inventory](runtime-api-inventory.md) · [TypeScript](../runtime/runtime-api.d.ts)

**English** | [简体中文](runtime-api.zh-CN.md)

Web pages access the host through the runtime namespaces on `window.reaper`. Distribute `reaper.d.ts` and `runtime-api.d.ts`.

Await `reaper.lifecycle.ready` to observe the handshake.

For direct SDK calls and synchronous control flow, see the [Native API Bridge](native-api.md).

All eighteen namespaces provide implemented members: the methods and readiness Promise in the inventory, plus `invoke/send/on/off` on Host Service proxies. `capabilities.runtime.reservedNamespaces` is empty. See the [API inventory](runtime-api-inventory.md).

`reaper.host` retains the Lua Backend route. `reaper.host.service(name)` routes to named native services. `reaper.events` adds native selection, track, transport, project and timeline sources. See [Native Services](native-services.md) for payloads, thread boundaries and lifecycle rules. Existing Clipboard, Drag & Drop, Window/Dock/Focus and System interfaces remain unchanged.

Use `transaction.withUndo` to group related edits into one undo step.

`system.getCapabilities()` and `debug.getDiagnostics()` include `webRuntime.crossOriginIsolation` and `webRuntime.browser`. They await a cached per-document browser probe. The handshake snapshot may still contain untested `null` fields. See [field semantics, errors and lifecycle](frontend.md#app-level-cross-origin-isolation).

## Files and clipboard

`reaper.fs` provides `readText`, `writeText`, `readBinary` and `writeBinary` with explicit encoding, plus overloaded `readFile` / `writeFile`, `stat`, `readDirectory`, `makeDirectory`. Text is UTF-8 and binary data is `Uint8Array`. Writes accept `{overwrite:true}` to replace an existing file; the default refuses overwrite. The same 16 MiB limits and worker-based file operations apply. Clipboard text is read/written with `reaper.clipboard.readText()` / `reaper.clipboard.writeText(text)`. Use `reaper.system.openExternal(url)` to open external URLs explicitly. Ordinary external navigation also uses the system handler. See [navigation](frontend.md#navigation).

`reaper.fs.openMedia(path)` (v0.3.8.21) returns `{url, size, type, close()}` for bounded, read-only local media playback and seeking. It does not copy the file through the binary bridge. Check `capabilities.runtime.fs.mediaURLs` and release the descriptor when unused. Grants expire on document navigation/reload/close. See [media access, limits and platform coverage](browser-media.md#native-media-paths-v03821).

### Batch text reads and change detection

Use `typeof reaper.fs.readTextBatch === 'function'` to detect support on older hosts. Read up to 128 UTF-8 files in one directory per call. Use direct filenames without path separators or colons. On Windows, names ending in a dot or space return `INVALID_PATH`. Group multiple directories separately. Empty input returns an empty array for a valid directory.

```js
const names = ['config.json', 'cues.csv', 'subtitles.srt']
const results = await reaper.fs.readTextBatch('assets', names)
results.forEach((result, i) => {
  if (result.error !== undefined) console.warn(names[i], result.error)
  else console.log(names[i], result.text.length)
})
```

An invalid directory, invalid list or more than 128 names rejects the request. Results preserve input order and duplicates. A single file can return `INVALID_PATH` (including symbolic links), `FILE_NOT_FOUND`, `FILE_ENCODING`, `FILE_IO` or `BUFFER_LIMIT`. The worker reserves up to 4 MiB of source bytes in input order. Smaller later files may still fit. Retry an oversized item with `readText` up to 16 MiB. Use `readBinary` for binary files.

For incremental refresh, `readDirectory(path, {versions:true})` optionally adds a string `version` to each regular file. Compare only for equality at the same path. Missing or changed tokens require a fresh read. Remove cache entries absent from the listing. Tokens reflect filesystem metadata and can miss changes on filesystems with coarse timestamps. Reads and listings do not form an atomic snapshot. Always check actual content before overwriting.

## Window and lifecycle

On Windows and macOS, new windows automatically become visible after their initial native frame is prepared. `getState().visible` stays false while presentation is pending, independently of `reaper.lifecycle.ready`. A pending `hide()` suppresses automatic display until `show()` or `focus()`. Closing cancels pending display, including during lifecycle cleanup. The `window-state-changed` event reports the eventual visibility change. Linux retains the v0.3.8.10 window display behavior without a pending first-frame stage.

`reaper.window` provides `open(path)`, `openDev(url)`, `getSize`, `setSize(width,height)`, `getPosition`, `setPosition(x,y)`, `show`, `hide`, `getState`, `setTitle`, `setIcon`, `setIconVisible`, `focus`, `setDocked`, `isDocked`, `setKeyboardCapture`, `setDawKeyboard`, `setShortcutRouting`, `close` and `reload`. Use `setDocked(true)` to dock and `setDocked(false)` to undock; both return the actual docked state, so successful undocking returns false. New-window methods resolve to a window ID; controls act on the calling window without an ID. Bounds are outer window dimensions and screen coordinates in native desktop units, not CSS pixels. Size limits are 100–16384; coordinates are -1000000–1000000, clamped to the desktop work area except for frameless Linux overlays, which permit display overscan. Docker geometry belongs to REAPER: setters reject with `WINDOW_DOCKED`. Hiding affects the App container, not the entire REAPER window.

Use `await reaper.window.getMaxRefreshRate()` to read the highest refresh rate reported for the window’s display across all available resolutions, in Hz. It returns `null` when the display modes are unavailable, including on XWayland.

```js
await reaper.window.setSize(900, 700);
const stop = await reaper.lifecycle.on('before-close', async () => {
  await reaper.fs.writeFile('settings.json', JSON.stringify(settings), {overwrite:true});
});
await reaper.lifecycle.on('cleanup', () => worker.terminate());
```

Lifecycle events are `before-close`, `before-reload` and `cleanup`; all run before document destruction. Await registration. Callbacks may return Promises and receive `{reason,timeoutMs}`. The relevant before-* and cleanup callbacks start together and are awaited concurrently; place ordered save/release work in one callback. The combined deadline is 2000 ms, with native fallback cleanup regardless of callback failures. Close cannot be vetoed. Apps without listeners close directly. Do not recursively close/reload from cleanup callbacks.

Native close buttons, bridge close requests and same-document reloads participate. The bridge remains usable during cleanup. Reload invalidates old requests, handles, subscriptions and audio jobs. Forced unload/process exit/crash cannot guarantee asynchronous persistence; pagehide only attempts synchronous cleanup with reason `unload` and timeout 0. Persist important state during normal operation.

On Windows, macOS and Linux, the WebView context menu contains **Dock <App> in Docker** (checked when docked), **Reload**, **Find**, **Open DevTools** / **Hide DevTools**, **Float DevTools** / **Embed DevTools**, **Open HTML Folder** and **Close <App>**. Mode switching is disabled while DevTools is hidden. Default browser menu entries, including Inspect, are hidden without disabling the underlying capabilities. Page `contextmenu` handlers and `preventDefault()` remain effective. Title-bar and Docker tab menus use the same actions and docking state. Menu labels use the current window title, falling back to the App name. Reload and close use the existing lifecycle. The Windows title-bar system menu uses the same App name and docking state. All docking entries use the same integration as `setDocked()` and preserve the current document.

**Open HTML Folder** opens the directory of the local HTML displayed in that window, including a child page opened with `reaper.window.open(path)`. Development server URLs have no local folder mapping. **Reload** and **Find** use Ctrl+R and Ctrl+F on Windows/Linux, or Command+R and Command+F on macOS. The DevTools visibility item shows Ctrl+Shift+I (Option+Command+I on macOS). macOS also accepts the Ctrl combinations. The Windows Find menu command requires a WebView2 runtime with the Find API.

### Window titles

The native window follows the top-level page's HTML `<title>` and subsequent `document.title` changes:

```html
<title>SendFlow</title>
```

```js
document.title = 'SendFlow — Mixer';
await reaper.window.setTitle('SendFlow'); // Explicit native-window override.
```

Priority is an explicit `setTitle()` override, then a nonempty page title, then the App name. `instanceKey` and named-window `id` never supply the title. Missing, removed or blank page titles restore the fallback. Automatic titles remove NUL and surrounding whitespace and truncate to 256 UTF-8 bytes without splitting a character.

`setTitle()` retains its existing contract: 1–256 UTF-8 bytes without NUL, returning `Promise<boolean>`. It overrides automatic synchronization for the lifetime of the window, including reloads and instance reuse, without changing `document.title`. Invalid calls leave the title and automatic synchronization unchanged. Closing and reopening creates fresh title state. Automatic updates are asynchronous and apply to floating windows, Docker labels and single-tab floating Docker captions, including when saved docking is restored before the page loads. Background title updates do not select an inactive tab.

### Window icons

Declare a favicon in `<head>` to set the native host-window icon automatically:

```html
<link rel="icon" type="image/svg+xml" href="logo.svg" sizes="any">
```

The Runtime selects the last supported `rel="icon"` declaration whose `media` matches, including `rel="shortcut icon"`. It follows changes to declarations, `<base href>` and media queries. Removing all eligible declarations restores the default window icon. An initially absent declaration preserves the current Runtime icon. It does not probe `/favicon.ico`.

PNG, ICO and SVG are supported. Specify `type` for URLs without a supported extension. Relative URLs resolve against `document.baseURI`, including `<base href>`. App `reaweb:` URLs, HTTP(S), data and blob URLs use browser `fetch`, subject to CSP `connect-src` and CORS. Failed loads leave the current icon intact and report a Console warning.

Use `setIcon()` for an explicit override:

```js
await reaper.lifecycle.ready;
await reaper.window.setIcon('logo.svg');
```

`setIcon(path)` sets the calling host window’s icon and resolves to `true`. It accepts local `.png`, `.ico` and `.svg` files, including absolute paths. Relative paths resolve from the current App root (`reaper.app.getRootPath()`). URLs are not accepted. Files are limited to 4 MiB and decoded raster dimensions to 4096 × 4096.

Once a valid `setIcon()` request is queued, automatic synchronization stops for the current document, even if loading the file fails. A successful override lasts for the window session, including reloads and navigation. If no override succeeded, a new document resumes automatic synchronization. Invalid files leave the last applied icon intact. A newer request replaces an older pending request, which rejects with `ICON_SUPERSEDED`.

Both paths share the same size limits and native rendering. The Runtime retains the source, rendered images and visibility for the window session, reapplying them after Dock/Undock, native host or floating-window recreation, and reloads. It decodes images off the UI thread and renders SVG in memory at native icon sizes, rerendering from the retained source when DPI changes. It writes no temporary images. Use self-contained SVG artwork with text converted to paths.

```js
await reaper.window.setIconVisible(false);
await reaper.window.setIconVisible(true);
const { iconVisible } = await reaper.window.getState();
```

`setIconVisible(boolean)` defaults to `true` and resolves to `true` on success. Hiding immediately removes the title-bar icon and its reserved space, including the default startup icon, without clearing the current icon or requiring Dock/Undock. Icon updates continue while hidden. Showing restores the current icon. The setting survives docking, native window recreation and reloads within the same window session. On Windows, exiting fullscreen restores the title-bar icon and its visibility setting.

On Windows, macOS and Linux, a floating Docker title bar follows the active WebView's icon and visibility setting. Switching away, undocking or closing restores the container's original icon state. Dockers embedded in REAPER retain the WebView's configuration without changing REAPER's main window icon. Windows applies small and large window icons. macOS uses the window's document proxy icon and does not change REAPER's application/Dock icon. Linux sets the window's icon and requests title-bar icon removal through window-decoration hints. The theme/window manager determines whether those hints remove the icon and its space. Docked tab labels use REAPER's presentation. These APIs do not modify HTML favicon declarations.

## Events

Event names are validated against the handshake `capabilities.events`. An unadvertised name rejects with `UNKNOWN_EVENT`, and a missing event list rejects with `SCHEMA_MISMATCH`. The `frame` event has no initial snapshot or replay. See the [frame channel contract](host-api.md).

`await reaper.events.on(name, callback)` returns an async disposer. Use the recommended kebab-case names from v0.3.9.63 onward. Compatibility names remain available with their existing payloads and behavior. Each subscribed name receives its own callback and can be unsubscribed independently.

The event catalogue includes:

| Name | Meaning |
| --- | --- |
| `track-added`, `track-deleted` | Changes to current-project track GUID sets, after establishing a baseline |
| `track-selection-changed` | WebUI receives the project epoch, selected-track count and revision. `selectionchange` and `track-selected` remain available. External Clients can subscribe under the same name and receive the Native Monitor payload. The WebUI compatibility name `trackSelectionChanged` still returns that payload. |
| `project-changed` | Refresh Item or Take data when the active project changes. Callbacks report the project epoch and change count, without identifying individual edits. |
| `playback-state-changed` | Play-state changes separate from continuously moving position |
| `tempo-changed` | Current master tempo, not individual tempo-map edits |
| `marker-changed`, `fx-changed` | Native change notifications requiring a refresh; not every plugin-internal mutation |
| `project-loaded` | Host-observed project load generation; tab switches use `project-changed` |
| `project-saved` | Observed current project file update and clean state, excluding Undo-only serialization and backup files; not exactly-once delivery |
| `theme-changed` | Theme colors and CSS variables |

Host callbacks only update thread-safe counters. REAPER queries and JS dispatch remain on the main thread. Fallback scans are subscription-driven and incremental. Native track-selection notifications and project change counters are checked on each main-thread tick. Selection polling remains as a 100 ms fallback for silent edits. Other state scans run around 100 ms and theme checks around 500 ms. Delivery is asynchronous and bounded by the host scheduler, scan budget and WebView response time. Track/load/save transitions have no historical replay. Same-name notifications may coalesce, so GUID arrays are not a lossless delta journal. Other events can supply initial snapshots. Close/reload clears subscriptions.

## Dialogs, theme and debug

`reaper.dialog.openFile`, `saveFile` and `selectFolder` wrap the standard REAPER `GetUserFileName` native dialogs. Options: `title`, `initialPath`, `filters:[{name,extensions:['wav','flac']}]`. Cancellation returns null. Saving selects a path without writing it. REAPER interprets initial paths; prefer absolute ones. A missing host function rejects with `API_UNAVAILABLE`.

`reaper.theme.getColors()` returns `{available,colors,cssVariables}` for background, text, highlight, panel and border. `reaper.theme.apply(element?)` applies and follows `--reaper-*` variables; its disposer restores prior inline values. `reaper.events.on('theme-changed', callback)` subscribes without applying styles. Missing theme APIs return documented fallback colors and `available:false`; REAPER's theme is never modified.

`reaper.debug.log/warn/error` write bounded previews to REAPER's console and a 200-entry per-window log. `inspect` handles circular values. `getLogs` and `getDiagnostics` expose JS/native errors, request IDs, document generations, cleanup state and audio job counts. Uncaught JS errors and unhandled rejections are recorded without replacing console. Nothing is uploaded.

`reaper.debug.openDevTools()` requests showing the inspector on Windows, macOS and Linux. On macOS, unavailable native Inspector controls reject with `DEVTOOLS_UNAVAILABLE`. See [DevTools](devtools.md) for shortcuts, layouts and the `getDiagnostics()` field `devtools`. [Startup timing](devtools.md#startup-timing) documents `startup` milestones and the JSFX-only `jsfxObserver` cumulative counters.

## Audio

```js
const info = await reaper.audio.getFileInfo('/path/to/audio.wav');
const waveform = await reaper.audio.getWaveform(info.path, {points:1024});
const track = await reaper.audio.getSelectedTrackRef();
const meter = track ? await reaper.audio.getTrackMeter(track) : null;
```

File information contains path, sampleRate, channels, bitDepth, duration (seconds) and format. Unknown/not-applicable bit depth is null. Decoders come from REAPER. Audio sources must have 1–32 channels; MIDI is not decoded as audio.

Waveform options are points (1–8192, default 1024), start and duration in seconds. The default covers the whole file. The result adds start, rangeDuration, points, requestedPoints, peaksPerSecond and data: one `{min:number[],max:number[]}` per channel. Values are linear amplitude. Draw point i at `start + i / peaksPerSecond`, using actual returned points. Top-level duration remains the complete file length. Empty/out-of-range requests fail.

Jobs own independent PCM sources without adding tracks/items. REAPER calls stay on the main thread; peak building advances one native step per tick, with JSON encoding on the existing worker. There are at most 8 queued jobs and a 120-second waveform deadline. Close/reload releases sources and finishes active peak builders. Individual host decoder calls cannot be preempted and may still block on slow storage. REAPER may create its own `.reapeaks` data; ReaWebAPI adds no waveform cache.

Track meters return per-channel peak and peakDb; silence is null in dB. They are snapshots, not RMS/LUFS or an audio stream. Deleted/foreign-document handles are rejected. Errors include `AUDIO_UNSUPPORTED`, `AUDIO_PEAKS_UNAVAILABLE`, `AUDIO_INVALID_DATA`, `AUDIO_TIMEOUT`, `FILE_NOT_FOUND` and `QUEUE_LIMIT`. Unavailable peaks never become fabricated silence. For continuous Peak/True Peak, RMS, LUFS and LRA, use the [built-in Meter](native-streams.md#built-in-meter--loudness-analyzer).

### Reading audio files

`reaper.audio.openSource(path)` opens a local audio file without creating a track or media item. Check `capabilities.runtime.audio.fileSources` before use. Each handle includes the file metadata returned by `getFileInfo`. Up to four handles per document and sixteen per runtime can stay open. The available formats depend on the installed REAPER decoders. File reads use bounded main-thread decoder calls. Cancellation takes effect between calls. Seek precision, channel mapping and resampling depend on the decoder. Use these methods for analysis and file processing. For live FX input, keep using the existing audio streams.

```js
const source = await reaper.audio.openSource('reference.wav');
try {
  const first = await source.readSamples({start: 1, frames: 1024, sampleRate: 48000, channels: 2});
  console.log(first.startFrame, first.frames, first.samples);

  let peak = 0;
  for await (const block of source.readChunks({startFrame: 0, chunkFrames: 4096})) {
    for (const sample of block.samples) peak = Math.max(peak, Math.abs(sample));
  }
  console.log(peak);
} finally {
  await source.close();
}
```

`source.readSamples(options)` returns one `ReaWebAudioBlock`. Specify `start` in seconds or `startFrame` as a zero-based frame on the output sample grid. The default is frame 0. The decoder uses the source rate and channel count unless you set `sampleRate` (integer Hz, 1–768000) or `channels` (1–32). A read defaults to the largest block that fits 262144 interleaved samples. For stereo this is 131072 frames. Read the actual frame count from `frames`. At the end of the file the block can be short or empty and `eof` is true.

`source.readChunks(options)` returns an async iterator. Set `frames` to limit the total number of frames and `chunkFrames` to limit each block. Omit `frames` to continue to the end. Each iteration requests one block, and stopping the loop leaves the handle open. Each block has its own interleaved `Float32Array`. Access channel `c` at frame `i` with `block.samples[i * block.channels + c]`.

`source.close()` cancels an outstanding read and releases the decoder. Closing again is safe. Reloading or closing the document also releases its handles. Pass an `AbortSignal` as `signal` to cancel a read without closing the handle. Cancellation rejects with `AbortError` and code `AUDIO_ABORTED`. A simultaneous read on the same handle fails with `AUDIO_BUSY`. Use separate handles for independent positions.

## App identity, data and system

New in v0.3.10.19, `reaper.app.getInfo()` returns the whole metadata and path snapshot in one call. The individual `getName()`, `getVersion()`, `getId()`, `getRootPath()` and `getDataPath()` methods remain available. All return Promises. Every HTML field below is optional.

```html
<head>
  <meta charset="utf-8">
  <meta name="application-name" content="My Mixer">
  <meta name="reawebapi-version" content="1.2.0">
  <meta name="author" content="Ada">
  <meta name="description" content="Track controls">
  <title>My Mixer · Tracks</title>
</head>
```

```js
await reaper.lifecycle.ready
const { id, name, version, author, description, type, entry, rootPath, dataPath } =
  await reaper.app.getInfo()
```

Ordinary Apps use the main entry’s `application-name`, static `<title>` or directory name in that order. JSFX uses its first `desc:` or directory name. The Runtime reads the first 64 KiB of UTF-8 source. Each text field is limited to 1024 bytes. `version` follows `N.N.N[-suffix]` with a 128-byte limit. Missing or invalid optional fields return `null`. Windows share the App snapshot until the last window closes. Changing `document.title` affects only that window.

`type` is `ordinary`, `jsfx` or `dev`. `entry` is the relative main entry or `null` in development. `rootPath` is the absolute local resource directory or the local launch base in development. The Runtime assigns `id` automatically and uses the URL in development. See [copies, moves and upgrades](frontend.md#resource-origin-and-storage).

`getDataPath()` returns `<REAPER resource>/ReaWebAPI/Apps/<appId>/Data`, created for the App independently of web resources and browser caches. Paths are native absolute paths, without a promised trailing separator. Use the existing file API, for example `await reaper.fs.writeText((await reaper.app.getDataPath()) + '/settings.json', '{}', {overwrite:true})`. This directory is intended for configuration, cache and state; trusted Apps can still access other local paths. Directory creation failures reject with `APP_DATA_UNAVAILABLE`; subsequent filesystem failures retain normal file errors.

`system.getPlatform()` returns `windows`, `macos` or `linux`. `getArchitecture()` describes the running extension process, including emulation: `x64`, `arm64`, `x86`, `arm`, or `unknown`. `revealInFileManager(path)` resolves an existing local file/directory relative to the entry directory, or accepts an absolute path. Windows Explorer/macOS Finder select it; Linux uses FileManager1 ShowItems, falling back to opening its parent when unavailable. Resolves true when the OS accepts the request, not when its UI has finished loading. Errors include `INVALID_PATH`, `FILE_NOT_FOUND`, `REVEAL_FAILED`.

## Native drag/drop and callback removal

The namespace is **`reaper.dragDrop`** (camelCase), without a `dragdrop` alias. `startFiles(paths)` starts a native **copy** drag of 1–256 existing regular files; relative paths use the entry directory, duplicates are removed. `startText(text)` starts a native copy drag of nonempty text, up to 16 MiB UTF-8 without NUL. Both return `Promise<boolean>`: true for an accepted copy, false for cancellation/rejection. Acceptance does not guarantee that the target imported or decoded a file. ReaWebAPI never deletes source files or automatically inserts REAPER items.

Start from a pointer/mouse-down handler while the left button remains held; resolve file selections before that gesture. Do not invoke it from a click (the button is already released). An absent gesture rejects with `DRAG_GESTURE_REQUIRED`; only one native drag runs at a time (`DRAG_BUSY`). Closing destroys the source; reloading invalidates its old Promise. Backend errors reject with `DRAG_FAILED` or `HOST_UNAVAILABLE`.

```js
button.addEventListener('pointerdown', event => {
  if (event.button !== 0) return;
  event.preventDefault();
  reaper.dragDrop.startFiles([selectedAudioPath]).catch(error => reaper.debug.error(error));
});
const dropped = payload => console.log(payload.files, payload.text, payload.x, payload.y);
const dispose = await reaper.events.on('native-drop', dropped);
await reaper.events.off('native-drop', dropped);
await dispose(); // Still safe after off.
```

`reaper.events.on('native-drop', callback)` returns an asynchronous disposer. The callback receives `{files:string[], text:string, x:number, y:number}` with absolute native file paths (incoming directories allowed), optional text as an empty-or-populated string, and viewport CSS coordinates. It reads no file contents. Native OS/REAPER sources must offer standard file or text data; proprietary REAPER object formats are not decoded. The receive side captures drops while subscribed; with no subscription, normal WebView DOM drop handling applies. Native drops have no initial snapshot/history replay and are not coalesced. Close/reload clears listeners. Windows requires WebView2 native additional-file-object support; unsupported runtimes reject subscription with `HOST_UNAVAILABLE`.

`events.off(name, callback)` returns `Promise<void>` and removes all registrations of that exact callback for that name, including pending registration; other callbacks/names are unchanged. Missing registrations are a no-op. Callback execution already in progress is not aborted. The disposer returned by `events.on()` cancels an individual subscription. `debug.log` writes entries at the `info` level.

## HTML entry validation and example

Run `python tools/validate_app.py examples/runtime-features/runtime-demo/index.html` in the source tree or `python tools/validate_app.py runtime-demo/index.html` in the SDK. This read-only check inspects a local HTML or HTM entry and its static metadata without launching it. The check uses the first valid value for each field, collapses ASCII whitespace and preserves `&nbsp;` as a nonbreaking space. Invalid optional metadata produces a warning and follows the Runtime fallback rules. Invalid entries fail validation. Only open trusted code.

Run reawebapi-runtime-demo.lua beside [Runtime Studio](../examples/runtime-features/runtime-demo/index.html) for an unbundled example covering windows, events, theme, dialogs, audio waveform, manual meters, diagnostics and cleanup-state persistence.

## Host messages

`reaper.host.send(message)` returns `Promise<boolean>`. Strings are sent unchanged. Other JSON values are serialized before entering the per-window Lua queue. Native rejection, including queue overflow, rejects the Promise. Receive Lua text with the existing event API:

```js
await reaper.events.on('message', text => {
  const state = JSON.parse(text);
  render(state);
});
await reaper.host.send({ type: 'setVolume', value: 0.5 });
```

Messages are FIFO, without coalescing, initial snapshots or replay. The current document owns both queues. Close/reload clears them. Limits: 1 MiB UTF-8 per message, 256 pending messages per direction, 16 MiB total queued payload per window. See the [Lua contract](host-api.md#lua-message-bridge) and [Lua backend example](../examples/backends/lua-backend/README.md). The existing pure JavaScript Runtime workflow remains available.

Native Streams and platform additions: [English](native-streams.md) · [中文](native-streams.zh-CN.md).

`reaper.window.open(path, {hidden:true})` preloads a new child window. `show()` displays without forcing focus and `focus()` displays and focuses. Both retain their existing return types. See [hidden startup](host-api.md#hidden-startup) for capabilities, Dock restoration and readiness.

`window.open(path, options?)` also accepts initial `frameless` and `resizable` flags. `getState()` and `window-state-changed` report these flags and `framelessActive`. See [frameless windows](host-api.md#frameless-windows) for native drag regions, capabilities and Docker behavior.

`window.open(path, {transparent:true})` requests creation-only desktop Alpha. Window state includes `transparent` and `transparentActive`. Inspect `capabilities.runtime.window.transparency` before creating a window. See [transparent windows](host-api.md#transparent-windows) for native requirements, failures and Dock persistence.

## Chunked file export

`fs.openWrite(path, options?)` provides sequential writes, commit, abort and status, with up to 1 MiB per chunk and 64 GiB per file. Existing whole-value file APIs remain limited to 16 MiB. See the [file export contract](file-export.md).

## Known folders

Since v0.3.10.18, `reaper.fs` resolves user directories on the file worker. Each result is an absolute path or `null` if unconfigured, disabled or unavailable. Lookup never creates a directory or guarantees write access.

```javascript
const desktop = await reaper.fs.getKnownFolder('desktop');
const { documents, downloads } = await reaper.fs.getKnownFolders(['documents', 'downloads']);
const all = await reaper.fs.getKnownFolders();
```

The case-sensitive keys are `desktop`, `documents`, `downloads`, `music`, `pictures`, `videos`, `home`, `temp`, `appData`, `localAppData` and `cache`. A batch uses one request. Duplicate keys collapse and an empty list returns `{}`. Invalid arguments or unknown keys reject with `INVALID_ARGUMENT`.

Windows follows redirected Known Folders and uses roaming data for `appData` and local data for both `localAppData` and `cache`. macOS uses Application Support for both data keys and Caches for `cache`. Linux reads XDG `user-dirs.dirs` for the six content folders. Both data keys use `XDG_DATA_HOME` and cache uses `XDG_CACHE_HOME`, with their standard defaults.

## File moves

Since v0.3.9.2, `fs.moveFile(source, destination, {overwrite?:boolean})` runs on the file worker and resolves to `{source, path, bytes}`. Both paths independently accept entry-directory-relative or absolute local filenames. The destination parent must exist. Directories, URLs, NUL and final-entry symbolic links are rejected. An existing destination requires `overwrite:true`. Moving a file onto itself is a no-op.

Same-volume moves use native rename or link/unlink without copying file contents. Cross-volume moves stage a complete copy on the destination volume, publish it, then remove the source. They are not atomic as a whole. If source removal fails after publication, `FILE_MOVE_PARTIAL` indicates both files may remain. Files may exceed the 16 MiB bridge read/write limit. Callers must avoid concurrent writes to the source while moving.

```javascript
const source = await reaper.dialog.openFile();
const destination = source && await reaper.dialog.saveFile();
if (source && destination) await reaper.fs.moveFile(source, destination);
```

## Space routing

Ordinary Apps and JSFX Web UI both use `reaper.window.setDawKeyboard(boolean)` to override routing for the current window, and `getState().dawKeyboard` to read its current state. No per-control setup is needed. Other windows and `setKeyboardCapture` remain independent.

| Page type | Initial configuration | Default when omitted |
| --- | --- | --- |
| Ordinary App | `dawKeyboard` launch option | `false` |
| JSFX Web UI | `JSFX_WebUI.dawKeyboard` in the association JSON | `true` |

Pass `dawKeyboard: true` to `ReaWeb_OpenEx` or `reaper.window.open` for an ordinary window. Only boolean values are accepted. JSFX sets `dawKeyboard`, `crossOriginIsolation` and `videoHighRefreshRate` under `JSFX_WebUI` in its [association JSON](jsfx-webui.md#launch-settings).

```js
await reaper.lifecycle.ready;
// Optional override of the initial value for this page only.
await reaper.window.setDawKeyboard(true);
const enabled = (await reaper.window.getState()).dawKeyboard;
```

Navigation or reload restores the window’s launch setting before `lifecycle.ready` resolves. JSFX rereads its association JSON. Runtime overrides never write configuration. Reusing a cached JSFX page retains its override until that page reloads. A missing or invalid JSFX association rejects the reload handshake with `JSFX_ASSOCIATION_INVALID`.

When enabled, unmodified Space outside editable fields uses REAPER's current main-section shortcut binding. Text inputs, textareas, contenteditable, editable controls in open or closed Shadow DOM, and IME composition retain browser behavior. Other keys and newly pressed modified keys retain existing handling. A held Space retains its initial owner. Blur or disabling the switch releases a host-owned key.

## Realtime subscriptions

`reaper.realtime` provides read-only subscriptions to transport, track controls and FX parameters at requested rates up to 120 Hz. See [Realtime sources](realtime.md) for scheduling, timestamp semantics and cleanup. FX parameters can also be written with `reaper.audio.getFxRef()` and `reaper.audio.setFxParameterLatest()`.

Creation options `layer`, `mouseMode`, `mouseRegions` and current-window setters `setMouseMode`, `setMouseRegions` control [overlay layers and native mouse routing](window-overlay.md).

Standalone Apps can opt into broader Main-section shortcut routing with `window.setShortcutRouting(true)`. Lua uses `ReaWeb_SetShortcutRouting(id, enabled)`. Defaults and text/IME behavior are specified in [overlay keyboard routing](window-overlay.md#main-shortcut-routing).

## Project video

`reaper.video` exposes shared project video frames through Native Streams. Only verified REAPER builds are supported. See [Video Preview](video-preview.md) for installation, API, rendering and platform limits.
