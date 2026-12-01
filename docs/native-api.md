# Native API Bridge

Open local HTML from REAPER with `reaper.ReaWeb_Open(path)` as usual. Local Web and JSFX WebUI windows have full Native access by default, including host files and actions. Use `reaper.native.run()` to invoke SDK functions from the page.

`ReaWeb_GrantNative(path, access)` can restrict a canonical entry for the current REAPER process. Read is bit 1, write is bit 2, and JavaScript execution is bit 4. Every nonzero mask requires read access. Pass 0 to disable Native access or 32767 to restore defaults. A window opened from a page can use at most the caller's access at the time of opening. Reload keeps the window's permissions and invalidates the previous document's handles. Development URLs and external clients cannot use the bridge.

Local Web and JSFX WebUI pages can embed same-app files with `iframe` and `object`. A same-origin child page can use `parent.reaper.native`, sharing the parent window's permissions and handles. Cross-origin HTTP(S) frames have no bridge access. The page's content security policy, the target site's embedding policy, and the WebView still govern rendering, including PDF support.

```html
<iframe src="./settings.html" title="Track settings"></iframe>
<object data="./signal-flow.svg" type="image/svg+xml"></object>
```

Optional grants use bit 8 for reading serialized project state, 16 for host UI settings, 32 for joystick input, 64 for entry-local media snapshots, 128 for hardware MIDI notes, 256 for host actions, 512 for shared devices and configuration, 1024 for project file I/O, 2048 for shared script and render diagnostics, 4096 for SDK file paths and host media decoders, 8192 for MIDI messages beyond notes, and 16384 for shared extension namespaces and configuration strings. Hardware output also requires bit 128 and MIDI action dispatch requires bit 256. UI changes and hardware sends also require write access. Reducing a grant invalidates existing document resources. `describe()` reports `extraGrant`, the supported mode in `constraint`, and the declaration line in `sdkLine`.

Without bit 4096, media snapshots accept a canonical integer PCM WAV or an 8-bit RGB/RGBA PNG with image-data chunks only, up to 2 MiB. WAV sources read the private copy until destruction. PNG dimensions are limited to 512 × 512. Snapshot normalization can scan up to 250 ms within a WAV snapshot. High-resolution peak reads in snapshot mode require a WAV of at most 250 ms. Bitmap reads copy up to 8192 pixels. DSP interfaces with virtual destructors are released on document teardown.

`await reaper.native.has(name)` checks the host export and SDK-specific grants. `describe(name)` reports the SDK signature, parameter directions, allowed keys, numeric write ranges and any reason for an unavailable call. `runAvailable` also checks the execution grant required by `run()`. The offline reference lists every SDK declaration and the technical basis for each exclusion. The platform package includes the generated inventory at `ReaWebAPI/native-api.json`.

Use the official SDK function names and argument order inside `run()`. Use `()` for a function with no arguments and integer 0 for the current project. Object returns are document-owned handles or null. Keep handles opaque. A project change, a deleted object or a different document invalidates them. A document can retain 4096 identities per project. Enumerate project tabs by index, or pass −1 for the current project. A null filename and zero capacity skip the filename output. Pass the SDK-typed initial value for each `inout` parameter and null for each `out` pointer. For a string buffer, pass its capacity in bytes as the next argument (up to 262144 for text, including the terminating NUL). Scalar returns are direct, void returns null, and output parameters produce `{returnValue, out}`. Signed 64-bit values use `{int64: "decimal"}`.

`ValidatePtr` and `ValidatePtr2` return `false` for null, stale or wrong-type object handles. For `ValidatePtr2`, use `0` or `null` for the active project, or pass a live project handle.

`GetMediaItemInfo_Value`, `GetMediaItemTakeInfo_Value`, `GetMediaTrackInfo_Value` and `GetTrackSendInfo_Value` return a typed handle or `null` for documented object properties such as `P_TRACK`, `P_SOURCE` and `P_DESTTRACK`. Numeric properties return numbers. A source returned by `P_SOURCE` is borrowed from its take.

The SDK registry is generated from the official headers. Static exclusions have an `exclusionCode` and `exclusionDetail`. Where present, `writeWhen` identifies the zero-based boolean argument that selects write mode.

For an output parameter marked `omitOutput` in `describe()`, `{omit: true}` passes a C++ null pointer and returns `null` for that field. Passing `null` alone still allocates an output slot. Use `null` with capacity `0` to omit either text output of `EnumProjExtState` or the filename from `EnumProjects`. For `EnumProjExtState`, either text output can write into a document buffer of the supplied capacity. `CountTracks(null)` also selects the current project.

`GetTakeMarker(take, index, null, 0, null)` reads the source position and color with the name buffer omitted. Pass `{omit: true}` as the last argument to read only the position.

`GetArmedCommand(null, 0)` reads the currently armed action ID with the section-name buffer omitted.

`GetTrackName`, `GetTrackSendName` and `GetTrackReceiveName` return `false` on Windows when the name buffer is omitted with `null, 0`, including for an existing track or route. If a fixed UTF‑8 text buffer splits the last character, the text contains only the complete characters. A document buffer retains the SDK's original bytes.

On Windows, `EnsureNotCompletelyOffscreen` accepts signed SDK coordinates for saved rectangles. Extended coordinates require ordered edges and dimensions that fit in signed SDK integers.

`GetItemEditingTime2` accepts `{omit: true}` for either output. A returned source handle remains valid only for the current edit and project revision.

Pass a null output placeholder or a document buffer to `GetTrackMIDILyrics`. REAPER can grow either buffer. A document buffer keeps its handle and receives the SDK bytes. Read the text and SDK-reported size from `out`. Lyric output is limited to 256 KiB.

The host UI grant opens native REAPER dialogs. Pass initial text and byte capacity to `GetUserInputs` and read `out.retvals_csv`. The action grant can dispatch installed scripts and custom actions. Project file I/O can import media, save projects and replace serialized object state. Project changes invalidate pending requests and existing object handles. Authorized synchronous interactions charge up to 1 ms of host time to the execution budget and check cancellation on return. Release document-owned resources with `reaper.native.release(handle)` or `release(handle)` inside `run()`.

The legacy `GetSetTrackState*`, `GetSetItemState*` and `GetSetEnvelopeState*` APIs read into document buffers that begin with a NUL byte. Nonempty input requires write and project file I/O access.

`GetSetMediaTrackInfo` accepts indexed fixed-lane playback properties such as `C_LANEPLAYS:0` and the boolean `B_HEIGHTLOCK` property. Set `I_HEIGHTOVERRIDE` before locking the track height.

`GetSetProjectNotes` uses the byte capacity when reading. When writing, the SDK ignores it. Pass UTF-8 text or a NUL-terminated document buffer.

Without host file access, `image_resolve_fn`, `resolve_fn`, and `resolve_fn2` validate the full entry-local path before writing to the supplied buffer. The byte capacity includes the terminator. `resolve_fn2` requires host file access to use an optional search directory.

Native callbacks run in C++. Audio hooks expose block statistics, local OSC callbacks collect bounded packets, and screenset callbacks save and restore bytes. Use `reaper.native.read(handle)` or `read(handle)` inside `run()` for these registrations and preview state. Preview playback pins its source until the host confirms a stop.

`DuplicateCustomizableMenu` returns an owned menu in `out.destmenu`. Call `read(handle)` for its nested command structure. Leaf items contain `command` and submenus contain `children`. Release the copy when finished.

`AddCustomizableMenu(id, null, null, false)` registers a context menu under a document-scoped identifier. `kbd_reprocessMenu(menu, section)` refreshes shortcut labels for commands in the selected action section, including nested menu items.

`GetCurrentProjectInLoadSave()` returns the project active in the host's load or save context. It returns `null` outside that context.

Typed spectral fields written through `GetSetMediaItemTakeInfo` return the SDK value after the write. Boolean fields accept and return booleans. Read-triggered spectral commands run once per call.

`plugin_register('csurf_inst', 'stats')` registers a document-owned control surface. Pass its handle as `ignoresurf` to `CSurf_Set*` broadcasts. `null` includes all surfaces. `read(handle)` returns the count and most recent value for each supported event. For `playstate`, bits 1, 2 and 4 represent play, pause and record. Remove the surface with `plugin_register('-csurf_inst', handle)` or `reaper.native.release(handle)`.

`CreateLocalOscHandler(null, 'queue')` creates a document-owned handler for sending OSC to REAPER and receiving host feedback. `read(handle)` drains up to 16 packets of at most 1,024 bytes each. `DestroyLocalOscHandler(handle)` closes the handler and invalidates its token.

Open a device with `CreateMIDIInput(device)` or `CreateMIDIOutput(device, streamMode, delay)`. REAPER recommends using devices that are closed in MIDI preferences. Output `delay` is an initial value in hundredths of a millisecond and is retained for the output's lifetime. Use `BeginBlock` and `EndBlock` around timed stream sends. Release device handles when finished.

`PeakBuild_Create` and `PeakBuild_CreateEx` consume the idle owned PCM source on success. Its handle expires immediately. Pass `null` as the source to feed planes through `method(builder, 'ProcessSamples', planes, frames, channels, offset, stride)`. Release a finished builder to flush its cache before opening a reader. The two builders and `PeakGet_Create` accept up to 64 channels and 768 kHz.

`CalculateNormalization` accepts finite dBFS or LUFS targets. `AdvancePlaybackPosition` accepts a positive sample rate and SDK `int` frame count. The predicted step must fit in a signed SDK sample count. Read the updated block length from `out.max_spls`.

`CalculatePeaks` and `CalculatePeaksFloatSrcPtr` accept `{channels, rate, samples, start?}` and `{channels, rate, points, start?}` with matching channels and time spans. The peak rate can be fractional. `samples` accepts up to 8,192 inline values or `{buffer, frames}` for up to 1 MiB of interleaved PCM. Encode managed samples as little-endian float64 for `CalculatePeaks` and float32 for `CalculatePeaksFloatSrcPtr`.

`ClearPeakCache()` invalidates REAPER's global peak caches. Open readers may retain their existing peak data until the last reader of that cache is released.

`Dock_UpdateDockID`, `GetConfigWantsDock`, and `DockWindowAddEx` resolve Docker identifiers within the same entry. Set the preference before opening the named window. `DockWindowAdd` and `DockWindowAddEx` still register the window when `allowShow` is `false`. `DockWindowActivate` and `DockWindowRefreshForHWND` accept `'self'` or a live host-window handle. Obtain a fresh handle if a host window closes and reopens.

Inline MIDI data uses arrays of bytes (0–255) with an exact input length. Inline audio output returns up to 8,192 interleaved values. GUIDs use brace-delimited strings. Each document can own 16 resources including audio accessors and bitmaps. Release them with the corresponding SDK destructor. Borrowed media sources depend on their owner and project revision. Window handles are checked against their live host role. Active MIDI editor handles also require the same take. A metronome pattern beginning with `SET:` requires write access. Full access uses shared extension-state sections. A mask without bit 16384 scopes sections to the entry and limits names and keys to 96 ASCII letters, digits, underscores, periods or hyphens. Changing projects, revoking access or closing the document releases owned resources.

`TimeMap_GetMetronomePattern` accepts `.` for a skipped beat in `SET:` patterns. Supply one symbol per beat in the active time signature.

```js
const trackCount = await reaper.native.run('return CountTracks(0);');
```

`run(source, input = null)` takes a JavaScript function body and optional plain JSON data. The host executes a single return call directly when it can prove the result is equivalent, as in the example above. Other bodies run in QuickJS-NG on the REAPER main thread. Both paths use the same grants, SDK adapters, and result format. SDK calls are synchronous inside the body. Local declarations follow normal JavaScript scoping. Pass dynamic data through `input`. The executor has no browser globals, OS modules or timers.

```js
const result = await reaper.native.run(`
  const count_tracks = CountSelectedTracks(0);
  const tracks = [];
  for (let i = 0; i < count_tracks; i++) {
    const track = GetSelectedTrack(0, i);
    const volume = GetMediaTrackInfo_Value(track, "D_VOL");
    if (volume < input.threshold) continue;
    const fx = [];
    const n = TrackFX_GetCount(track);
    for (let j = 0; j < n; j++) fx.push(TrackFX_GetEnabled(track, j));
    tracks.push({volume, fx});
  }
  return {count_tracks, tracks};
`, {threshold: 0.5});
```

With bit 4096, file arguments are forwarded to REAPER, including absolute paths and project prefixes. Relative paths then follow host resolution. `GetSet_ArrangeView2` accepts SDK screen coordinates and finite time values. FX lookup accepts installed names and relative JSFX identifiers. `TrackFX_AddByName` and `TakeFX_AddByName` accept SDK insertion positions. `TrackFX_SetParamNormalized` accepts 0–1. `describe()` lists permitted attribute and named-configuration keys.

`SelectProjectInstance` and `Main_openProject` return normally after changing the active project or loading a replacement. Make the project change the last SDK call in a `run()` and obtain new object handles in the next request. Finish any managed Undo gesture before changing projects.

`GetSubProjectFromSource` returns a handle for the open project linked to a subproject media source. Pass the handle to `SelectProjectInstance` before accessing objects in that project. Removing the originating media source invalidates the handle.

`RecursiveCreateDirectory` accepts a nonnegative safe integer or `{uint64: "decimal"}` for the SDK's ignored `size_t` parameter.

For the last two arguments of `MIDI_GetTextSysexEvt`, pass `null, 0` to omit the message buffer and keep the length output, or `null, null` to omit both. Windows REAPER 7.86 returned type `-2` for the tested text event when the buffer was omitted. Supply a positive capacity to read the event type and bytes together.

Pass a document buffer and a byte capacity of up to 1 MiB to `MIDI_GetAllEvts`, `MIDI_GetEvt`, `MIDI_GetTextSysexEvt`, or `MIDI_GetRecentInputEvent`. A successful read returns the same handle in the output field and the SDK byte count in the paired size field. Only the returned byte range is replaced. Read it with `ReadBytes`. On Windows REAPER 7.86, `MIDI_GetAllEvts` could return success with a truncated stream when given a small buffer.

`MIDI_GetHash` and `MIDI_GetTrackHash` return the hash in `out.hashOut`. Setting `notesonly` to `true` excludes CC edits from the hash. In the MIDI editor's event-list view, pass `list_cnt` to `MIDIEditor_GetSetting_int` for the row count and `list_X` to `MIDIEditor_GetSetting_str` for the description of row `X`, starting at zero.

`MIDI_InsertEvt`, `MIDI_SetEvt`, `MIDI_InsertTextSysexEvt`, and `MIDI_SetTextSysexEvt` also accept a document buffer and a byte count of up to 1 MiB. Inline MIDI buffers keep their 64 KiB capacity limit.

Each script task allows 32 KiB of source, 256 KiB each of input and result, 8 MiB of engine allocations, 192 KiB of JS stack, 2048 SDK calls and a 25 ms cooperative deadline. The bridge queues at most 256 requests per window. An executing host call can overrun the deadline. Host synchronization for focus changes, MIDI item creation and FX changes marked as host interactions is accounted for separately. An exception, cancellation or timeout leaves completed writes in place. Errors include a code and, for execution failures, phase, last API, call count and execution status. A task never opens an Undo block or retries a write. Split long jobs or use ReaScript. Use the Realtime Service for subscriptions and high-frequency controls.

The local Web example uses `ReaWeb_Open` and filters selected tracks by volume. For the JSFX demo, copy the SDK’s `jsfx/examples/native-api` directory under `Effects` and open the effect editor. Its toggle changes the first FX on the first selected track.

Docking accepts `"self"` for the standalone document window. `OpenMediaExplorer` accepts an entry-local file or, with host file access, an SDK path. Its return value indicates whether a window opened. `LICE__SetFromHFont` accepts `{family,height,weight?,italic?}` and transfers font ownership to LICE. `kbd_getCommandName` returns the first assigned shortcut in `out.s`. Custom menu IDs are entry-scoped and persist for the host session.

`Dock_UpdateDockID(id, -1)` resets the Docker preference for the entry-scoped identifier. `my_getViewport(null, null, wantWorkArea)` queries the default monitor. On Windows, a reference rectangle can use signed 32-bit coordinates.

`GetPreferredDiskWriteMode` returns the initial write buffer count in `out.nb` and the maximum in `out.nbMax`. The SDK mode and block size are in `out.mode` and `out.bs`.

Pass `{value: commandId}` as the second argument to `kbd_RunCommandThroughHooks` to read the final SDK command ID in `out.actionCommandID` and the hook result in `returnValue`. Passing the command ID as an integer returns the hook result directly.

`MarkTrackItemsDirty` forwards both SDK arguments. If a track is supplied, REAPER uses it. Passing `null, null` leaves the project's dirty state and revision unchanged on Windows REAPER 7.86.

`InsertMediaSection` and `RenderFileSection` accept source fractions from -0.5 to 1.5. REAPER determines the resulting section. Call `RenderFileSection` with playback inactive and a rate from 0.00125 to 512.

Use `realloc_cmd_register_buf(bytes, capacity)` for a document-owned buffer of up to 1 MiB. Supply up to 64 KiB of initial bytes and resize with `realloc_cmd_ptr(handle, capacity, newSize)`. For ranges, use `method(buffer, 'WriteBytes', byteOffset, bytes)` or `method(buffer, 'ReadBytes', byteOffset, byteCount)` with up to 16,384 bytes per call. `native.read(handle)` reads the whole buffer up to 64 KiB. `realloc_cmd_clear(handle)` releases it. Supported text output parameters also accept the handle and their documented capacity. Native realloc registrations are balanced before returning to the host.

Use `method(buffer, 'WriteDoubles', byteOffset, values)` to fill up to 8,192 finite double values at an eight-byte aligned offset.

`GetColorTheme(index, defaultValue)` accepts the integer color indices in the SDK, including the MIDI piano-key and off-screen note colors. `GetColorThemeStruct(null)` returns enumerable integer colors by name and the native structure size in `out.szOut`.

`GetIconThemeStruct(null)` returns toolbar bitmap dimensions and the native structure size. `GetIconThemePointer(name)` reports presence and includes a sampled bitmap preview for recognized toolbar icons. `GetIconThemePointerForDPI(name, scale)` uses SDK scale units, with `256` representing 1:1. Pass `null` for the toolbar snapshot at that scale.

`__mergesort(base, count, recordSize, comparator, scratch)` sorts fixed-width records stably. Pass a byte array of up to 64 KiB for a sorted copy in `out.base`. To sort up to 1 MiB in place, pass a document buffer handle or `{buffer, offset}` with a byte offset. `out.base` returns the original handle or range. Pass `null` to let REAPER allocate scratch, or supply a managed range of at least `count * recordSize` bytes. Base and scratch can share a buffer when their byte ranges are disjoint.

Define a synchronous JavaScript comparator inside `run()` to use a custom ordering. It receives two byte-array copies and returns a finite negative number, zero, or a positive number. Comparisons must be consistent and cannot call the SDK. If the comparator throws, returns an invalid result, or exceeds the execution budget, staged writes to managed `base` and `scratch` are discarded.

```javascript
const sorted = await reaper.native.run(`
  return __mergesort(input.records, 3, 2,
    (a, b) => (a[0] % input.mod) - (b[0] % input.mod), null)
`, { records: [5, 10, 4, 20, 1, 30], mod: 4 });
// sorted.out.base is [4, 20, 5, 10, 1, 30].
```

```javascript
const sorted = await reaper.native.run('return __mergesort(...input)', [
  [0, 3, 255, 254, 0, 1], 3, 2,
  { fields: [{ offset: 0, type: 'i16', endian: 'big' }] }, null
]);
// sorted.out.base is [255, 254, 0, 1, 0, 3].
```

Pass `'asc'` or `'desc'` for whole-record byte comparison. `fields` takes up to 16 keys in priority order. Supported types are `i8`, `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64`, `f32`, `f64` and `bytes`. Byte fields require `width`. Numeric fields default to `endian: 'little'`, and every field defaults to `order: 'asc'`. Floating-point zeros compare equal. NaNs compare equal and sort last in ascending order. The comparator runs synchronously in the bridge.

`MIDI_SetAllEvts` also accepts a document buffer and an exact packed byte count of up to 1 MiB. Fill the buffer in chunks and submit the complete MIDI record stream once.

`GetAudioAccessorSamples`, `GetMediaItemTake_Peaks` and `PCM_Source_GetPeaks` accept a document buffer in the last argument for up to 131,072 doubles. The named output returns the same handle. Read ranges with `method(buffer, 'ReadDoubles', byteOffset, valueCount)`, using an eight-byte aligned offset and at most 8,192 values per read. The original `null` output form still returns up to 8,192 inline values. The peak layout is the SDK's interleaved maximum, minimum and optional spectral blocks.

Native peak blocks accept `{channels, rate, points, start?, sampleRate?, includeMin?, extras?}`. `sampleRate` is a rendering hint, and `includeMin: false` omits the minima buffer. Pass up to two `{type, buffer}` entries with distinct document buffers. Use `null` to leave a slot empty, as in `[null, {type, buffer}]`. Per point and requested channel, reserve 4 bytes for `s` (spectral peaks), 8 for `r` (raw loudness), 192 for `g` (spectrogram), 1,536 for `G` (high-resolution spectrogram), or 1 for `m` (MIDI display). Spectrogram blocks are channel-interleaved at each point. The result preserves slot positions with `null` or `{type, buffer, points, bytes}`. Use `ReadBytes` for the raw payload. For a single `s` buffer, the `spectral` shorthand returns `spectral: {buffer, points, bytes}`. Its little-endian words contain frequency in the low 15 bits and tonality in the next 14 bits.

The source decides which requested blocks to produce. Windows REAPER 7.86 returned standalone stereo `g` at 40 and 80 points per second after rebuilding the cache. It also returned `g` paired with `G`. Tested built-in MIDI sources, including one source retaining two SMF Format 1 tracks, returned `m` display bytes in the first slot and zero points in the second. A native fixture source populated the second slot through the same adapter. Use `MIDI_GetTextSysexEvt` for complete MIDI text events. On that host, direct C++ and bridge calls to `HiresPeaksFromSource` returned waveform points and zero spectral points for the tested WAV and AAC sources. The AAC peak cache returned 16 spectral points under both FFmpeg and VLC.

`GetPeaksBitmap` accepts `{channels, rate, points, max, min?, sampleRate?, mode?}` and renders up to 1024 × 1024 pixels into a document-owned bitmap. By default, the width cannot exceed `points`. Modes `0` and `1` draw peaks and waveforms. Modes `2`, `3`, and `4` draw MIDI notes, drums, and drum triangles. MIDI drawing accepts one channel with values from 0 to 127. On Windows REAPER 7.86, omitting `min` drew the tested MIDI modes. The tested audio peak and waveform modes returned null and left the bitmap untouched when `min` was omitted. `LICE_CreateBitmap` and `LICE__resize` accept dimensions up to 1024 × 1024. Rectangular reads and writes transfer at most 8,192 pixels per request.

With explicit audio arrays, set `upsample: true` to draw wider than `points`. The bridge repeats each channel's extrema over its original time bin and scales the peak rate proportionally. The expanded arrays are limited to 8,192 samples each. Use `minFromMax: 'mirror'` to derive a symmetric lower envelope from nonnegative maxima. It can be combined with upsampling and requires `min` to be absent or null.

Pass `{source, channels, rate, points, start?, sampleRate?, mode?, includeMin?, minFromMax?}` to read and draw peaks in one host task. Supply a live PCM source handle and the requested channel count. By default, the valid points must cover the bitmap width. Audio uses the source's minima by default. Set `minFromMax: 'mirror'` to derive minima from nonnegative maxima, including when the source returns maxima only. This option requires `includeMin` to be omitted or true and works with `resample: 'envelope'`. Insufficient points or missing required minima returns `null` without drawing.

Set `extrema: 'decoded'` on a live audio source to compute both extrema from an independent PCM decoder at its source sample rate. Use matching channels and a nonnegative start in seconds. The peak rate cannot exceed the source sample rate, and a draw can decode up to 131,072 interleaved values. A partial tail contributes its available samples. This mode requires minima and can be combined with `resample: 'envelope'`.

For longer ranges, set `extrema: 'paged'` to obtain a scan handle. Call `method(scan, 'Step')` until it returns `{status: 'ready', frames, bitmap}`. A pending step returns `{status: 'pending', frames}`, with the number of frames read so far. Each step processes up to 32,768 interleaved values, and one scan supports up to 8,388,608. The source and any supplied destination bitmap must remain live until completion. The scan draws only at completion. Set `verifySource: true` to require a source data hash from `PCM_SOURCE_EXT_GETHASH`. The bridge checks it before and after each read step. A changed hash invalidates the scan before drawing. Release the scan to cancel or discard it.

Set `verifySource: 'revision'` to require the monotonic content revision defined in `reaweb_pcm_source.h`. The provider must advance it on every content change, including changes that restore earlier bytes. A provider without the requested verification selector returns `NATIVE_UNAVAILABLE`. For larger scans, pass `segments: 2` up to `16` with revision verification. Each segment covers up to 8,388,608 interleaved values with a whole-frame boundary. Steps include `completedSegments`. All segments use one peak grid and draw once after the final revision check. Releasing the scan, its owned source or its destination bitmap also releases the scan decoder.

Use `verifySource: 'snapshot'` for available WAVE or AIFF files when host file access is granted. The default byte limit is 256 MiB. Windows also accepts FLAC, MP3, Ogg Vorbis and WavPack on a local fixed drive, with `snapshotMaxBytes` up to `1073741824`. The file worker checks available space and holds a lock on the original during copying. `Step` can return `{status: 'pending', stage: 'snapshot', frames: 0}` while copying. On Windows, a copy write error makes `Step` fail with `NATIVE_RESOURCE`, releases the original file lock and removes the partial copy. The destination bitmap is unchanged. Start a new scan to retry. Releasing the scan, owned source or destination cancels outstanding work. macOS and Linux require an atomic filesystem clone with a 256 MiB ceiling.

Set `resample: 'envelope'` to fit the available audio peaks to the bitmap width. Reduction keeps each bin's maximum and minimum per channel. Expansion repeats source bins. With a source handle, the draw covers only the points returned by REAPER, including a partial read at the source tail. An empty read returns `null`.

To draw MIDI directly from a live PCM source, pass `{source, channels: 1, rate, points, mode, start?, sampleRate?, includeMin?}`. The bridge queries the source and draws in the same host task to preserve REAPER's MIDI drawing context. `includeMin` defaults to `true`. The draw width must fit the point count returned by the source.

`LICE_GetPixel` and `LICE_PutPixel` accept signed SDK integer coordinates. For an out-of-bounds coordinate or a null bitmap, a read returns zero and a write leaves the bitmap unchanged.

`LICE_CreateBitmap` and `LICE__resize` accept zero dimensions for an empty bitmap. Resize it to a nonempty extent before drawing pixels.

`LICE_SimpleFill`, `LICE_ClearRect` and `LICE_MultiplyAddRect` accept signed SDK integer coordinates and a null bitmap. A seed outside the bitmap or an empty rectangle leaves pixels unchanged. On scaled bitmaps, the scaled rectangle dimensions must fit in a signed SDK integer. `LICE_MultiplyAddRect` checks that WDL's fixed-point conversion and arithmetic fit in a signed SDK integer for the affected pixels.

`LICE_FillRect` accepts signed SDK integer geometry and a null bitmap. A nonpositive width or height leaves pixels unchanged. `LICE_DrawRect` and `LICE_BorderedRect` accept signed geometry on unscaled bitmaps when the endpoints and clipping differences fit in SDK integers. On scaled bitmaps, their coordinate limits are ±1024 and ±512, respectively, with positive dimensions up to the same limit. The three rectangle functions accept alpha from 0 to 1.

`LICE_CombinePixels` accepts negative alpha and alpha above 1 in additive mode, including source alpha. The SDK's fixed-point intermediates must fit in signed integers. Other blend modes accept alpha from 0 to 1.

`LICE_Blit` accepts signed SDK integer geometry on unscaled bitmaps and clips to both bitmaps. An empty copy or null bitmap leaves pixels unchanged. Scaled bitmaps accept coordinates from −1024 to 1024 and positive dimensions up to 1024.

`LICE_Line`, `LICE_LineInt`, `LICE_ScaledBlit` and `LICE_RotatedBlit` accept coordinates up to 1024 in magnitude on supported bitmaps. In `LICE_ScaledBlit`, a negative source or destination dimension flips that axis.

`LICE_ClipLine` accepts signed integer coordinates, including empty or reversed clipping rectangles. The intermediate values used by the SDK and its written endpoints must fit in a signed SDK integer. Read the output endpoints even when the SDK returns `false`.

`LICE_Blur` accepts signed SDK integer coordinates and clips the request to both bitmaps before calling the host. An overlapping source and destination retains the SDK's in-place behavior. A null bitmap or a clipped region smaller than 2 × 2 leaves pixels unchanged.

`LICE_DrawChar`, `LICE_GradRect`, `LICE_RoundRect`, `LICE_FillCircle`, `LICE_Arc`, `LICE_Circle`, and `LICE_DrawGlyph` also accept geometry up to 1024 pixels. On Windows, `LICE_DrawChar` accepts signed character values. Negative values produce no glyph. Pass a document buffer to `LICE_DrawGlyph` with one alpha byte per glyph pixel.

`LICE_FillConvexPolygon` accepts 3–64 vertices, with both coordinate arrays matching `npoints`. Polygon coordinates and the fractional endpoints of `LICE_ThickFLine` range from −1024 to 1024. Thick line widths range from 1 to 512 physical pixels.

The same coordinate range applies to `LICE_DrawCBezier`, `LICE_FillCBezier`, `LICE_FillTriangle`, `LICE_FillTrapezoid`, and `LICE_DrawText`.

```javascript
const samples = await reaper.native.run('return realloc_cmd_register_buf([], 80000)');
try {
  const block = await reaper.native.run(
    'return GetAudioAccessorSamples(...input)', [accessor, 48000, 1, start, 10000, samples]
  );
  if (block.returnValue === 1) {
    const tail = await reaper.native.run('return method(...input)', [samples, 'ReadDoubles', 72000, 1000]);
  }
} finally {
  await reaper.native.release(samples);
}
```

The icon theme queries copy toolbar metadata from the published IconTheme prefix. Named entries report presence, with sampled pixels for recognized toolbar bitmaps. Drawing-context handles can target LICE operations while their system bitmap is live. The legacy screenset name uses the typed state callback. `LICE_LoadPNG` and `LICE_LoadPNGFromResource` accept a destination bitmap and return the same handle on reuse. The resource loader accepts a host resource name or ID on Windows. `ShowPopupMenu` accepts a track or item handle when the menu name specifies that context.

`LICE__GetBits` returns `{width, height, pixels}` for up to 8,192 pixels, or `null` when the bitmap has no pixel storage. Use `method(bitmap, 'ReadPixels', x, y, width, height)` or `method(bitmap, 'WritePixels', x, y, width, height, pixels)` for rectangular regions of an owned LICE bitmap. Coordinates start at the top left. Rows contain packed SDK pixel integers and each call handles up to 8,192 pixels. Writing requires Native write access.

`PCM_Sink_ShowConfig(config, size, parent)` accepts an installed encoder's four-byte tag or the complete configuration returned by a dialog in the same document. Pass the exact byte count and use `'self'` or a verified host window handle as parent. Use `native.read(handle)` to copy the configuration and `native.release(handle)` to close the dialog. `PCM_Sink_Create` and `PCM_Sink_CreateEx` accept up to 64 channels and 768 kHz, subject to encoder support.

The registry contains 879 REAPER 7.86 declarations. `describe(name).constraint` documents parameter and platform limits. `AddRemoveReaScript(add, section, path, commit)` and `ExecProcess(cmdline, timeoutmsec)` forward the supplied SDK arguments after confirmation in REAPER. Both require host UI and action grants. Commands, paths and process results share the Native payload limits. REAPER displays a `ReaScriptError` diagnostic after the active ReaScript exits. Lua's termination prefix belongs to the Lua wrapper. `SetRenderLastError` supplies a diagnostic for REAPER to consume during output sink creation.

LICE blits accept WDL blend modes and the bilinear, source-alpha, and ignore-scaling flags. Channel-copy modes apply to `LICE_Blit`. `SetMouseModifier` accepts the SDK's reset value `-1` and the `1024` bit for command selection and movement flags. Pass a Boolean to write a `B_*` property through `GetSetRegionOrMarkerInfo`.

`WDL_VirtualWnd_ScaledBlitBG` accepts a bitmap or `{bitmap, margins?, outside?, alphaFlags?}` and WDL region flags. Margins use one-based `[left, top, right, bottom]` values. Keyboard accelerator messages accept `{key, down, system?, repeat?, scanCode?, extended?, altContext?, previous?, time?, point?}`. `AddCustomizableMenu` accepts the name of a registered native `accel_section` or `null` for the main action section. An out-of-range `joystick_getpov` index on a valid device returns the SDK sentinel `655.35`.

Encoder configuration, Undo snapshots, transport and solo changes, FX operations, docking, the action selector, and audio and MIDI device initialization run on the main thread. Their synchronous host work is accounted for separately from the JavaScript budget.

For `GetSet…Info_String`, pass null or initial text for a query and read the named field in `out`. Writes take a string and return the SDK boolean. `ResolveRenderPattern` accepts a null path. Pass null and zero capacity to query the required size, then read the filenames from `out.targets`.

Use `method(handle, name, ...args)` with owned SDK interfaces. Submit interleaved samples to a configured pitch shifter with `BufferDone(samples)` and read them with `GetSamples(frames)`. `ResamplePrepare(frames, channels)` returns the required input count, and `ResampleOut(samples, outputFrames)` returns interleaved output. Use `Extended` with an official `RESAMPLE_EXT_*` integer for resampling mode, feed direction, preallocation or fractional reset. Feed mode takes a boolean. Pitch shifters accept channel-limit and output-BPM operations. PCM sinks accept planar samples through `WriteDoubles` and expose format, bit depth, rate adjustment, block time and peak methods. `Extended` returns the SDK status for format-specific operations. MIDI event lists accept `{frameOffset, bytes}` and use a byte cursor.

For managed DSP blocks, pass `{buffer, samples}` to `BufferDone` or `ResampleOut`. Here `samples` counts interleaved values. `GetSamples(frames, outputBuffer)` and `ResampleOut(input, outputFrames, outputBuffer)` return `{frames, buffer}` for the output written. Use `ResamplePrepare(frames, channels, true)` to prepare larger managed blocks. A managed block holds up to 131,072 doubles. The SDK reports the actual frame count, and a pitch shifter may return the output in several reads.

`PCM_Source_CreateFromSimple(null, relativeWavPath)` opens an entry-local WAV of up to 2 MiB. It accepts canonical integer PCM and 32-bit or 64-bit IEEE float, including their `WAVE_FORMAT_EXTENSIBLE` subtypes. Extensible integer samples use left-aligned valid bits. The decoder reads from an owned sample snapshot. Pass `({channels, rate, samples}, null)` for inline samples.

Use `method(source, 'Extended', operation, ...args)` on a live PCM source. The result includes the SDK status and named outputs.

| Selector | Additional arguments | Output |
| --- | --- | --- |
| `0x10002` (`GETEDITORSTRING`) | Index `0` or `1`, optional `null` to omit editor history | `returnValue`, `out.description`, `out.hadEditor` (null when skipped) |
| `0x10006` (`GETASSOCIATED_RPP`) | — | `out.path` (requires host file access) |
| `0x10007` (`GETMETADATA`) | Key, byte capacity | `out.value` |
| `0x10008` (`SETASSECONDARYSOURCE`) | Source handle of the destination editor's primary take, optional `{move: true}` | `returnValue`. Move also returns `out.detached` and `out.attached`. |
| `0x1000B` (`SETSECONDARYSOURCELIST`) | Array of secondary MIDI take source handles, optional `closeUnlisted` flag. Pass `[], true` to clear. | `returnValue`. Clear also returns `out.closed` and `out.remaining`. |
| `0x1000C` (`ISOPENEDITOR`) | Omit or pass `0` to query, `1` to close. Optional final `null` omits flags. | `returnValue` (SDK status), `out.flags`, `out.hidden` |
| `0x1000D` (`SETEDITORGRID`) | Whole-note division, integer swing mode, swing amount | `returnValue` |
| `0x10010` (`GETITEMCONTEXT`) | — | `out.item`, `out.take`, `out.track` (validated project handles or null) |
| `0x10004` (`SETITEMCONTEXT`) | Item and its take from the current project, for a source declaring synchronous access | SDK status |
| `0x10005` (`ADDMIDIEVENTS`) | `{events, frames, sampleRate, time?, itemTime?, playRate?, mode?, quantize?, quantizeCutoff?, pooled?}` | `returnValue` |
| `0x10012` (`GETBITRATE`) | — | `out.bitrate` |
| `0x10013` (`ENUMMETADATA`) | Index | `out.key`, `out.value` |
| `0x10014` (`GETINFOSTRING`) | Byte capacity | `out.value` |
| `0x10009` (`SHOWMIDIPREVIEW`) | Owned MIDI event list or `null` to stop | `returnValue` |
| `0x20008` (`WRITE_METADATA`) | New entry-relative path, ordered `[key, value]` pairs, flags `2` or `3` | `returnValue` |
| `0x40000` (`GETBPMANDINFO`) | — | `out.bpm`, `out.offset` (seconds) |
| `0x80000` (`GETNTRACKS`) | — | `returnValue` (track count), `out.channelMask` |
| `0x80001` (`GETTITLE`) | — | `out.title` |
| `0x80002` (`ENUMTEMPOMAP`) | Index | `out.change: {time, qn, bpm, numerator, denominator, linear}` |
| `0x80004` (`GETNOTATIONSETTINGS`) | Selector `0`, `1`, or `2` | `returnValue` and `out.keySigMap`, `out.semitones`, or `out.clef1` and `out.clef2`, respectively |
| `0x90001` (`WANT_TRIM`) | — | `out.samples` (decimal string), `out.start`, `out.end` |
| `0x90004` (`EXPORTTOFILE`) | New `.mid` or `.midi` inside the app directory | `returnValue` |
| `0x90006` (`ENUMSLICES`) | `null` for count, a slice index for its beat-snap offset, or index and `true` for an owned decoder | `out.count`, `out.bpm`, `out.offset`, optional `out.decoder` |
| `0x90009` (`GETRAWMIDIEVENTS`) | `{sampleRate, frames, start?, bpm?}` and SDK `RAWMIDI` flags | `out.events` (owned list) |
| `0x9000C` (`SETSIZE`) | Start and end quarter-note positions, optional `true` to edit the shared pool | `returnValue`, `out.start`, `out.end` |
| `0x9000D` (`GETSOURCETEMPO`) | — | `out.bpm`, `out.timeSignature` (numerator in the high byte), `out.previewTempo` |
| `0x9000E` (`ISABNORMALAUDIO`) | — | `returnValue` (SDK export classification) |
| `0x90011` (`GETHASH`) | — | `out.hash` (unsigned decimal string) |
| `0x90012` (`GETIMAGE`) | Optional approximate `{width, height}` | `returnValue`, `out.bitmap`, `out.width`, `out.height` |
| `0x90013` (`NOAUDIO`) | Omit to query `audioOnly`, or pass `null` to skip the output pointer | `returnValue`, `out.audioOnly` (null when skipped) |
| `0x90014` (`HASMIDI`) | — | `out.offset` (first MIDI event) |
| `0x90015` (`DELETEMIDINOTES`) | Minimum note length in whole notes, optional trailing-only boolean, and optional `true` to edit a shared pool | `out.deletedNotes` (verified count), `out.reportedDeleted` (SDK flag) |
| `0x90016` (`ENUMCUES_EX`) | Index | `out.cue` |
| `0x90017` (`GETGUID`) | — | `out.guid` |
| `0x90018` (`GETNOTERANGE`) | — | `out.low`, `out.high` |
| `0x90020` (`PPQCONVERT`) | Position, SDK mode 0–4 | `out.position` |
| `0x90021` (`COUNTMIDIEVTS`) | — | `out.notes`, `out.cc`, `out.text` |
| `0x90023` (`GETSUGGESTEDTEXT`) | — | `returnValue`, `out.text` (null if unavailable) |
| `0x90024` (`GETSCALE`) | SDK selector bits, optional name byte capacity | `returnValue`, `out.name` |
| `0x90026` (`GETGRIDINFO`) | — | `out.grid`, `out.swing`, `out.noteLength` |
| `0x90031` (`GETPOOLEDMIDIID2`) | — | `out.guid`, `out.users`, `out.firstTake` (validated project handle) |
| `0x90032` (`GETSETMIDICHANFILTER`) | Omit to read or pass a signed 32-bit mask to write | `returnValue`, `out.mask` on read (null if unwritten) |
| `0x90040` (`GET_LYRICS`) | Byte capacity, flags 0–3 | `out.lyrics`, `out.bytes` |
| `0x90041` (`SET_LYRICS`) | Tab-delimited beat position and lyric pairs, such as `"1.1.2\tFirst word\t"` | `returnValue` |
| `0xC0100` (`GETLAPPING`) | Sample capacity, optional document buffer | `returnValue` (sample count), `out.samples` (values or the supplied buffer) |
| `0xC0105` (`SET_IGNTEMPO`) | `{enabled, flags?, bpm, numerator, denominator}` | `returnValue` |
| `0xC0106` (`GET_IGNTEMPO`) | — | `out.tempo` with `enabled`, `flags`, `bpm`, `numerator`, `denominator` |

Advance the cue index by the SDK return value until it returns zero. Read `GETITEMCONTEXT` handles from `out` even if the source returns zero. `NOAUDIO` forwards the source status and optional audio-only flag independently. On Windows REAPER 7.86, the tested PNG and JPEG sources returned `1`, and AAC-only MP4 returned `0` with `audioOnly: true`. Source setters require write access. Tempo override accepts BPM above 0 and up to 10,000 and time-signature components from 1 to 255. Flags range from `0` to `3` and default to `0`.

`SETITEMCONTEXT` requires write access and an owned source whose native factory declared `REAWEB_SOURCE_ITEM_CONTEXT_SYNC_V1` for the exact instance it returned. Resolve `ReaWeb_DeclareSourceItemContext` through REAPER's `GetFunc` during `PCM_Source_CreateFromType`, `PCM_Source_CreateFromFile` or `PCM_Source_CreateFromFileEx`. The source may read the validated item and take during the call. The pointers expire on return. See `reaweb_pcm_source.h` in the SDK package.

```javascript
const result = await reaper.native.run(
  'return method(...input)',
  [source, 'Extended', 0x10004, item, take]
)
```

`ISOPENEDITOR` query statuses are `0` for closed, `1` for open and `2` for a secondary source. Flag bit 0 indicates a hidden editor. Closing requires write and host UI access. Query again to verify the resulting state. `SETEDITORGRID` requires write access. For example, pass `0.25, 1, 0.37` for a quarter-note grid with 37% swing. `GETSETMIDICHANFILTER` uses bit 0 for MIDI channel 1 through bit 15 for channel 16. Mask `0x8001` enables channels 1 and 16.

`SETASSECONDARYSOURCE` requires write and host UI access. Use two distinct, project-owned MIDI take sources from the active project. The default mode requires editor status `0` on the receiver and an active destination editor.

Pass `{move: true}` to detach a secondary source and attach it to the destination editor in one request. On Windows the destination can be an open inactive editor while another MIDI editor is active. The bridge verifies the destination before detaching and preserves the current focus. Windows rejects ambiguous editor membership. `returnValue` is `1` when attachment is verified and `0` otherwise. If detaching succeeds and attaching fails, the result has `out.detached: true` and `out.attached: false`. Retry from the detached state with the same option. A source already attached to the destination returns success without another detach.

On Windows, `method(primaryTake, "ActivateMidiEditor")` verifies and activates an existing MIDI editor for that take. It requires host UI access and a visible area of the target editor. It selects the target dock tab when applicable and sends an activation message to the verified editor without moving the mouse. It returns `true` when the host reports that editor as active.

For file-backed MIDI, assign the source to a project take before using editor attachment. The take then owns the source and its deletion releases it.

`method(track, "AttachMidiFile", path, primaryTake, position)` creates a temporary item and take on a track in the current project, transfers the file-backed MIDI source to the take, and attaches it to the open editor for `primaryTake`. Use an absolute path. The position is in seconds and defaults to zero. The method requires write, host UI and host file access. It uses the same editor checks as `{move: true}`.

`method(track, "AttachMidiEvents", {length, events}, primaryTake, position)` attaches an in-memory take to that editor. `length` and `position` are in seconds. Pass up to 64 KiB of `MIDI_SetAllEvts` packed bytes. It requires write and host UI access and uses the same attachment handle, release and save cleanup.

```javascript
const attachment = await reaper.native.run(
  'return method(...input)',
  [track, 'AttachMidiFile', midiPath, primaryTake, 2.5]
)
try {
  const { attached } = await reaper.native.read(attachment)
  if (attached) await editInMidiEditor()
} finally {
  await reaper.native.release(attachment)
}
```

Release detaches the source before deleting its item. Release can be repeated in the same document and project. If REAPER refuses to detach or remove the item, release returns `RESOURCE_BUSY` and can be retried with the same handle. Closing the document or switching projects retires the handle and schedules any outstanding cleanup on the host thread.

The temporary item is a normal project item while it exists. Release it before saving to omit it from the project file. To combine both steps, pass `{releaseMidiAttachments: true}` as the fourth argument to `Main_SaveProjectEx`. The mode applies to the current project, accepts flags `0` or `8`, and requires project I/O, write and host UI access.

```javascript
await reaper.native.run(
  'return Main_SaveProjectEx(...input)',
  [0, projectPath, 8, { releaseMidiAttachments: true }]
)
```

Use an absolute destination in an existing directory. Without host file access, the destination must resolve inside the app directory. The bridge releases all tracked attachments for the current project, including those owned by other documents or awaiting cleanup. If any item cannot be safely removed, the bridge returns `RESOURCE_BUSY` before invoking the SDK save. Completed releases stay in effect.

With tracked MIDI attachments, REAPER's Save Project action releases the attachments before continuing with the current writable project file. Save Project As, and saves without a writable project file, ask for a destination and confirm replacement before releasing attachments. Canceling either prompt preserves the attachments. A cleanup failure aborts the action. Bridge Save As writes the project file and sets it as the current filename. It does not offer REAPER's media copy or move options. Scheduled REAPER backups still include live project items.

For an explicit Save As with selected media, add `media` to the options. Use flag `8`, host file access and a new `.rpp` path. Supported sources are WAVE, AIFF, FLAC, MP3 and Ogg Vorbis, including a single built-in `SECTION` wrapper. The bridge copies the files into a new sibling media directory and relinks matching takes. A `SECTION` keeps its bounds and reverse state.

```javascript
const result = await reaper.native.run('return Main_SaveProjectEx(...input)', [
  0, projectPath, 8,
  { releaseMidiAttachments: true, media: { mode: 'copy', takes: [take] } }
])
```

For `mode: 'move'`, also set `exclusive: true` to declare the source files exclusive to this project. Move requires a previously unsaved project with empty Undo and Redo history and source files inside the app directory. Another open project's references, hard links and unsupported wrappers disqualify a move. The result has `files`, `removed` and `retained` path arrays. Originals are removed after verification of the saved references and file bytes.

On Windows, a move can also set `releaseCachedFiles: true` with the shared host configuration grant (bit 512). After a sharing violation, the bridge calls `reduce_open_files(2)` once to release eligible files from REAPER's shared cache, then revalidates the project references, file identity and bytes before retrying. A file still held by another handle remains in `retained`.

When a move returns `retry`, call `method(retry, 'Retry')` to finish removing retained files without saving again. The handle belongs to the original document and project. The bridge checks the unchanged saved project, open project references, adjacent backups, Undo history, file identity and file bytes. Retry returns `removed` and `retained`. Release the handle when finished.

```javascript
if (result.retry) {
  const pending = await reaper.native.run('return method(...input)', [result.retry, 'Retry'])
  if (pending.retained.length === 0) await reaper.native.release(result.retry)
}
```

The bridge creates no automatic Undo entry. An explicit Undo can remove the item and `read` then reports `attached: false`.

Call `SETSECONDARYSOURCELIST` on the source of the active MIDI editor's primary take with write and host UI access. Supply distinct, project-owned MIDI take sources from the current project. Each source must be closed or already secondary to that editor. `closeUnlisted` defaults to `false` and accepts a boolean or `0`/`1`. With a nonempty list, `true` detaches omitted sources.

The bridge clears project-owned secondary MIDI take sources with `[], true`, using individual SDK closes. It returns `1` when the primary editor stays open and no secondary sources remain, or `0` for an incomplete clear. `out.closed` counts verified detachments. `out.remaining` is `null` if the final editor state cannot be verified. Completed detachments persist across retries. On Windows, takes also enumerated by another MIDI editor are left attached. A native empty-list call in Windows REAPER 7.86 kept the current secondary sources attached.

`PCM_Source_BuildPeaks` can build caches for document-owned WAV snapshots and for owned sources opened with host file access. Once mode `0` starts a build, use mode `1` until it completes and mode `2` to finalize it.

`GETLAPPING` accepts up to 8,192 inline samples or 131,072 samples in a document buffer. Read managed samples with `ReadDoubles`. Entries beyond the returned count retain their previous values. The source selects whether lapping data is available.

`GETEDITORSTRING` and `GETSUGGESTEDTEXT` synchronously copy up to 4,095 UTF-8 bytes from verified loaded-module storage. Windows also checks that the returned address is read-only. An unverified pointer returns `NATIVE_UNAVAILABLE`.

`GETIMAGE` synchronously copies a PNG or JPEG still-source bitmap when its storage is verified to belong to a loaded module. Approximate and returned dimensions are limited to 1024 × 1024. The returned document bitmap can be read independently of the source and released with `reaper.native.release`.

`SHOWMIDIPREVIEW` accepts an owned MIDI event list or `null` to stop. It requires write and host UI access and a document-owned PCM source registered through `ReaWeb_DeclareSourceMidiPreview`. Under `REAWEB_SOURCE_MIDI_PREVIEW_COPY_V1`, the provider copies the required events before returning. Under `REAWEB_SOURCE_MIDI_PREVIEW_RETAIN_V1`, the provider may read a private bridge copy asynchronously. The provider must acknowledge stop before the copy can be reclaimed. A stop or replacement awaiting acknowledgement returns `RESOURCE_BUSY`. Release the original list after the start call. The provider must stop all readers before its source destructor returns.

`REAWEB_SOURCE_MIDI_PREVIEW_COMPLETION_V1` also lets the provider acknowledge natural completion for the generation it copied at start. `method(source, 'AuditionStatus')` polls the provider on the host thread and returns `{active, generation}`. The generation is a decimal string, and `active` means the provider has yet to acknowledge release of the current list. The host polls outstanding lists during its normal ticks, including when the page makes no calls. The bridge releases its private list after the matching generation is acknowledged or the provider confirms stop.

`WRITE_METADATA` requires write and host file access. It saves to a new file below the entry directory. Flag `2` replaces metadata and is the default. Flag `3` merges supplied metadata. Use metadata keys appropriate to the source format. The bridge accepts up to 256 pairs and 64 KiB of key and value storage.

For MIDI sources, `GETNOTATIONSETTINGS` selector `0` copies up to 8,192 native key-map values in groups of four. Selector `1` reads the display transposition in semitones. Selector `2` returns the raw unsigned clef bytes. An unwritten clef is `null`. Windows REAPER 7.86 wrote only `clef1`, including after reopening a project that retained an independent lower-staff clef change.

`method(list, 'ReadRange', cursor, count)` returns `{events, next, done}` from an owned MIDI list. `method(input, 'GetReadBuf', cursor, count)` copies a page of the current device buffer. Start at byte cursor 0 and follow `next`. Each page carries up to 256 events and 48 KiB of event payload. A device cursor applies until the next buffer swap.

`GETRAWMIDIEVENTS` reads a project-owned MIDI take with up to 65,536 frames. Pass `1` for notes, `2` for unfiltered events or `3 | (channelMask << 4)` for filtered channels. Release the result list after reading it.

`ADDMIDIEVENTS` uses a document-owned event list. `mode` defaults to `-1` (literal append). Use `-2` to append without applying default CC curves, `0` for overdub, `1` for replacement or `0x10000 | channelMask` for channel-targeted replacement. Overdub and replacement require ordered events with at least three bytes per event and complete note pairs within one block. Set `pooled: true` to apply these modes to a shared event pool.

For overdub and replacement, pass a positive quarter-note grid as `quantize`, or pass `{quantamt, quantstrength?, swingamt?, range_min?, range_max?, sizemode?, movemode?}`. Strength is 1–100 with a default of 100. Swing is 0–100 and defaults to 0. The range limits are ordered percentages and default to 0–100. Size mode `0` preserves length and `1` quantizes the note end. Move mode `-1` moves earlier, `0` allows either direction and `1` moves later.

With quantization enabled, `quantizeCutoff` is an optional limit in seconds from the write block's start. Zero leaves the SDK limit disabled. The host can clamp both note endpoints to the same position.

`method(source, 'ConvertMidiToInProject')` embeds the active take's file-backed MIDI via REAPER in a stopped project. It requires write and host UI access, preserves item selection, and creates an Undo entry. The original MIDI file is preserved. Reacquire the source with `GetMediaItemTake_Source` before editing the converted take.

`method(source, 'BeginMidiWrite', {sampleRate, time?, mode?, pooled?, singleCycle?, splitCycles?, subframeCycles?, cycleNotes?, overlap?, ccBoundary?, ccTolerance?, ccInterpolation?})` stages multiple blocks for an in-project MIDI take in a stopped project. `time` is in project seconds and defaults to the item start. Use full replacement (`1`, the default) or a channel mask. Pass `pooled: true` to edit all members of a shared source. The commit checks pool membership.

Use `singleCycle: true` to write within one loop cycle. Use `splitCycles: true` to split blocks at cycle boundaries. Editable CC also accepts boundaries between input frames when native PPQ mapping identifies the source cycle and every event rounds within its own range. Both modes accept shared sources with `pooled: true`. By default notes must end in their own cycle and mapped source PPQ ranges must be disjoint. Controller overwrite state resets at each cycle boundary. Edits to the source appear in each repetition. The bridge splits adjusted writes at tempo markers and subdivides gradual transitions. A commit that cannot align the frame ranges is rejected before writing. General writes allow up to 128 mapped blocks. Editable CC writes map up to 4,096 logical ranges directly and preserve the original note events. A session holds up to 64 staged blocks and 4,096 events, including generated note-offs. At the block limit, the bridge can compact earlier consecutive editable CC blocks to admit a later write. Adjacent blocks in the same segment can share storage. Editable CC ranges can share storage across fractional-frame gaps. With `overlap: "lastWins"`, backward and overlapping writes can also share storage while each range retains its original frame origin and submission order. At a fractional PPQ boundary, the bridge keeps the original logical cut. Each range retains its native rounding and overwrite order. Blocks that use different controllers retain their original per-controller write ranges when mapped. Submission order is preserved. Blocks must fit inside the item. With `splitCycles: true`, use `subframeCycles: true` and channel-masked `overlap: "lastWins"` to replace closed notes at a subframe loop seam. Each pair must round to distinct ticks in its own cycle.

With `splitCycles: true`, `cycleNotes: 'retrigger'` ends held notes before the seam and starts them at the next cycle head with the same velocity. The source ranges must remain disjoint unless `subframeCycles: true` and `overlap: "lastWins"` are both set. In that mode, each held note is split before later ranges replace the overlap. `overlap: 'lastWins'` applies channel-masked replacements in staging order. A later block replaces its source PPQ interval and keeps the portions of crossing notes outside it, with paired start and end events. Notes spanning contiguous blocks within a source cycle are paired before merging. Use `WriteRawMidi` for same-channel, same-pitch overlaps with ambiguous note pairing.

With `subframeCycles: true`, channel-masked `cycleNotes: 'retrigger'` ends a held note at the last source tick and restarts it at tick zero. Each part must occupy two distinct ticks. Channel-masked `cycleNotes: 'retrigger'` combines disjoint note ranges and editable CC. Channel-masked `overlap: 'lastWins'` also combines closed notes and editable CC. Both use `ccBoundary: 'restore'` and `ccTolerance: {editable: true, value, ticks}`. Independent 7-bit controls and complete 14-bit pairs use the existing curve and rounding rules. The note and CC edits share one undo transaction.

Use `cycleNotes: 'hold'` to append uniquely paired notes across two adjacent cycles. Write a Note On at the tail and its Note Off at the next head in contiguous blocks. The bridge preserves the source length and emits the raw event pair. Each channel and pitch must be unused in the source and appear as one pair in the session. Events must avoid the exact seam and the note must last less than one cycle. Use note-only input and omit `mode`. REAPER releases sounding notes when seeking or stopping. Starting mid-note may emit only the later Note Off.

`lastWins` replaces CC points only for channel and controller pairs written by the block. Existing points and complete curves within the interval can be replaced, and unrelated curves are preserved. By default, a replacement that cuts into a curve on the same controller is rejected. New CC values take effect before new note attacks at the same PPQ and can persist to the next point. The commit and rollback verify raw events across the entire pool.

With `lastWins`, pass `ccBoundary: 'restore'` to preserve square or linear segments outside the replacement and restore the known original value at the right edge. Independent 7-bit controllers include CC 1–31 (except 6), 70–79 and 91–95. Linear anchors require exact integer MIDI values and generated restore points must lie within the source cycle. Muted points, duplicate ticks and curves without an exact split remain restricted.

Also pass `ccTolerance: {value, ticks}` to opt in to sampled 7-bit CC boundaries. `value` is the maximum MIDI value difference, an integer from 0 to 127. `ticks` is the maximum timing difference, from 0 to 1 source PPQ tick. The bridge decodes an independent source copy at 120 BPM and 48 kHz and replaces intersected monotonic linear or Bézier segments with square events. Writes that exceed either tolerance or the event limit are rejected before commit. This mode requires a source of at most eight seconds at that timebase and a take with unit rate and zero source offset.

Add `editable: true` to `ccTolerance` to retain editable Bézier segments outside the write. Independent 7-bit lanes and complete 14-bit pairs can span multiple original segments. Source PPQ is resolved using the take's play rate and source offset. With `splitCycles: true`, the default accepts disjoint writes across two adjacent cycles. Set `ccTolerance.crossCycle` to `'lastWins'` to write in distant cycles and let later blocks replace overlapping source PPQ ranges. The session block and event limits apply. All cycles share the edited source. For a pair, send MSB then LSB at the same frame in one block. The tolerance applies to the combined value and its timing, and the native shape is stored on the MSB. The `value` limit is 16,383 for paired-only edits and 127 when a 7-bit lane is also edited.

Adjacent source ranges merge. The bridge preserves untouched anchors and tensions and checks each lane and the combined result through isolated native decoding before commit. The mode requires integral source PPQ resolution and known anchors on both sides of the write. For long lanes, the bridge validates independent windows. If merged windows exceed 16 seconds, they can split at retained anchors outside the write ranges. Each side includes the shared anchor, and native decoding must agree there. Set `ccTolerance.verificationSeconds` to 1–256 cumulative seconds per lane at 120 BPM, with 128 as the default. Each lane is limited to 768 fitted anchors. Each window starts one audio block before the preceding anchor and extends through the following anchor, up to 16 seconds at 120 BPM. Set `ccTolerance.maxAnchors` to 48–96 per window, with 48 as the default. All windows commit in one undoable transaction.

The verification range controls decoded source duration. The host task still has a separate execution deadline. A fitting timeout leaves the source and its pool siblings unchanged. For editable split-cycle CC writes, including mixed notes and CC with `subframeCycles`, call `method(session, 'Prepare')` until its status is `ready`, then call `Stop` to commit once. Preparation changes no MIDI events. The same transaction can contain discontinuous writes and explicit later-write precedence across cycles. Tempo map, take, or pool changes invalidate it. Use `Reset` or release the handle to discard staged work. Read the session to inspect `decoderWindows`, estimated `decoderStateBytes`, `tracePoints`, `controllerCacheBytes` and `reusedControllerFits` during or after preparation. Completed controller fits are retained within a bounded cache. Each final group is still verified through combined native decoding.

Controller lanes can share a cached original decoder window when the shorter window starts at the same frame and covers complete blocks of the longer window. A window with different preroll or block geometry requires independent verification before reuse. `referenceDecoderReads` counts original native reads and `sharedReferencePrefixes` counts these cache hits. Candidate curves retain independent states for fitting.

Set `ccTolerance.seam` to `'anchored'` for writes that touch the start or end of a source cycle. The original lane must have anchors at PPQ zero and the last source tick. Provide explicit replacements for the covered endpoints and retain an interior source range. A paired controller needs complete high and low bytes at each endpoint.

With `splitCycles: true`, set `ccTolerance.seam` to `'reset'` to insert a reset into an unanchored loop head. Supply a value at source PPQ zero for each edited lane. A head write can cover the first original anchor. It must leave a known right-side anchor and enough source data to restore the retained curve within the configured tolerances. The reset value persists until the next event for that controller.

Set `ccTolerance.seam` to `'tail'` to write to the last source tick without an original tail anchor. Enable `splitCycles`, supply the last tick's value for each affected lane, and leave enough original data to verify the curve to the left of the write. A paired controller needs both bytes at the last tick. Use `seam: 'both'` to apply the explicit head and tail rules in one transaction. The original interior must remain verifiable.

CC 1–31 (except 6) can also restore square 14-bit values with their corresponding low bytes. Source and incoming points must provide both bytes at the same PPQ, with the high byte first. The bridge commits both bytes in one transaction. The host sends two MIDI messages during playback. Use `WriteMidiState` for ordered Bank Select and parameter messages.

Pass `ccInterpolation: 'linear14'` to interpolate between complete 14-bit pairs across contiguous blocks in one source cycle. Keep each anchor's two bytes in the same block. At each source tick, round the full value to the nearest integer, with ties toward the next point. Value changes generate paired bytes, and the original square value is restored at the right edge of the contiguous run. `Seek`, `Reset` and cycle wrap end the run.

Use `ccInterpolation: 'linear14Cycle'` with `ccBoundary: 'restore'` to continue across one wrap between two adjacent source cycles. Each edited pair needs complete anchors on both sides and a known original value at the right edge in the next cycle. The mapped tail and head must be disjoint and leave room for the restore point. The bridge writes the interpolated pair at the cycle start and restores the original pair at the end of the run. A gap, `Seek` or `Reset` breaks the run.

- `method(session, 'Write', events, frames)` copies an owned event list, advances by the given frames, and carries note and controller overwrite state. It accepts note pairs and CC 0–119.
- `method(session, 'Seek', time)` ends held notes at the previous block's boundary and clears overwrite state before moving the staged cursor.
- `method(session, 'Reset')` discards queued blocks and returns to the original start.
- `method(session, 'Stop')` ends any remaining held notes and applies the queued blocks in one Undo entry. Intervening changes to the take's events or timing prevent the edit. Release a session handle to discard queued data or dispose of a stopped session.

`method(source, 'WriteMidiState', groups, {pooled?, replace?}?)` writes ordered state messages into a stopped project’s in-project MIDI source. Each group specifies integer source `ppq` and a 1-based `channel`. Use `bank: [msb, lsb, program]` for Bank Select and Program Change. For `rpn: [msb, lsb]` or `nrpn: [msb, lsb]`, pass either `value: [msb, lsb?]` or `step: 1` / `step: -1`, plus `restore`. Set `restore` to a prior selector object or `null` to deselect. A relative step emits CC 96 or 97. The receiver defines the parameter’s step size and bounds.

New groups are inserted in submission order before existing events at that PPQ. Pass `replace: true` to replace a complete group of the same kind at the same channel and PPQ, preserving its position and selection or mute flags in the raw write. By default, replacement requires contiguous messages. On Undo, Redo or project reload, REAPER can move Bank Select and Program Change ahead of other same-tick events. An interleaved note can then receive the new program. The batch commits as one Undo entry. Pass `pooled: true` to edit a shared source.

For a complete group interleaved with messages on other channels or with same-channel polyphonic pressure, channel pressure, or pitch bend, provide `match: [[index, flags, bytes], ...]` on the group. List the original messages in order, using zero-based indices among all raw events at that tick. The bridge verifies each slot and replaces the message in place. Other same-channel messages, system messages, stale matches, and changes to message count, status or controller number reject the batch. Exact Bank/Program matches also preserve same-channel Note On and Note Off between the matched slots.

When the surrounding notes need different programs after undo or project reload, add `separate: {programPpq, notePpq, noteMatch: [index, flags, bytes]}` to each exact Bank/Program replacement requiring that behavior. The original PPQ, new program PPQ and new Note On PPQ must be strictly increasing. The default span is 64 ticks. Set `maxShiftTicks` to a positive source-relative tick budget to allow a longer move. The new positions and each shifted Note Off must still fit the source. Each matched Note On follows the old Program Change at the original PPQ. To move a chord together, replace `noteMatch` with `noteMatches: [[index, flags, bytes], ...]`. Each pitch must be distinct and have a unique Note Off. The bridge moves each Note Off by the same amount as its Note On. Several independent groups may be separated in one transaction. Same-channel groups at one tick may be moved as an ordered suffix, leaving earlier groups in place. Each moved note must belong to its matched group, and its destination precedes the next moved Program Change. Overlapping destinations, later channel events in the destination span or ambiguous note pairs reject the whole edit.

To move nonconsecutive same-channel groups, add `separate.restore: {ppq, match}` to each move. Match the three exact Bank/Program slots of the last original group on that channel and tick. If the same write also replaces that last group in place, specify its new Bank MSB, Bank LSB and Program as `separate.restore.bank` in each affected move. Keep source order. Each restoration follows its moved Note On within `maxShiftTicks` and precedes the next same-channel event or moved Program Change. The moved and restored groups and the affected notes must be unmuted. To also move the last group, specify `separate.retainOriginal: true` on it. The original messages stay on the original tick for any unmatched unmuted notes of different pitches. Earlier restorations reference that original state. The moved state takes effect at its new Program Change tick. Native redo can reorder Bank/Program messages ahead of Note Ons at a shared tick, so retaining a middle group at that tick can change the program its remaining notes receive. The result counts three additional messages per restore in `events`.

To retain an earlier group's original program, leave at least one unmatched, unmuted note of a different pitch in that group and move every competing Bank/Program group off the original tick in the same write. Specify the destination PPQ and exact Note On matches for each moved group in source order. On the retained earlier group, use `retainOriginal: true` and omit `restore`. Only one Bank/Program group may remain at that tick on the channel. Other channels keep their independent state.

An explicit match preserves each event's selection flag. Muting must be uniform within each original group. When several complete Bank/Program or RPN/NRPN groups of the same kind share a channel and tick, match only the groups you want to replace. Supply the matches in source order with distinct slots. Unmatched groups keep their original bytes and order. All original groups of that kind must be complete.

```js
await reaper.native.run(
  'return method(GetMediaItemTake_Source(input.take), "WriteMidiState", input.groups, {replace: true})',
  {
    take,
    groups: [
      { ppq: 0, channel: 1, bank: [2, 7, 11] },
      { ppq: 480, channel: 1, rpn: [0, 0], value: [12, 0], restore: null },
      { ppq: 720, channel: 1, rpn: [0, 0], step: 1, restore: null }
    ]
  }
)
```

`method(source, 'WriteRawMidi', data, byteCount, {pooled?}?)` replaces the entire packed MIDI event stream of an in-project take in a stopped project. Pass a byte array or an owned buffer in the `MIDI_GetAllEvts` format. Use `{pooled: true}` to edit a shared source. A successful write preserves the exact event bytes and creates one Undo entry. If the host rejects or normalizes the data, the bridge restores the original stream and verifies each affected take. Overlapping note events keep their raw order.

An explicit raw stream can represent a Note On at the loop tail and its Note Off at the loop head. Keep the original source terminator and use the raw event interface to read or edit this layout. Standard note queries use the host's pairing behavior.

`SETSIZE` uses the SDK's quarter-note mode. Pass a final `true` to resize a shared pool. For shared `DELETEMIDINOTES`, pass `true, true` after the minimum note length to delete only trailing short notes or `false, true` to delete all short notes. Wrap pooled edits in `Undo_BeginBlock2` and `Undo_EndBlock2(project, label, -1)` to record Undo. These operations require write access.

`ENUMSLICES(index, true)` returns an owned decoder only when the exact source instance declares `ReaWeb_DeclareSourceSlices` during its native factory call. `method(decoder, 'GetSamples', sampleRate, channels, start, frames)` copies up to 8,192 interleaved samples. `start` is in seconds. The decoder survives parent release. Release it with `reaper.native.release`.

`PCM_Sink_CreateMIDIFile` and `PCM_Sink_CreateMIDIFileEx` accept up to 2,400 BPM and a `div` of 1–32,767 for PPQ. For SMPTE, pass the signed division word as `-frameCode * 256 + ticksPerFrame`. Use frame codes 24, 25, 29 (29.97 drop-frame), or 30 and 1–255 ticks per frame. For example, `-6360` sets 25 fps with 40 ticks per frame.

Preview descriptors accept `position` in seconds and `outputChannel`. Hardware output uses the SDK channel index and optional `1024` mono bit. Track output uses a project track index or a `track` handle with `outputChannel: -1`.

With host file access, a preview can take a file-backed WAVE, AIFF, FLAC, MP3, or Ogg Vorbis source borrowed from a project take. The preview owns an independent duplicate until playback stops.

`method(preview, 'Update', {position?, volume?, loop?})` updates a running owned preview under the SDK lock and requires Native write access. The result and `native.read(preview)` report its current position, volume, loop setting, peak and output channel.

`PlayPreview` routes to a device output and `PlayTrackPreview2` can route to a project track. Read the preview handle for its current position. Use `Track_GetPeakInfo` for the destination track's meter. Stop with `StopPreview` or `StopTrackPreview2`, respectively, or release the handle.

`PlayTrackPreview2Ex` accepts `midiTempo` from 1 to 2,400 BPM with a project MIDI take source and a destination track handle. The bridge sets the tempo on a private copy before playback. Use `StopTrackPreview2` or release the preview handle to stop. Start a new preview to change its BPM.

With an owned file-backed REX source and a destination track handle, pass `sliceTempo` from 1 to 2,400 BPM. The bridge applies this tempo to a private preview copy. `position` is the offset in seconds at the specified tempo. The host must decode the file as `REX`. In the tested REAPER 7.86 macOS arm64 and Linux x86-64 installations, the SDK opened the REX2 sample as a zero-length `WAVE` source with no audio, so these installations cannot use this mode with that sample.

With both `PlayTrackPreview2Ex` scheduling arguments set to zero, `method(preview, 'SetSliceTempo', bpm)` stops and restarts that copy at the same source beat. Looping previews preserve the beat within the current source cycle. The result is `{bpm, position, sourceBeat}`. A failed restart keeps the preview stopped at its source beat. Retry with the same handle or cancel with `StopTrackPreview2` or release.

While the project is playing, `method(preview, 'SetSliceTempo', 0)` follows its tempo map, including ramps and live edits. The bridge subdivides ramps using a default planning tolerance of 0.012 quarter notes and reschedules after confirmed seeks. An initial plan that cannot satisfy the tolerance within the scheduler limits fails before replacing the current schedule. Use the options object with `rampStep` or `rampToleranceBeats` to control subdivision. Audible timing also depends on the host clock and preview restarts.

During project playback, `SetSliceTempo` also accepts up to 4,096 ascending `{time, bpm}` points in project seconds, subject to the Native payload limit. The scheduler advances in windows of 64 points and reports `tempoSchedule.loadedThrough` on longer queues. Allow at least 100 ms before the first point and between adjacent points. `native.read(preview).tempoSchedule` reports progress and the observed project position of the last switch. The default schedule cancels its remaining points when a point is at least 100 ms late. Pausing, stopping, detected seeks and losing the preview destination cancel the remaining points. Pass `[]` to cancel the queue. Scheduling uses the main-thread playback clock with stop and restart at each point.

To append while playing, start with `method(preview, 'SetSliceTempo', {points})` and pass its `queue` token to `method(preview, 'AppendSliceTempo', {queue, points})`. A batch must follow both the last accepted point and live playback by at least 100 ms. Appending reclaims processed points. In the default mode, the 4,096-point limit applies to pending points. `total` and `applied` count accepted points and actual tempo changes. `loadedThrough` reports the current window end. Replacing, canceling or finishing the schedule expires the token. Set `waitForAppendMs` to 100–30,000 in the explicit queue options to keep the token temporarily when the queue runs out. The preview keeps its current BPM. The schedule reports `waiting` until a valid batch arrives and `appendTimeout` if the wait expires.

Set `onLate: 'catchUp'` with `{points}` or `{projectTempo: true}` to skip overdue points and apply the BPM in effect at the observed project position. The preview keeps its source beat and future points. The schedule reports `skipped` and `recoveries`. Use `onLate: 'coalesce'` to defer a late restart when another point is less than 100 project ms away. At recovery, the latest effective BPM is applied once. The policy also defers nearby subsequent scheduled switches until 100 project ms have elapsed since the last switch.

Pass `{projectTempo: true, onSeek: 'reschedule'}` to use the active project's step tempo map. Detected seeks and project loop wraps apply the destination BPM while preserving the preview's source beat. The default `onSeek` is `'cancel'`. Add `live: true` to follow tempo-map edits during playback. `tempoSchedule.seeks` counts detected jumps, `applied` counts actual tempo changes, and `updates` counts detected map edits. The project map accepts up to 4,096 BPM changes, spaced at least 100 ms apart. Dispatch advances in windows of up to 64 points. `tempoSchedule.loadedThrough` reports the window end on long maps. An incompatible live edit fails the schedule and requests that playback stop at the current source beat.

With `onSeek: 'reschedule'`, call `method(preview, 'SeekProject', projectSeconds)` to move the playing project's cursor. `tempoSchedule.seekStatus` starts as `pending`. The bridge replans from the observed playback position, reports `observed`, and applies any destination BPM change. For short requested forward seeks, it also checks whether the next-block and audible positions both reset to the target. If the clock does not confirm a jump, the request becomes `unobserved`, even if the host moved the playhead. Short native jumps can fall between playback clock observations. Source beat preservation provides no sample-accurate phase guarantee. Explicit queues can opt in with `onSeek: 'forward'`. A confirmed forward jump applies the latest effective BPM once, preserves the source beat and leaves future points queued. With `onSeek: "forward"`, backward jumps cancel the queue. Use `onSeek: "reschedule"` on an explicit queue to recover confirmed backward seeks and loop wraps. It retains up to 4,096 pending and past points combined. `historyFrom` reports the earliest supported project time. A native seek before it cancels the queue with `seekOutsideHistory`.

Pass `rampStep` (0.1–2 seconds) or `rampToleranceBeats` (0.0001–0.25 quarter notes) to approximate a project ramp with fixed-tempo segments. The bridge computes each segment's average BPM from REAPER's project beat positions. With a tolerance, it shortens segments as needed and rejects plans that exceed the tolerance within the queue size and spacing limits. `tempoSchedule.rampErrorBeats` reports the largest sampled planning error. Actual playback timing depends on host scheduling and the decoder.

`method(track, 'ManageMidiNoteRelease', {fx, output, channel, notes})` arms release of the listed pitches on a dedicated MIDI hardware channel for a CLAP track FX. Pass either the zero-based top-level `fx` index or the host's container child index. `output` is zero-based, and `channel` is 1–16. The track must already be routed to that output and channel. Reserve the channel for the tool and supply only its owned pitches. The bridge follows the FX GUID through same-track reordering and checks whether it and its parent containers remain enabled and online. It requests a scoped Note Off on bypass, removal, offline, mute, route change, page close, project switch or explicit release. `native.read(handle).status` reports `armed`, `sent` or `deviceUnavailable`. `sent` means the bridge submitted the send request to REAPER. Device loss disarms the registration when REAPER reports it. The SDK provides no endpoint delivery acknowledgement.

Moving a registered FX to another track releases its pitches on the original output. Use `ManageMidiNoteRelease` on the destination track to register that route. This operation addresses channel and pitch. Independent release of coincident voices of the same pitch requires a receiver interface that carries voice identity and acknowledges release.

For an instance-bound handoff, pass `endpointGeneration` and the decimal string `receiverInstance` together with `endpointId` when registering the destination. A changed generation or receiver instance rejects the registration before arming the channel. A channel already armed by another document returns `RESOURCE_BUSY`.

A cooperating provider can confirm the old releases and commit the verified endpoint topology before moving the FX and registering the destination. If the receiver instance retires during preflight, the commit fails and its receipt still reports confirmed releases. Use `method(handle, 'Update', {notes})` to replace the registered pitches. Removing a pitch sends one Note Off, and adding a pitch registers it for later release. Pass an empty list to release the current pitches while keeping the route armed. The result is `{status, released}`. After a device reconnects, call `ManageMidiNoteRelease` again to obtain a new handle. A host or FX can send its own Note Off, so a track mute may deliver an additional message for the same pitch.

When a cooperating FX or endpoint confirms a Note Off, include `confirmedOff` in the same `Update` that removes the pitch. The confirmed pitches must be owned by the registration and absent from the replacement list. The bridge releases ownership and skips sending those Note Offs. `released` counts messages sent by the update.

To coordinate with an FX before disabling it, call `method(handle, 'PrepareStop', {timeoutMs})` with 50–2,000 ms. It returns `{ticket, notes}` and freezes the registered notes. As the FX or endpoint reports releases, call `method(handle, 'ConfirmStop', {ticket, confirmedOff})` to record each batch. It returns `{confirmed, remaining}`, counting only newly confirmed pitches. Call `method(handle, 'FinishStop', {ticket, confirmedOff})` to record any final batch, send Note Offs for remaining pitches, and close the registration. On timeout or teardown, only pitches still pending are released. Timeout sets `native.read(handle).stopTimedOut` and closes the ticket. The caller controls the FX state.

A cooperating native endpoint can publish an ID, generation and reserved output channel through `ReaWeb_SetManagedMidiEndpoint` in `reaweb_midi_endpoint.h`. Publish each channel on the host thread after REAPER enumerates the route. One endpoint ID can reserve multiple channels on the same output, with a separate generation for each channel. Revoke the affected channels before disconnecting, changing the route or unloading. Give `ManageMidiNoteRelease` the published `endpointId` to bind the registration to that generation. After a disconnect or channel revocation, use `method(handle, 'Reconnect', {output, notes})` once the same provider publishes a newer generation for that channel and the track routes to it. Supply only notes owned on the new connection. The bridge discards the old generation's notes and reports the new generation on the handle. Use `method(route, 'ReconnectGroup', [{route, output, notes}, ...])` to rearm 2–16 such channel handles together, including the calling handle. All handles must belong to this document and to distinct channels of the same endpoint. The bridge verifies every route and generation before arming any channel. `Reconnect` and each `ReconnectGroup` entry may also include `endpointGeneration` and the decimal `receiverInstance`. A mismatch prevents the entire requested reconnection. A native endpoint can publish or revoke 1–16 distinct channels atomically using `ReaWeb_SetManagedMidiEndpointBatch` in the same header. The operation applies to one endpoint ID. A rejected batch leaves its prior publications intact. Use `ReaWeb_ReplaceManagedMidiEndpointBatch` to replace an active batch with one native call that checks every expected generation. The provider ends the old voices before a successful handoff. `ReaWeb_ApplyManagedMidiEndpointTopology` can add, remove and replace distinct channels in one registry update. Set `expectedGeneration` to zero for an inactive channel or to its active generation. For removal, pass that same generation in the replacement, with `output=-1` and `name=NULL`. A published generation must exceed the channel’s previous generation.

For provider-confirmed release, use `ReaWeb_PrepareManagedMidiEndpointTopology`, `ReaWeb_ConfirmManagedMidiEndpointTopology` and `ReaWeb_FinishManagedMidiEndpointTopology`. Prepare validates the update on the host main thread and reserves affected managed routes for 50–2,000 ms. Confirm acknowledges pitches the provider has ended. Prepare and Finish verify each target output index and name against REAPER’s current MIDI catalog. Finish applies the batch once all managed pitches are confirmed and the generations and outputs still match. The receipt preserves confirmed pitches on expiry, cancellation or invalidation. Read expired receipts within ten seconds. The handshake sends no MIDI messages.

A cooperating provider can publish a verified receiver using `ReaWeb_SetManagedMidiEndpointInstance`. Instance numbers increase per endpoint and output. Retire an instance before disconnect. Use `ReaWeb_PrepareManagedMidiEndpointTopologyForInstance` to bind preflight to the active receiver. Finish revalidates the instance and preserves already confirmed releases on invalidation.

The one-step replacement and topology calls check the destination index and name against REAPER’s current MIDI catalog before applying the batch. For an output with receiver instance history, use `ReaWeb_ReplaceManagedMidiEndpointBatchForInstance` or `ReaWeb_ApplyManagedMidiEndpointTopologyForInstance` with its active instance. Finish old voices before calling either function.

Single and batched publications also validate the current output catalog. A disconnected output can still be revoked. Staged handoffs pin the target instance and its generation at preflight, including a target that has never published an instance. A first publication, reconnection or retirement after preflight invalidates the ticket and preserves confirmed releases.

A cooperating receiver can map distinct registered MIDI pitches to independent voices at the same sounding pitch. The receiver owns that mapping for the lifetime of the notes and observes the releases on its dedicated route.

After selecting a pitch-shift submode, query `Extended` with `REAPER_PITCHSHIFT_EXT_WANT_OUTPUT_BPM` (`0x201`). When it returns `1`, pass the tempo to `REAPER_PITCHSHIFT_EXT_SET_OUTPUT_BPM` (`0x200`). In ReaReaRea, a note-length fade uses the BPM to calculate its duration.

`PCM_SINK_EXT_ADDCUE` takes a transient position or `{time, endTime?, isRegion?, name?, flags?}`. `PCM_SINK_EXT_CREATESOURCE` returns an owned `out.source` when the encoder supplies one. A derived source retains its sink until it is released.

- `method(sink, 'Extended', 0x80001, parent?, metadata?)` sends `PCM_SINK_EXT_DONE` once after writing. The optional parent is `'self'`, a verified window handle or `null`. Metadata is `null` or an ordered array of `[key, value]` string pairs (up to 128 pairs and 64 KiB). Release derived sources first. Completion requires write and host UI access. Further writes are blocked. Release the sink when finished. Metadata updates depend on the codec and may require padded metadata before sink creation.
- `method(sink, 'Extended', 0x80003, quantization)` sends `PCM_SINK_EXT_SETQUANT` with write access. Pass `null` to disable or `{doquant, movemode?, sizemode?, quantstrength?, quantamt?, swingamt?, range_min?, range_max?}`. An enabled grid takes a positive `quantamt` in quarter notes. The encoder determines whether it supports this operation.
- `method(sink, 'Extended', 0x8000A, track, source?)` requires write access and a synchronous contract declared for the exact sink by its native encoder. Pass a live track from the active project. The encoder's source-capable contract accepts an optional document-owned or validated project source. A sink with no declaration returns `NATIVE_UNAVAILABLE`.

An encoder opts in from its native factory through `ReaWeb_DeclareSinkTrackHint` in `reaweb_pcm_sink.h`. It declares the exact `PCM_sink*` that it will return on the factory thread. During `Extended` it may read the supplied objects and keep copied values. The contract prohibits keeping either pointer, forwarding either pointer to a worker or reentering code that can invalidate either object. A format tag alone carries no declaration.

`get_config_var` copies the documented host fields into `returnValue`, including the language-pack filename and ReaScript timer counter. Realtime priority is available on Linux. Use `get_config_var_string` for ordinary INI keys.

Pass the name returned by `GetEnvelopeName` to `GetTakeEnvelopeByName` for an existing take envelope. This also works with localized names.

`OscLocalMessageToHost` dispatches addresses through REAPER's default OSC patterns. Use the `CSurf_OnOscControlMessage` variants for learned action bindings. Both accept `null` for the numeric argument pointer. `CSurf_OnOscControlMessage2` also accepts `null` for the string pointer.

On Windows REAPER 7.86, `StartPreviewFade` accepts a `PlayTrackPreview2Ex` preview. A legacy `PlayTrackPreview` can play successfully and still return zero from the fade request. The deprecated `GetAudioAccessorHash` can return empty for both track and take accessors that read audio successfully. Use `AudioAccessorStateChanged` for change detection.
