# Native API Bridge

Open local HTML from REAPER with `reaper.ReaWeb_Open(path)` as usual. Local Web and JSFX WebUI windows have full Native access by default, including host files and actions. Use `reaper.native.run()` to invoke SDK functions from the page.

`ReaWeb_GrantNative(path, access)` can restrict a canonical entry for the current REAPER process. Read is bit 1, write is bit 2, and JavaScript execution is bit 4. Every nonzero mask requires read access. Pass 0 to disable Native access or 32767 to restore defaults. A window opened from a page can use at most the caller's access at the time of opening. Reload keeps the window's permissions and invalidates the previous document's handles. Development URLs cannot use the page interface. Authenticated external clients use the same C++ Bridge via the separate [WebSocket or HTTP protocol](external-native-protocol.md).

Local Web and JSFX WebUI pages can embed same-app files with `iframe` and `object`. A same-origin child page can use `parent.reaper.native`, sharing the parent window's permissions and handles. Cross-origin HTTP(S) frames have no bridge access. The page's content security policy, the target site's embedding policy, and the WebView still govern rendering, including PDF support.

```html
<iframe src="./settings.html" title="Track settings"></iframe>
<object data="./signal-flow.svg" type="image/svg+xml"></object>
```

Optional grants use bit 8 for reading serialized project state, 16 for host UI settings, 32 for joystick input, 64 for entry-local media snapshots, 128 for hardware MIDI notes, 256 for host actions, 512 for shared devices and configuration, 1024 for project file I/O, 2048 for shared script and render diagnostics, 4096 for SDK file paths and host media decoders, 8192 for MIDI messages beyond notes, and 16384 for shared extension namespaces and configuration strings. Hardware output also requires bit 128 and MIDI action dispatch requires bit 256. UI changes and hardware sends also require write access. Reducing a grant invalidates existing document resources. `describe()` reports `extraGrant`, the supported mode in `constraint`, and the declaration line in `sdkLine`.

Without bit 4096, file-based PCM sources accept RIFF/WAVE files up to 64 MiB with 8-, 16-, 24- or 32-bit integer PCM or 32- or 64-bit IEEE float, including the corresponding extensible WAV formats. Floating-point samples must be finite. The private snapshot preserves the audio format and skips ancillary RIFF chunks. PNG snapshots accept 8-bit RGB/RGBA image-data chunks up to 2 MiB and 512 × 512 pixels. High-resolution peak reads in snapshot mode require a WAV of at most 250 ms.

`await reaper.native.has(name)` checks the host export and SDK-specific grants. `describe(name)` reports the SDK signature, parameter directions, allowed keys, numeric write ranges and any reason for an unavailable call. `runAvailable` also checks the execution grant required by `run()`. The offline reference lists every SDK declaration and the technical basis for each exclusion. The platform package includes the generated inventory at `ReaWebAPI/native-api.json`.

Use the official SDK function names and argument order inside `run()`. Use `()` for a function with no arguments and integer 0 for the current project. Object returns are document-owned handles or null. Keep handles opaque. A project change, a deleted object or a different document invalidates them. A document can retain 4096 identities per project. Enumerate project tabs by index, or pass −1 for the current project. A null filename and zero capacity skip the filename output. Pass the SDK-typed initial value for each `inout` parameter and null for each `out` pointer. For a string buffer, pass its capacity in bytes as the next argument (up to 262144 for text, including the terminating NUL). Scalar returns are direct, void returns null, and output parameters produce `{returnValue, out}`. Signed 64-bit values use `{int64: "decimal"}`.

`ValidatePtr` and `ValidatePtr2` return `false` for null, stale or wrong-type object handles. For `ValidatePtr2`, use `0` or `null` for the active project, or pass a live project handle. For a `PCM_source*` borrowed from a take, the bridge checks the source lifetime in the owning project and passes the requested project to the SDK.

`SetItemStateChunk` uses the host interaction budget for loading the item state and returns the SDK result when the host finishes.
`DeleteTrackMediaItem` uses the same budget for synchronous item removal, including nested media sources.

`GetMediaItemInfo_Value`, `GetMediaItemTakeInfo_Value`, `GetMediaTrackInfo_Value` and `GetTrackSendInfo_Value` return a typed handle or `null` for documented object properties such as `P_TRACK`, `P_SOURCE` and `P_DESTTRACK`. Numeric properties return numbers. A source returned by `P_SOURCE` is borrowed from its take.

The SDK registry is generated from the official headers. Static exclusions have an `exclusionCode` and `exclusionDetail`. Where present, `writeWhen` identifies the zero-based boolean argument that selects write mode.

For an output parameter marked `omitOutput` in `describe()`, `{omit: true}` passes a C++ null pointer and returns `null` for that field. Passing `null` alone still allocates an output slot. `CountProjectMarkers` accepts either or both outputs omitted and still returns the combined count. Use `null` with capacity `0` to omit either text output of `EnumProjExtState` or the filename from `EnumProjects`. For `EnumProjExtState`, either text output can write into a document buffer of the supplied capacity. `CountTracks(null)` also selects the current project.

Independent output omission also applies to `EnumProjectMarkers`, `EnumProjectMarkers2`, `EnumProjectMarkers3`, `GetLastMarkerAndCurRegion`, `GetTempoTimeSigMarker`, `Envelope_Evaluate`, `Envelope_GetParentTake`, `Envelope_GetParentTrack`, `GetEnvelopePoint`, `GetEnvelopePointEx`, `GetMediaSourceLength`, `GetTCPFXParm`, `GetTrackState`, `GetTrackUIPan`, `GetTrackUIVolPan`, `GetTrackSendUIVolPan` and `GetTrackReceiveUIVolPan`.

`MIDI_CountEvts`, `MIDI_GetCC`, `MIDI_GetCCShape` and `MIDI_GetNote` accept `{omit: true}` independently for each output, including all outputs at once. The SDK return value is preserved.

The same omission rules apply to `GetIOSize`, `GetParam`, `GetParamEx`, `GetParameterStepSizes`, `GetPinMappings` and `GetPresetIndex` under both `TakeFX_` and `TrackFX_`, as well as `TrackFX_GetEQParam`, `TimeMap_curFrameRate`, `TimeMap_GetMeasureInfo` and `TimeMap_GetTimeSigAtTime`.

`GetEnvelopeInfo_Value` returns a typed handle or `null` for `P_TRACK`, `P_DESTTRACK`, `P_ITEM` and `P_TAKE`. Numeric properties return numbers. `GetDisplayedMediaItemColor2(item, null)` uses the active take.

`EnumPitchShiftModes(mode, null)` requires an output slot. A `true` result with `out.strOut` set to `null` means the mode is unavailable. `false` ends enumeration. A `null` result from `EnumPitchShiftSubModes` applies only to that index. Later indices may still have names.

`GetTakeMarker(take, index, null, 0, null)` reads the source position and color with the name buffer omitted. Pass `{omit: true}` as the last argument to read only the position.

`GetArmedCommand(null, 0)` reads the currently armed action ID with the section-name buffer omitted.

`GetTrackName`, `GetTrackSendName` and `GetTrackReceiveName` return `false` on Windows when the name buffer is omitted with `null, 0`, including for an existing track or route. If a fixed UTF‑8 text buffer splits the last character, the text contains only the complete characters. A document buffer retains the SDK's original bytes.

`EnsureNotCompletelyOffscreen` accepts signed 32-bit coordinates. If any coordinate lies outside ±65536, the rectangle must have ordered edges and its width and height must fit in signed 32-bit integers.

`GetTakeStretchMarker(take, -1, position, null)` finds the next marker by item position. Use `GetTakeStretchMarker(take, -1, -1, sourcePosition)` to search by source position. For an indexed read, pass `null` for both positions. `GetTrackInfo(track, {omit: true})` skips the flags output.

`GetPlayLoopCnt(project, {omit: true})` reads only the playback loop count. Pass `null` as the second argument to read `out.render_skip_loopcnt`, the skipped render pass or `-1` if none was skipped. Both counts use `int64` objects.

`GetItemEditingTime2` accepts `{omit: true}` for either output. A returned source handle remains valid only for the current edit and project revision.

Pass a null output placeholder or a document buffer with positive initial capacity to `GetTrackMIDILyrics`. REAPER can grow the buffer, and the document handle stays valid. With an SDK-scoped buffer, later SDK resizes retain the initialized prefix. Read the SDK-reported size from `out`. Results of 256 KiB or more require a document buffer and return its handle instead of inline text.

The host UI grant opens native REAPER dialogs. Pass initial text and byte capacity to `GetUserInputs` and read `out.retvals_csv`. The action grant can dispatch installed scripts and custom actions. Project file I/O can import media, save projects and replace serialized object state. Project changes invalidate pending requests and existing object handles. Authorized synchronous interactions charge up to 1 ms of host time to the execution budget and check cancellation on return. Release document-owned resources with `reaper.native.release(handle)` or `release(handle)` inside `run()`.

The legacy `GetSetTrackState*`, `GetSetItemState*` and `GetSetEnvelopeState*` APIs read into document buffers that begin with a NUL byte. Nonempty input requires write and project file I/O access.

`GetSetMediaTrackInfo` accepts indexed fixed-lane playback properties such as `C_LANEPLAYS:0` and the boolean `B_HEIGHTLOCK` property. Set `I_HEIGHTOVERRIDE` before locking the track height.

`GetSetProjectNotes` uses the byte capacity when reading and ignores it when writing. Pass UTF-8 text or a NUL-terminated document buffer for writes. Notes of 256 KiB or more return the buffer handle on reads.

Without host file access, `image_resolve_fn`, `resolve_fn`, and `resolve_fn2` validate the full entry-local path before writing to the supplied buffer. The byte capacity includes the terminator. `resolve_fn2` requires host file access to use an optional search directory.

Native callbacks run in C++. Audio hooks expose block statistics, local OSC callbacks collect bounded packets, and screenset callbacks save and restore bytes. Use `reaper.native.read(handle)` or `read(handle)` inside `run()` for these registrations and preview state. Preview playback pins its source until the host confirms a stop.

`DuplicateCustomizableMenu` returns an owned menu in `out.destmenu`. Call `read(handle)` for its nested command structure. Leaf items contain `command` and submenus contain `children`. Release the copy when finished.

`AddCustomizableMenu(id, null, null, false)` registers a context menu under a document-scoped identifier. With shared state access, pass `{id, scope:'host'}` to use the literal SDK identifier and the host's registration limits. `kbd_reprocessMenu(menu, section)` refreshes shortcut labels for commands in the selected action section, including nested menu items.

`GetCurrentProjectInLoadSave()` returns the project active in the host's load or save context. It returns `null` outside that context. During a project-epoch transition, call it in its own `run()` and use the returned handle in a subsequent request.

Typed spectral fields written through `GetSetMediaItemTakeInfo` return the SDK value after the write. Boolean fields accept and return booleans. Read-triggered spectral commands run once per call.

`plugin_register('csurf_inst', 'stats')` registers a document-owned control surface. Pass its handle as `ignoresurf` to `CSurf_Set*` broadcasts. `null` includes all surfaces. `read(handle)` returns the count and most recent value for each supported event. For `playstate`, bits 1, 2 and 4 represent play, pause and record. Remove the surface with `plugin_register('-csurf_inst', handle)` or `reaper.native.release(handle)`. Pass `{nativeSurface: id}` instead of `'stats'` to register an idle `IReaperControlSurface` published as `REAWEB_NATIVE_CONTROL_SURFACE`. The provider stays pinned until removal.

An installed native extension can publish its registered control surface, dockable window or font through `ReaWeb_PublishNativeObject` in `reaweb_native_objects.h`. Use `{nativeSurface:id}` as `ignoresurf` with the native registration grant, or `{nativeWindow:id}` with the native UI grant in `DockWindowAdd`, `DockWindowAddEx` and `DockWindowRemove`. The extension owns each object and must unpublish it on REAPER's main thread before unregistering or destroying it.

`CreateLocalOscHandler(null, 'queue')` creates a document-owned handler for sending OSC to REAPER and receiving host feedback. `read(handle)` drains up to 16 packets of at most 1,024 bytes each. `DestroyLocalOscHandler(handle)` closes the handler and invalidates its token.

Use `CreateLocalOscHandler(null, {nativeOscReceiver:id})` to install a published C++ callback with its userdata. `Audio_RegHardwareHook(true, {nativeAudioHook:id})` registers a published SDK audio hook. Its callback runs on REAPER's realtime audio thread. Remove it with `Audio_RegHardwareHook(false, handle)`.

`screenset_registerNew` and `screenset_register` accept a published provider in `(id, {nativeScreenset:provider}, null)` through the typed callback ABI. The native publisher can withdraw the provider after the document releases its registration.

`plugin_register('hookpostcommand', {nativePostCommand:id})` installs a published action notification. Remove it with `plugin_register('-hookpostcommand', handle)` or release the handle. With host configuration access, `plugin_getapi({name, mode:'present'})` checks whether a host or extension export is live.

`plugin_getapi({name, mode: 'invoke', args})` invokes a bound SDK function or a live export registered by the current document. For an alias of a bound SDK function, pass `sdkName` with the SDK function name. Both names must resolve to the same live function address. For other exports, pass a `provider` that published a `ReaWeb_NativeApi` descriptor matching the live symbol address. Both lookup modes pass the UTF-8 symbol name verbatim. Invocation requires host configuration, native registration and Native write access. The published provider exchanges synchronous UTF-8 JSON of up to 64 KiB in each direction.

Register a published descriptor with `plugin_register('API_' + name, {nativeApi:id})`. This requires host configuration, native registration and Native write access. Pass the returned handle to `plugin_register('-API_' + name, handle)` or release it to remove the export. The unused name is passed verbatim as UTF-8, up to 128 bytes. Registration retains the native provider until removal.

With shared state access, `plugin_register('command_id', {id, scope:'host'})` registers the exact alphanumeric ID. Use `'command_id_lookup'` with the same descriptor to look it up. Host IDs persist for the REAPER session.

`plugin_register('hookpostcommand2', {nativePostCommand2:id})` uses the published `ReaWeb_NativePostCommand2` callback. The native callback receives the SDK action context. Section, window and project pointers are borrowed for the callback. Use `plugin_register('-hookpostcommand2', handle)` or release the handle.

`plugin_register('timer', {nativeTimer:id})` installs a published `ReaWeb_NativeTimer` on REAPER's main thread. Use `plugin_register('-timer', handle)` or release the handle. The provider can withdraw the callback after removal.

Publish a `project_config_extension_t` as `REAWEB_NATIVE_PROJECT_CONFIG`. Register it with `plugin_register('projectconfig', {nativeProjectConfig:id})`. It uses REAPER's native project state callbacks. Unregister with `plugin_register('-projectconfig', handle)` or release the handle before withdrawing the provider.

`plugin_register('hookcommand', {nativeActionHook:id})` installs a published `ReaWeb_NativeActionHook` before main-section actions. The callback receives the SDK command and flag. Return true to consume the action or false to continue normal dispatch. Remove it with `plugin_register('-hookcommand', handle)` or release the handle.

Register with `'<hookcommand'` to put the callback at the front of the host's pre-action hook list. Use `'-hookcommand'` for removal.

`plugin_register('hookcommand2', {nativeActionHook2:id})` installs a published `ReaWeb_NativeActionHook2` with the SDK section, command, value, hardware value, relative mode and window arguments. Return true to consume the action. Use `'<hookcommand2'` to register at the front of the list. Remove either registration with `plugin_register('-hookcommand2', handle)` or release the handle.

`plugin_register('toggleaction', {nativeToggleAction:id})` installs a published `ReaWeb_NativeToggleAction`. Return `-1` for unhandled commands, `0` for off or `1` for on. Remove it with `plugin_register('-toggleaction', handle)` or release the handle.

Publish a `ReaWeb_NativeCustomMenuHook` as `REAWEB_NATIVE_CUSTOM_MENU_HOOK`. Register it with `plugin_register('hookcustommenu', {nativeCustomMenuHook:id})` under Native registration and host UI access. The native callback receives REAPER's initialization flag `0` and pre-display flag `1`. The menu pointer is valid during the callback. Use `plugin_register('-hookcustommenu', handle)` or release the handle before withdrawing the provider.

Publish a `ReaWeb_NativeToolbarIconMap` as `REAWEB_NATIVE_TOOLBAR_ICON_MAP`. Under Native registration and host UI access, call `plugin_register('toolbar_icon_map', {nativeToolbarIconMap:id})`. The callback receives the toolbar name, action ID and state. Return a stable icon name or null to keep the default. Use `plugin_register('-toolbar_icon_map', handle)` or release the handle before withdrawing the provider.

Publish a `ReaWeb_NativeUpdateHook` as `REAWEB_NATIVE_UPDATE_HOOK` and register it with `plugin_register('on_update_hooks', {nativeUpdateHook:id})`. REAPER invokes the native callback during timeline updates on the main thread. Use `plugin_register('-on_update_hooks', handle)` or release the handle before withdrawing the provider.

Publish a `ReaWeb_NativeWindowInfo` as `REAWEB_NATIVE_WINDOW_INFO` and register it with `plugin_register('hwnd_info', {nativeWindowInfo:id})`. The native callback uses the SDK's two-argument ABI. Use `plugin_register('-hwnd_info', handle)` or release the handle before withdrawing the provider.

`plugin_register('gaccel', {nativeAccelerator:id})` installs a published SDK `gaccel_register_t`. Use `gaccel_global` or `gaccel_globaltext` for the host's global shortcut modes. Pass the registration handle to `plugin_register('-gaccel', handle)` or release it to unregister.

With Native registration and host file access, `plugin_register('file_in_project_ex', {path, project})` adds a reference to a file in the specified open project. Pass an explicit project handle and use the same path spelling as REAPER, including separators. The result contains the SDK `returnValue` and `out.registration`. Each successful call owns one reference. Use `plugin_register('-file_in_project_ex', registration)` or release the handle to remove it. Closing or reloading the project invalidates its references.

`SendLocalOscMessage(handler, packet, length)` validates the requested byte prefix of a byte array, a UTF-8 string with NUL delimiters, or a `{buffer, offset}` range. A message with no arguments may omit its type tag. Bytes after the NUL terminator and before the next four-byte boundary are treated as padding. A complete message may include aligned trailing bytes after its declared arguments. The normal message payload and 16 MiB document buffer budgets apply. REAPER determines whether the packet takes effect.

For nested immediate bundles, pass `{mode: 'immediateBundle', data: packet}` as the second argument. Every bundle must use OSC timetag 1. The bridge validates the complete packet before sending the contained messages in packet order. Each message counts toward the task SDK call budget. Raw mode forwards the packet and its timetags unchanged in one call. Nesting is limited by the packet size (up to 16 MiB). REAPER determines whether to dispatch the contents.

Open a device with `CreateMIDIInput(device)` or `CreateMIDIOutput(device, streamMode, delay)`. Out-of-range input and output indices return `null`. REAPER recommends devices that are closed in MIDI preferences. On a streaming output opened with a non-null delay, `method(output, 'SetStreamDelay', delay)` changes the value in hundredths of a millisecond and returns the previous value. Use `BeginBlock` and `EndBlock` around timed sends. Release device handles when finished.

The bridge keeps allocated delay cells until process exit for asynchronous driver destruction. Each extension load can allocate up to 4,096 cells.

`PeakBuild_Create` and `PeakBuild_CreateEx` consume the idle owned PCM source on success. Its handle expires immediately. Pass `null` as the source to feed planes through `method(builder, 'ProcessSamples', planes, frames, channels, offset, stride)`. Release a finished builder to flush its cache before opening a reader. The two builders and `PeakGet_Create` accept up to 64 channels and 768 kHz.

`CalculateNormalization` accepts finite dBFS or LUFS targets. With entry-local media access, use an owned WAV snapshot or managed immutable PCM source. Pass an in-source range or `(0, 0)` for the full source. `AdvancePlaybackPosition` accepts a positive sample rate and SDK `int` frame count. The predicted step must fit in a signed SDK sample count. Read the updated block length from `out.max_spls`.

`CalculatePeaks` and `CalculatePeaksFloatSrcPtr` accept `{channels, rate, samples, start?}` and `{channels, rate, points, start?}` with matching channels and time spans. The peak rate can be fractional. `samples` accepts up to 8,192 inline values or `{buffer, frames}` within the allocated extent. Encode interleaved samples as little-endian float64 for `CalculatePeaks` and float32 for `CalculatePeaksFloatSrcPtr`.

`ClearPeakCache()` invalidates REAPER's global peak caches. Open readers may retain their existing peak data until the last reader of that cache is released.

`Dock_UpdateDockID`, `GetConfigWantsDock`, and `DockWindowAddEx` use entry-scoped identifiers by default. Pass `{id, scope:'host'}` with shared state access to use the exact key saved by REAPER. Set the preference before opening the named window. `DockWindowAdd` and `DockWindowAddEx` register the window when `allowShow` is `false`. `DockWindowActivate` and `DockWindowRefreshForHWND` accept `'self'` or a live host-window handle. Obtain a fresh handle if a host window closes and reopens.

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

`SelectProjectInstance` changes the active project for subsequent SDK calls in the same `run()`. A successful switch invalidates previous project handles. Make `Main_openProject` the last SDK call in a `run()` and obtain new handles in the next request. Finish managed Undo before switching or opening a project.

`GetProjectName`, `GetProjectPathEx`, `GetProjExtState`, `SetProjExtState`, and `GetSetProjectAuthor` accept a live inactive-project handle with host file access. They leave the active project selected.

With the same access, `AnyTrackSolo`, `CountMediaItems`, `CountProjectMarkers`, `CountSelectedMediaItems`, `CountSelectedTracks`, `CountSelectedTracks2`, `CountTempoTimeSigMarkers`, `EnumProjectMarkers2` and `EnumProjectMarkers3` can also query an inactive project. `0` always selects the current project for the query.

Explicit inactive project handles are also supported by time map and undo history queries whose `proj` parameter has `inactiveProject: true` in `describe()`. The same host file access requirement applies.

Native Undo blocks can nest and interleave across live project tabs. Separate documents can own blocks in separate projects. During that overlap, Undo and supported project-scoped track operations can continue. End each block from its owning document in the project where it began. `Undo_BeginBlock` and `Undo_EndBlock` use the active project. The `2` forms accept an explicit project handle. Closing a document ends its outstanding levels. `PreventUIRefresh` accepts signed SDK deltas. Balance increments in the document that opened them. Outstanding counts are released during teardown.

`Undo_SetCurPos(project, index, direction)` loads an undo entry. When REAPER retains alternate redo paths, positive and negative `direction` values select the next and previous path respectively.

`GetSubProjectFromSource` returns a handle for the open project linked to a subproject media source. Pass the handle to `SelectProjectInstance` before accessing objects in that project. Removing the originating media source invalidates the handle.

`RecursiveCreateDirectory` accepts a nonnegative safe integer or `{uint64: "decimal"}` for the SDK's ignored `size_t` parameter.

For the last two arguments of `MIDI_GetTextSysexEvt`, pass `null, 0` to omit the message buffer and keep the length output, or `null, null` to omit both. Windows REAPER 7.86 returned type `-2` for the tested text event when the buffer was omitted. Supply a positive capacity to read the event type and bytes together.

Pass a document buffer and a byte capacity within its allocation to `MIDI_GetAllEvts`, `MIDI_GetEvt`, `MIDI_GetTextSysexEvt`, or `MIDI_GetRecentInputEvent`. A successful read returns the same handle and the SDK byte count in `out`. Only the returned byte range is replaced. Read it with `ReadBytes`. On Windows REAPER 7.86, `MIDI_GetAllEvts` could return success with a truncated stream when given a small buffer.

`MIDI_GetHash` and `MIDI_GetTrackHash` return the hash in `out.hashOut`. Setting `notesonly` to `true` excludes CC edits from the hash. In the MIDI editor's event-list view, pass `list_cnt` to `MIDIEditor_GetSetting_int` for the row count and `list_X` to `MIDIEditor_GetSetting_str` for the description of row `X`, starting at zero.

When no MIDI editor is available, pass `null` to `MIDIEditor_GetMode`, `MIDIEditor_GetTake` or `MIDIEditor_OnCommand` to receive the SDK result of `-1`, `null` or `false`, respectively.

`MIDI_InsertEvt`, `MIDI_SetEvt`, `MIDI_InsertTextSysexEvt`, and `MIDI_SetTextSysexEvt` also accept a document buffer and a byte count within its allocation. Inline MIDI buffers are limited to 64 KiB.

Each script task allows 32 KiB of source, 256 KiB each of input and result, 8 MiB of engine allocations, 192 KiB of JS stack, 2048 SDK calls and a 25 ms cooperative deadline. The bridge queues at most 256 requests per window. An executing host call can overrun the deadline. Host synchronization for focus changes, `ApplyNudge`, track folder depth changes (`I_FOLDERDEPTH`), MIDI item creation and FX changes marked as host interactions is accounted for separately. An exception, cancellation or timeout leaves completed writes in place. Errors include a code and, for execution failures, phase, last API, call count and execution status. A task never opens an Undo block or retries a write. Split long jobs or use ReaScript. Use the Realtime Service for subscriptions and high-frequency controls.

The local Web example uses `ReaWeb_Open` and filters selected tracks by volume. For the JSFX demo, copy the SDK’s `jsfx/examples/native-api` directory under `Effects` and open the effect editor. Its toggle changes the first FX on the first selected track.

`OpenMediaExplorer(file, play)` returns whether the host opened a window. Pass `{file, returnWindow:true}` for a borrowed Media Explorer window handle or `null`. Closing the window invalidates its handle. `release(handle)` drops the handle and leaves the host window open. The file must belong to the entry or be an authorized SDK path.

`MediaExplorerGetLastPlayedFileInfo` accepts `{omit: true}` for individual output pointers. Use a capacity of `0` for an omitted text buffer.

`LICE__SetFromHFont` accepts `{family,height,weight?,italic?}`. With native UI access, `{nativeFont:id}` creates a separate font on Windows or retains a SWELL reference on macOS and Linux. The publisher may withdraw the original after assignment. Use `{borrowNativeFont:id}` to draw with the original while its native owner retains it. Replacing or destroying the LICE font ends the borrow. `GetColorTheme(-1, fallback)` and `GetColorTheme(-2, fallback)` return copied timeline and item `LOGFONT` fields or the SDK fallback. On macOS and Linux, the bridge verifies the font slot against the current theme buffer before copying it. `kbd_getCommandName` returns the first assigned shortcut in `out.s`. Custom menu registrations persist for the host session.

`{takeNativeFont:id}` with SDK ownership flag `512` consumes an HFONT offered with `REAWEB_NATIVE_OWNED_FONT`. Replacing or destroying the LICE font releases the original handle.

`Dock_UpdateDockID(id, -1)` resets the Docker preference for the entry-scoped identifier. `my_getViewport(null, null, wantWorkArea)` queries the default monitor. A reference rectangle can use signed 32-bit coordinates.

`GetPreferredDiskWriteMode` returns the initial write buffer count in `out.nb` and the maximum in `out.nbMax`. The SDK mode and block size are in `out.mode` and `out.bs`.

Pass `{value: commandId}` as the second argument to `kbd_RunCommandThroughHooks` to read the final SDK command ID in `out.actionCommandID` and the hook result in `returnValue`. Passing the command ID as an integer returns the hook result directly.

`MarkTrackItemsDirty` forwards both SDK arguments. If a track is supplied, REAPER uses it. Passing `null, null` leaves the project's dirty state and revision unchanged on Windows REAPER 7.86.

`InsertMediaSection` passes finite source fractions to REAPER. `RenderFileSection` accepts fractions from -0.5 to 1.5 and a rate from 0.00125 to 512. Call it with playback inactive.

With host file access, `SetMediaItemTake_Source(take, null)` forwards a null source to the SDK. Windows REAPER 7.86 returns success and keeps the existing source in this case.

`GetSetProjectInfo_String` accounts for host processing separately when writing settings or invoking a render statistics action. Writes require Native write access. Render statistics actions also require action access.

Use `realloc_cmd_register_buf(initial, capacity)` to allocate a buffer from the document's shared 16 MiB budget. Pass `null` for a zero-initialized buffer, up to 64 KiB of inline bytes, or `{buffer, offset}` to copy `capacity` bytes from an existing buffer. A zero-capacity buffer can grow via `realloc_cmd_ptr(handle, capacity, newSize)`. `WriteBytes` and `ReadBytes` handle up to 16,384 bytes per call. `native.read(handle)` reads the whole buffer up to 64 KiB. `realloc_cmd_clear(handle)` releases it. Native realloc registrations are balanced before returning to the host.

Wrap the initial value in `{scope: 'sdk', data: initial}` to follow the host's NeedBig resize semantics. `data: {buffer, offset}` copies the specified range. Query the resulting extent with `method(handle, 'Size')`. Fresh storage is zero-filled. Clearing an SDK-scoped handle clears it and later SDK-scoped handles in the same document.

Use `method(buffer, 'WriteDoubles', byteOffset, values)` to fill up to 8,192 finite double values at an eight-byte aligned offset.

`GetColorTheme(index, defaultValue)` accepts the integer color indices in the SDK, including the MIDI piano-key and off-screen note colors. `GetColorThemeStruct(null)` returns enumerable integer colors by name and the native structure size in `out.szOut`.

`GetColorThemeStruct('fonts')` returns `{colors, fonts}` with the host's timeline and item `LOGFONT` fields. It also includes `label`, `label2` and the transport status font `transport` when the corresponding layout checks pass. `GetColorThemeStruct('fields')` returns verified `ColorTheme` fields, including marquee, muted MIDI notes, drawing modes, ruler lanes and additional track, item, MIDI and layout settings. `group_colors` is available when the SDK confirms all 32 group color indices. Pass `{indices}` to read up to 668 slots in request order. Beyond index 243, the stored value must also match both the SDK index and the named theme color. Font slots and unverified indices return `null`.

When the host confirms their indices, the color fields also include `docker`, `mcp_fx`, `mcp_sends`, `trackpanel_text`, `env_item`, `itembgsel`, `fader_armed_bg` and `peakssel2`.

Verified Windows fields also cover transport colors, VU indicators, routing-window and list-view colors, and zoom marquee drawing mode.

`GetIconThemeStruct(null)` returns verified bitmap dimensions and the native structure size. `GetIconThemePointer(name)` reports presence and includes a sampled preview for recognized toolbar, transport and track icons, such as `transport_stop` and `track_io`. Named queries forward UTF-8 names to the SDK. `GetIconThemePointerForDPI(name, scale)` forwards a signed 32-bit scale to the SDK. `256` represents 1:1. The host selects the available image size. Pass `null` for the icon snapshot at that scale.

`projectconfig_var_addr` copies project time, grid, sample-rate, selection-lock, crossfade, recording, metronome and tempo-envelope settings by verified SDK offset and field width. Use `projectconfig_var_getoffs` to look up the offset. Grid and sample-rate fields include `projgriddiv`, `projgridframe`, `projgridmin` and `projsrate`. Selection lock uses `projsellock`. With write access, `{offset, value}` updates the low five flags at the verified `projmetroen` offset and preserves the other bits. For `projtimeoffs`, `value` is a signed offset in seconds, verified against `GetProjectTimeOffset`.

With Native write and action access, write `0` or `1` to `autoxfade` for automatic crossfades or `projshowgrid` for grid visibility. `projgroupover` accepts `0` for normal item grouping or `1` to override it. For `projsellock`, pass the full mask. The master switch (`0x4000`) and individual options (bits 0–12) may change together. Preserve all other bits. `projgridframe` takes a complete mask. Select `0` (normal), `1` (frame) or `64` (measure) and optionally add `8` (swing). You can switch modes directly. An explicit inactive tab also requires host file access. The result is the full flag value with all other bits preserved.

For `projrenderstems`, `{offset, value}` sets the documented `RENDER_SETTINGS` bitmask and returns the stored value. REAPER applies the render source and other flags to the project settings.

For `projrenderaddtoproj`, `{offset, value}` accepts the documented `RENDER_ADDTOPROJ` flags from 0 to 3. Flag `1` adds rendered files to the project. Flag `2` skips files the host identifies as likely silent.

Use `{offset, value}` with `projmaxlen` to set the project length limit in seconds, from 0 through 86,400,000. Write `1` to `projmaxlenuse` to enable the limit or `0` to disable it. Changing the flag preserves the configured length.

Use `{offset, value}` with `projmeasoffs` to set the project measure numbering offset, from −1,000,000 through 1,000,000 measures. The active project's ruler refreshes after the write.

Use `{offset, value}` with `projbpm` to set the base tempo from 1 to 960 BPM in a project without tempo markers. With a tempo map, stop playback. The first marker must be at zero and match the base tempo. If the edit cursor is elsewhere, the bridge updates that marker with `SetTempoTimeSigMarker`, preserving its meter and ramp. Otherwise it uses `SetCurrentBPM`. Both paths verify the result with `GetProjectTimeSignature2`.

Use `{offset, value}` to write the timecode settings `projfrbase` and `projfrdrop`. The base accepts integers from 1 to 10000. REAPER 7.86 stores larger values but caps the effective base at 10000. Mode `0` uses that rate, mode `1` uses the base × 1000/1001 with drop-frame timecode, and mode `2` uses the same fractional rate with non-drop-frame timecode. The bridge verifies the resulting rate and drop-frame flag with `TimeMap_curFrameRate`.

Project editing fields include `projripedit`, `projtakelane`, `projgroupsel` and `projgroupover`. With write and Native action access, set the verified `projripedit` offset with `{offset, value}`. Use 0 for off, 1 for per-track and 2 for all tracks.

With the same access, write `projrecmode` through its verified offset. Value 0 selects selected-item auto-punch, 1 selects normal recording, and 2 selects time-selection auto-punch.

With Native write access, pass `{offset, value}` in place of the numeric offset to set `projgriddiv`. The value uses the project field's quarter-note units. For example, `1` corresponds to `0.25` in `GetSetProjectGrid`. The call applies REAPER's grid setter and returns the stored field value.

The same form sets `projsrate` in integer hertz through `GetSetProjectInfo`. Passing zero lets REAPER choose the stored rate. The enable flag is independent.

Use `{offset, value}` with `projsrateuse` to set the project rate enable flag (`0` or `1`), or with `projgridswing` to set the swing amount (`−1` to `1`). The latter preserves the grid division and swing mode. Typed reads also cover render settings, project length limits and the stored tempo.

The same write form accepts verified render-rate, channel-count and dither offsets. The bridge compares the raw offsets with `GetSetProjectInfo` before writing and rejects an ambiguous match.

Pass `{name, mode:'bitmap'}` to either named icon query to copy a recognized icon at full resolution. Use `bitmap.handle` as the document's LICE handle. The explicit scale range is 0–8,192.

`GetIconThemeStruct('buttons')` returns dimensions grouped by button state for verified controls. If REAPER confirms the layout, the groups also include track, mixer and item controls. Use `{button, state}` in either named icon query to preview a state. All three icon queries accept `{button, state, mode: 'bitmap'}` for an owned full-size copy. States are zero-based and missing images return `null`.

Use state `0` for single-state buttons such as `toolbar_save`. Pass `mode: 'skin'` for metadata or `mode: 'skinPreview'` for sampled pixels.

Use `GetIconThemeStruct('skins')` for grouped skin metadata, or `{name, mode: 'skin'}` and `{button, state, mode: 'skin'}` in either icon query. The skin reports main and overlay image dimensions, the single-image flag, drawing flags and both sets of insets.

Use `mode: 'skinPreview'` to include up to 32×32 sampled pixels per image. `GetIconThemeStruct` accepts `{button, state, mode: 'skinPreview'}` and returns the selected skin with the native structure size. An absent image or overlay is `null`.

`GetIconThemePointerForDPI({name: null, mode: 'skins'}, scale)` returns the verified button groups at the requested SDK scale.

Use `mode: 'skinBitmap'` with `layer: 'image'` or `layer: 'overlay'` to copy the selected layer into an owned LICE bitmap. Select a verified button state in any icon query, or a known name in either pointer query. An absent layer returns `null` in `bitmap`.

Pass `{name, mode: 'background'}` to either pointer query, or `{background: name}` to `GetIconThemeStruct`, to copy a verified theme background. The result includes `bitmap`, `margins`, `outside` and `alphaFlags`. Names include `tcp_bg`, `mcp_bgsel`, `envcp_bg`, `envcp_bgsel` and `envcp_namebg`. Names also include `tcp_namebg`, `mcp_namebg`, `item_bg`, `folder_start`, `folder_indent`, `folder_end`, `piano_white_key` and `piano_black_key` when the host confirms their layout. The transport BPM background is available as `transport_bpm_bg`. Verified FX and send backgrounds include `tcp_fxparm_bg`, `mcp_fxlist_bg` and `mcp_sendlist_bg`. A recognized background can have a null `bitmap`. An unavailable named SDK entry returns null. The three icon queries also accept `{name, mode: 'bitmap'}` for independent images such as `scrollbar` and `midi_note_colormap` when the host confirms the layout. Inline MIDI controls use `midi_inline_close` and `midi_inline_scroll` as bitmaps, and `midi_inline_scrollbar` and `midi_inline_scrollthumb` as backgrounds.

All three icon queries accept `{name, mode: 'bitmap'}` for an owned copy of a verified background image. Use the background query when you need its margins and alpha flags.

Background queries also cover `tab_up`, `tab_up_sel`, `tab_down`, `tab_down_sel`, `transport_edit_bg`, `transport_status_bg`, `transport_status_bg_err`, `mcp_sendlist_midihw`, and the master send-list backgrounds `mcp_master_sendlist_bg`, `mcp_master_sendlist_norm`, `mcp_master_sendlist_mute` and `mcp_master_sendlist_empty`. Owned copies stay readable after a theme change.

Use `{name: 'mcp_master_sendlist_knob', mode: 'bitmap'}` with any of the three icon queries to copy the master send-list knob when the active theme exposes it.

Track panel backgrounds use the names `tcp_recinput`, `mcp_recinput`, `tcp_idxbg`, `tcp_idxbg_sel`, `mcp_idxbg`, `mcp_idxbg_sel`, `tcp_main_namebg_sel` and `mcp_main_namebg_sel`. The active theme supplies the image.

`TimeMap_GetMetronomePattern` reads the full pattern with `EXTENDED`. With write access, pass `SET:` followed by the pattern for the current meter. `A`–`D` and `.` each occupy one beat. A parenthesized group of three clicks occupies two beats. For example, `SET:A(BCD)BCAB` fits a 7/8 measure.

`__mergesort(base, count, recordSize, comparator, scratch)` sorts fixed-width records stably. Pass a byte array of up to 64 KiB for a sorted copy in `out.base`. Use a document buffer handle or `{buffer, offset}` with a byte offset to sort within an allocated range. `out.base` returns the original handle or range. Pass `null` to let REAPER allocate scratch, or supply a managed range of at least `count * recordSize` bytes. Base and scratch can share a buffer when their byte ranges are disjoint.

Define a synchronous JavaScript comparator inside `run()` to use a custom ordering. It receives two byte-array copies and returns a finite negative number, zero, or a positive number. Comparisons must be consistent and cannot call the SDK. If the comparator throws, returns an invalid result, or exceeds the execution budget, staged writes to managed `base` and `scratch` are discarded.

With host action access, pass `{nativeComparator:id}` for a C++ comparator published through `reaweb_native_objects.h`. REAPER calls it synchronously on the main thread.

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

`MIDI_SetAllEvts` accepts a document buffer and an exact packed byte count within its allocation. Fill the buffer in chunks and submit the complete MIDI record stream once.

`GetAudioAccessorSamples`, `GetMediaItemTake_Peaks` and `PCM_Source_GetPeaks` accept a document buffer sized for the complete output. The named output returns the same handle. Read ranges with `method(buffer, 'ReadDoubles', byteOffset, valueCount)`, using an eight-byte aligned offset and at most 8,192 values per read. Passing `null` returns up to 8,192 inline values. The peak layout is the SDK's interleaved maximum, minimum and optional spectral blocks.

Native peak blocks accept `{channels, rate, points, start?, sampleRate?, includeMin?, extras?}`. `sampleRate` is a rendering hint, and `includeMin: false` omits the minima buffer. Pass up to two `{type, buffer}` entries with distinct document buffers. Use `null` to leave a slot empty, as in `[null, {type, buffer}]`. Per point and requested channel, reserve 4 bytes for `s` (spectral peaks), 8 for `r` (raw loudness), 192 for `g` (spectrogram), 1,536 for `G` (high-resolution spectrogram), or 1 for `m` (MIDI display). Spectrogram blocks are channel-interleaved at each point. The result preserves slot positions with `null` or `{type, buffer, points, bytes}`. Use `ReadBytes` for the raw payload. For a single `s` buffer, the `spectral` shorthand returns `spectral: {buffer, points, bytes}`. Its little-endian words contain frequency in the low 15 bits and tonality in the next 14 bits.

The source decides which requested blocks to produce. Windows REAPER 7.86 returned standalone stereo `g` at 40 and 80 points per second after rebuilding the cache. It also returned `g` paired with `G`. Tested built-in MIDI sources, including one source retaining two SMF Format 1 tracks, returned `m` display bytes in the first slot and zero points in the second. A native fixture source populated the second slot through the same adapter. Use `MIDI_GetTextSysexEvt` for complete MIDI text events.

On that host, `HiresPeaksFromSource` returned actual spectrogram bytes for first-slot `g` and `G` requests on the tested mono WAV. Its `s`, `r`, and second-slot requests returned zero extra points in the same test. The tested AAC peak cache returned 16 `s` points under both FFmpeg and VLC.

`GetPeaksBitmap` accepts `{channels, rate, points, max, min?, sampleRate?, mode?}` and renders up to 1024 × 1024 pixels into a document-owned bitmap. By default, the width cannot exceed `points`. Modes `0` and `1` draw peaks and waveforms. Modes `2`, `3`, and `4` draw MIDI notes, drums, and drum triangles. MIDI drawing accepts one channel with values from 0 to 127. The optional `min` array supplies MIDI drawing data and may contain values greater than `max` at the same index. On Windows REAPER 7.86, omitting `min` drew the tested MIDI modes. The tested audio peak and waveform modes returned null and left the bitmap untouched when `min` was omitted. Rectangular reads and writes transfer at most 8,192 pixels per request.

Pass `null` as the destination to allocate a document-owned bitmap. The managed bitmap matched the SDK's default image in the Windows test.

With explicit audio arrays, set `upsample: true` to draw wider than `points`. The bridge repeats each channel's extrema over its original time bin and scales the peak rate proportionally. The expanded arrays are limited to 8,192 samples each. Use `minFromMax: 'mirror'` to derive a symmetric lower envelope from nonnegative maxima. It can be combined with upsampling and requires `min` to be absent or null.

Pass `{source, channels, rate, points, start?, sampleRate?, mode?, includeMin?, minFromMax?}` to read and draw peaks in one host task. Supply a live PCM source handle and the requested channel count. By default, the valid points must cover the bitmap width. Audio uses the source's minima by default. Set `minFromMax: 'mirror'` to derive minima from nonnegative maxima, including when the source returns maxima only. This option requires `includeMin` to be omitted or true and works with `resample: 'envelope'`. Insufficient points or missing required minima returns `null` without drawing.

Set `extrema: 'decoded'` on a live audio source to compute both extrema from an independent PCM decoder at its source sample rate. Use matching channels and a nonnegative start in seconds. The peak rate cannot exceed the source sample rate, and a draw can decode up to 131,072 interleaved values. A partial tail contributes its available samples. This mode requires minima and can be combined with `resample: 'envelope'`.

For longer ranges, set `extrema: 'paged'` to obtain a scan handle. Call `method(scan, 'Step')` until it returns `{status: 'ready', frames, bitmap}`. A pending step returns `{status: 'pending', frames}`, with the number of frames read so far. Each step processes up to 32,768 interleaved values, and one scan supports up to 8,388,608. The source and any supplied destination bitmap must remain live until completion. The scan draws only at completion. Set `verifySource: true` to require a source data hash from `PCM_SOURCE_EXT_GETHASH`. The bridge checks it before and after each read step. A changed hash invalidates the scan before drawing. Release the scan to cancel or discard it.

Set `verifySource: 'revision'` to require the monotonic content revision defined in `reaweb_pcm_source.h`. The provider must advance it on every content change, including changes that restore earlier bytes. A provider without the requested verification selector returns `NATIVE_UNAVAILABLE`. For larger scans, pass `segments: 2` up to `16` with revision verification. Each segment covers up to 8,388,608 interleaved values with a whole-frame boundary. Steps include `completedSegments`. All segments use one peak grid and draw once after the final revision check. Releasing the scan, its owned source or its destination bitmap also releases the scan decoder.

Use `verifySource: 'snapshot'` for available WAVE or AIFF files when host file access is granted. The default byte limit is 256 MiB. Windows also accepts FLAC, MP3, Ogg Vorbis and WavPack on a local fixed drive, with `snapshotMaxBytes` up to `1073741824`. The file worker checks available space and holds a lock on the original during copying. `Step` can return `{status: 'pending', stage: 'snapshot', frames: 0}` while copying. On Windows, a copy write error makes `Step` fail with `NATIVE_RESOURCE`, releases the original file lock and removes the partial copy. The destination bitmap is unchanged. Start a new scan to retry. Releasing the scan, owned source or destination cancels outstanding work. macOS and Linux require an atomic filesystem clone with a 256 MiB ceiling.

Set `resample: 'envelope'` to fit the available audio peaks to the bitmap width. Reduction keeps each bin's maximum and minimum per channel. Expansion repeats source bins. With a source handle, the draw covers only the points returned by REAPER, including a partial read at the source tail. An empty read returns `null`.

To draw MIDI directly from a live PCM source, pass `{source, channels: 1, rate, points, mode, start?, sampleRate?, includeMin?}`. The bridge queries the source and draws in the same host task to preserve REAPER's MIDI drawing context. `includeMin` defaults to `true`. The draw width must fit the point count returned by the source.

`LICE_GetPixel` and `LICE_PutPixel` accept signed SDK integer coordinates. For an out-of-bounds coordinate or a null bitmap, a read returns zero and a write leaves the bitmap unchanged.

`LICE_CreateBitmap` and `LICE__resize` accept zero dimensions for an empty bitmap. Large system bitmap allocations during creation and `SetDrawingScale` use a separate host time allowance for up to one document bitmap budget per Native execution. Memory bitmaps also accept negative dimensions within WDL's arithmetic range. On Windows, a system bitmap may retain its allocation after resizing to negative dimensions. Restore positive dimensions before drawing or reading retained pixels. Owned LICE bitmaps share a 64 MiB pixel allocation budget per document, increased to 256 MiB with grant bit 512. The budget includes row padding and retained storage.

`LICE_SimpleFill`, `LICE_ClearRect` and `LICE_MultiplyAddRect` accept signed SDK integer coordinates and a null bitmap. A seed outside the bitmap or an empty rectangle leaves pixels unchanged. On scaled bitmaps, the scaled rectangle dimensions must fit in a signed SDK integer. `LICE_MultiplyAddRect` checks that WDL's fixed-point conversion and arithmetic fit in a signed SDK integer for the affected pixels.

`LICE_FillRect` accepts signed SDK integer geometry and a null bitmap. A nonpositive width or height leaves pixels unchanged. `LICE_DrawRect` and `LICE_BorderedRect` accept signed geometry on unscaled bitmaps when the endpoints and clipping differences fit in SDK integers. On scaled bitmaps, their coordinate limits are ±1024 and ±512, respectively, with positive dimensions up to the same limit. The three rectangle functions accept alpha from 0 to 1.

`LICE_CombinePixels` accepts negative alpha and alpha above 1 in additive mode, including source alpha. The SDK's fixed-point intermediates must fit in signed integers. Other blend modes accept alpha from 0 to 1.

Owned system bitmaps with drawing scale support `LICE_PutPixel`, `LICE_Line`, `LICE_LineInt`, `LICE_DrawRect`, `LICE_BorderedRect`, `LICE_Circle`, `LICE_FillCircle`, `LICE_DrawCBezier`, `LICE_FillCBezier`, `LICE_FillTrapezoid` and `LICE_FillTriangle`. `LICE_BLIT_IGNORE_SCALING` uses physical coordinates. The bridge validates scaled geometry against WDL raster arithmetic.

`LICE__DrawText` accepts UTF-8 byte counts, WDL layout and alpha flags, and owned scaled system bitmaps. Pass `null` for the bitmap when measuring text with `DT_CALCRECT`. `LICE__SetTextCombineMode` controls subsequent drawing on the font.

`LICE_Blit` accepts signed SDK integer geometry on unscaled bitmaps and clips to both bitmaps. An empty copy or null bitmap leaves pixels unchanged. Use `LICE_ScaledBlit` for scaled system bitmaps.

`LICE_Line`, `LICE_LineInt` and `LICE_RotatedBlit` accept coordinates up to 1024 in magnitude on supported bitmaps. `LICE_ScaledBlit` accepts signed destination extents and fractional source geometry within WDL's fixed-point arithmetic. A negative source or destination dimension flips that axis.

`LICE_ScaledBlit` supports wide source coordinates and clipping with reversed source or destination extents. The visible sample span must fit WDL's fixed-point range. Near-limit source advances are supported when clipping leaves one sample on the axis. Reverse sampling can also draw multiple samples when each sample is in bounds and the final fixed-point cursor increment fits. An unscaled one-pixel source can use WDL's wider solid-fill path. Channel modes `0xf0`–`0xff` require WDL's integer copy path. Any finite nonzero gain copies the channel and zero leaves the target intact. Use `LICE_BLIT_IGNORE_SCALING` for physical coordinates. Logical rectangles can use matching or different bitmap scales when their positive physical extents match. The clipped integer rectangle must fit the allocated pixels, including the logical-height row offset for scaled flipped sources. Bilinear mode additionally requires the physical source origin to be within 0.03 pixel of an integer. `WDL_VirtualWnd_ScaledBlitBG` supports wide sources with inside and outside margins. Use `method(bitmap, 'SetAdvisoryScaling', scale)` on an owned system bitmap to set the advisory margin scale in SDK units. `256` represents the default. This setting leaves pixel storage unchanged.

`LICE_ScaledBlit` forwards the flag bits of supported blend and channel-copy operations to the SDK. For nearest or bilinear sampling, the maximum source alpha bounds the gain for copy, add and dodge. Extended gain requires nonoverlapping storage. Unscaled software bitmaps and owned system bitmaps with valid physical extents can be mixed.

A zero-alpha scaled blit and a thick line whose opacity quantizes to zero leave the bitmap unchanged. With source alpha enabled for a sliced background, WDL skips a region when its transparent flag is set in `alphaFlags`, including when its opaque flag is also set.

`LICE_ScaledBlit` leaves pixels unchanged before blend validation when either bitmap is null, either destination extent is zero, or the rectangle lies strictly outside the destination. This also applies to rectangles that touch a destination edge without covering a pixel when both bitmaps are unscaled or `LICE_BLIT_IGNORE_SCALING` specifies physical coordinates. `LICE_FillConvexPolygon` and `LICE_ThickFLine` leave pixels unchanged with a null destination. For `WDL_VirtualWnd_ScaledBlitBG`, a null background or `{bitmap: null}` leaves pixels unchanged and returns `false`.

On REAPER 7.86, `WDL_VirtualWnd_ScaledBlitBG` can return different booleans for unchanged pixels. The SDK declares a `bool` return. The WDL implementation returns `void`. Use `ReadPixels` to verify the drawing result.

Large sliced destinations can clip the center, edges, corners and exterior bands. When the inner margins exceed the destination span, WDL redistributes them proportionally before applying advisory scaling. If the scaled margins overlap, WDL clips each side separately and skips the empty center on that axis. Blit coordinates must fit signed integer arithmetic.

`LICE_FillConvexPolygon` forwards the supplied coordinates, `alpha`, and `mode` to the SDK. Pass matching `x` and `y` arrays or document buffers with `npoints` signed integers each. REAPER handles scaling, edge selection, clipping, and blending.

`LICE_ThickFLine` quantizes `alpha` to 1/256. Copy accepts −32895.5 to 32896.5. Wider axis-aligned strokes can use copy gain up to 32897.5 when their edge weights fit. Additive strokes can use higher gain when their actual edge weights and color channel products fit. Add and dodge accept ±32896.5, multiply accepts −127.5 to 129.5, overlay accepts ±257.00390625, and HSV adjustment accepts −174.01171875 to 174.0078125. It uses constant alpha even when `LICE_BLIT_USE_ALPHA` is set. A gain that quantizes to zero leaves pixels unchanged.

`WDL_VirtualWnd_ScaledBlitBG` uses the `LICE_ScaledBlit` gain bounds for each blend mode. With `LICE_BLIT_USE_ALPHA` and an incomplete opaque mask, copy, add and dodge accept −32768 to 32767.99609375. Whole backgrounds also support the extended source-alpha range for bilinear sampling on nonoverlapping bitmaps, including mixed unscaled software and owned system bitmaps with valid physical extents. Setting all low 16 bits of `alphaFlags` selects the constant-alpha bounds for both whole and sliced backgrounds.

`LICE_ThickFLine` accepts decimal strings such as `'2e19'` for finite coordinates outside the JSON safe integer range. Horizontal and vertical strokes wider than one pixel support distant endpoints within the SDK's double-precision scaling and subtraction limits. A one-pixel stroke narrows coordinates to `float`, truncates to SDK integers, then applies bitmap scaling before clipping. On an unscaled software bitmap, endpoints near the signed integer boundary are accepted when the SDK clipping arithmetic fits. Geometry wholly outside the target leaves pixels unchanged.

Distant diagonals wider than one pixel keep the original SDK stepping axis. The clipped coordinates, fixed-point cursor, and antialiasing weights must remain in range. SDK mode integers are forwarded. Windows software drawing leaves pixels unchanged for the tested unrecognized blend codes.

`method(bitmap, 'SetDrawingScale', scale)` changes the physical allocation of an owned system bitmap. Use SDK units, with `128` for half scale and `0` or `256` for the default. The resulting extent must be positive and fit the bitmap budget. A scale change requires Native write access and invalidates existing pixel views. `LICE__GetBits`, `ReadPixels` and `WritePixels` use physical dimensions. Width and height queries still return logical dimensions. Scaled drawing supports `LICE_Clear`, `LICE_FillRect`, `LICE_ThickFLine`, `LICE_FillConvexPolygon`, `LICE_ScaledBlit` and `WDL_VirtualWnd_ScaledBlitBG`.

For `LICE_Clear` operations on more than 4 Mi pixels of bitmap storage, host drawing time is excluded from the JavaScript deadline. These clears share the document's bitmap allocation limit as a per-task work budget, including row padding.

Scaled system bitmaps also support `LICE_Arc`, `LICE_RoundRect`, `LICE_DrawChar`, `LICE_DrawText`, `LICE_DrawGlyph`, `LICE_GradRect`, `LICE_Blit` and `LICE_RotatedBlit`. Arcs and rounded rectangles use WDL's physical clipping. Default text and gradients clip in logical coordinates. On a reduced bitmap, their clipped region must fit the physical storage, including the row offset of flipped bitmaps. Blits also validate the source bounds and fixed-point sampling range.

`LICE_ClipLine` accepts signed integer coordinates, including empty or reversed clipping rectangles. The intermediate values used by the SDK and its written endpoints must fit in a signed SDK integer. Read the output endpoints even when the SDK returns `false`.

`LICE_Blur` accepts signed SDK integer coordinates and clips the request to both bitmaps before calling the host. An overlapping source and destination retains the SDK's in-place behavior. A null bitmap or a clipped region smaller than 2 × 2 leaves pixels unchanged.

`LICE_DrawChar`, `LICE_GradRect`, `LICE_RoundRect`, `LICE_FillCircle`, `LICE_Arc`, `LICE_Circle`, and `LICE_DrawGlyph` also accept geometry up to 1024 pixels. On Windows, `LICE_DrawChar` accepts signed character values. Negative values produce no glyph. Pass a document buffer to `LICE_DrawGlyph` with one alpha byte per glyph pixel.

`LICE_FillConvexPolygon` accepts up to 2,097,152 vertices from managed coordinate ranges within the shared 16 MiB budget, or up to 262,144 from inline arrays. Each axis accepts a coordinate array or `{buffer, offset}` containing `npoints` signed SDK integers. `offset` is an aligned byte offset. Counts below three have no effect and accept null coordinate pointers. `LICE_ThickFLine` checks endpoint arithmetic and the clipped line span in physical pixels for thick strokes.

`LICE_ThickFLine` clips wide strokes to their visible interior and antialiasing spans for all six WDL blend modes, including partially visible diagonals and copy mode at fractional opacity. The clipped diagonal path keeps the SDK's original stepping axis and checks fixed-point weights, visible pixels and span count before drawing. This path shares a per-`run()` work limit with wide dodge, overlay and HSV strokes.

Wide horizontal, vertical and diagonal strokes can also clip to the visible band while preserving WDL's antialiasing weights at either visible edge. Copy preserves WDL's thick-line rounding at fractional gains, including saturated strokes whose edges fall outside the bitmap. On unscaled software bitmaps and document-owned top-down Windows system bitmaps at native or scaled resolution, wide axis-aligned and diagonal strokes accept quantized gains from 1/256 to 1 for blend modes `0`–`5` within the extended budget. A fully covered axis-aligned stroke can use one clipped fill. Within the bitmap budget, expanded work per native task is limited to 33,554,432 visible pixels for opaque axis-aligned copies on software bitmaps and 20,971,520 for the other listed strokes. Diagonal work includes the visible spans as well as the pixels they cover.

Fully covered opaque-copy and additive diagonals can fill the covered rectangle after clipping either endpoint, including at a corner. The bridge checks up to four edge intersections and allows up to two pixels of cross-axis excess from inward rounding.

`LICE_DrawCBezier`, `LICE_FillCBezier`, `LICE_FillTriangle`, `LICE_FillTrapezoid`, and `LICE_DrawText` accept coordinates from −1024 to 1024.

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

Drawing-context handles can target LICE operations while their system bitmap is live. The legacy screenset name uses the typed state callback. `LICE_LoadPNG` and `LICE_LoadPNGFromResource` accept a destination bitmap and return the same handle on reuse. On Windows, `LICE_LoadPNGFromResource` takes a resource name or ID. Pass `null` for the host executable or `{nativeModule:id}` for a module or resource mapping published through `ReaWeb_PublishNativeObject`. `ShowPopupMenu` accepts a track or item handle when the menu name specifies that context.

`LICE__GetBits` returns `{width, height, pixels}` for up to 8,192 pixels, or `null` when the bitmap has no pixel storage. Use `method(bitmap, 'ReadPixels', x, y, width, height)` or `method(bitmap, 'WritePixels', x, y, width, height, pixels)` for rectangular regions of an owned LICE bitmap. Coordinates start at the top left. Rows contain packed SDK pixel integers and each call handles up to 8,192 pixels. Writing requires Native write access.

`LICE__GetBits(bitmap, 'view')` returns `{view, width, height, rowSpan, flipped}` for live pixel access. Call `method(view, 'ReadSpan', offset, count)` or `method(view, 'WriteSpan', offset, pixels)`. The offset is in pixels from the first physical row. Each span accesses up to 8,192 visible pixels within one row. Storage changes invalidate the view.

Pass `'storage'` to access across physical rows, including stride padding. Padding is initialized to zero when the current allocation is first exposed through this mode. Each span can access up to 8,192 pixels.

`PCM_Sink_ShowConfig(config, size, parent)` accepts an installed encoder's four-byte tag or the complete configuration returned by a dialog in the same document. Pass the exact byte count and use `'self'` or a verified host window handle as parent. Use `native.read(handle)` to copy the configuration and `native.release(handle)` to close the dialog. `PCM_Sink_Create` and `PCM_Sink_CreateEx` accept up to 128 channels and 1.536 MHz, subject to encoder support.

`PCM_Sink_CreateEx` accepts up to 512 channels and rates up to 4 MHz with explicit WAVE, AIFF, CAF or WavPack configuration. The same limits apply with `buildpeaks`. Explicit FLAC accepts 1–999 Hz and `buildpeaks` with up to eight channels. A four-byte FLAC tag or complete settings from the host dialog in the same document can request up to eight channels above 1.536 MHz through 4 MHz. The encoder may return `null`. For extended rates or more than 128 channels, `channels * rate * 8` must fit a signed 32-bit integer. Windows REAPER 7.86 writes AIFF requested at 1 Hz as 2 Hz. In the Windows tests, REAPER's CAF reader did not reliably decode the resulting files above 128 channels.

An installed native encoder can publish a `ReaWeb_NativeEncoderProfile` with `REAWEB_NATIVE_ENCODER_PROFILE` through `ReaWeb_PublishNativeObject`. With host file access, pass `{nativeEncoderProfile: id}` as `cfg` to `PCM_Sink_CreateEx`. The byte count, channels, rate and `buildpeaks` must match the profile exactly. The same numeric limits apply. The bridge retains a copy of the configuration until the sink is released. The encoder must remain loaded while its sinks are live.

`method(sink, 'WriteDoubles', {buffer, samples}, frames, channels, offset, spacing)` accepts a document buffer of consecutive equal-length channel planes. `samples` counts doubles across all planes. `offset` and `spacing` count samples within each plane. A buffer handle avoids converting nested sample arrays within the QuickJS execution budget.

A native encoder extension can publish a valid `ReaWeb_NativeEncoderConfig` for an installed format. Pass `{nativeEncoderConfig:id}` and the exact configuration size to the sink constructor. The sink keeps a private copy.

Pass `null` and size `0` to `PCM_Sink_Create` or `PCM_Sink_CreateEx` to use the host's default configuration.

The registry contains 879 REAPER 7.86 declarations. `describe(name).constraint` documents parameter and platform limits. `AddRemoveReaScript(add, section, path, commit)` and `ExecProcess(cmdline, timeoutmsec)` forward the supplied SDK arguments after confirmation in REAPER. Both require host UI and action grants. Commands, paths and process results share the Native payload limits. REAPER displays a `ReaScriptError` diagnostic after the active ReaScript exits. Lua's termination prefix belongs to the Lua wrapper. `SetRenderLastError` supplies a diagnostic for REAPER to consume during output sink creation.

`TrackFX_GetPreset` returns the full `.vstpreset` path when REAPER reports a file-backed VST3 preset. Read the string from `out.presetnameOut`. Its byte capacity includes the terminating null.

LICE blits accept WDL blend modes and the bilinear, source-alpha, and ignore-scaling flags. `LICE_ScaledBlit` forwards reserved operation values 6–239 to the SDK. REAPER 7.86 software bitmaps remained unchanged in the tested modes. At the SDK's 1/256 gain resolution, `LICE_ScaledBlit` accepts −32895.5 to 32897.5 for plain copy and ±32896.5 for add and dodge. With source alpha, those three modes accept −32768 to 32767.99609375. Multiply accepts −127.5 to 129.5, overlay accepts ±257.00390625, and HSV adjustment accepts −174.01171875 to 174.0078125. Channel-copy modes copy pixels through `LICE_Blit` and the `LICE_ScaledBlit` integer path. Channel modes that require resampling follow the host renderer. The Windows software renderer leaves those pixels unchanged. `SetMouseModifier` accepts the SDK's reset value `-1` and the `1024` bit for command selection and movement flags. Pass a Boolean to write a `B_*` property through `GetSetRegionOrMarkerInfo`.

`WDL_VirtualWnd_ScaledBlitBG` accepts a bitmap or `{bitmap, margins?, outside?, alphaFlags?}` and WDL region flags. Sliced margins use one-based `[left, top, right, bottom]` values. A nonpositive value on any side selects whole-image scaling and ignores `outside`. An outside margin may exceed its corresponding inner margin when both bands fit within the source. Keyboard accelerator messages accept `{key, down, system?, repeat?, scanCode?, extended?, altContext?, previous?, time?, point?}`. `AddCustomizableMenu` accepts the name of a registered native `accel_section` or `null` for the main action section. An out-of-range `joystick_getpov` index on a valid device returns the SDK sentinel `655.35`.

Encoder configuration, Undo snapshots, transport and solo changes, FX operations, docking, the action selector, and audio and MIDI device initialization run on the main thread. Their synchronous host work is accounted for separately from the JavaScript budget.

For `GetSet…Info_String`, pass null or initial text for a query and read the named field in `out`. Writes take a string and return the SDK boolean. `ResolveRenderPattern` accepts a null path. Pass null and zero capacity to query the required size, then read the filenames from `out.targets`.

Use `method(handle, name, ...args)` with owned SDK interfaces. Submit interleaved samples to a configured pitch shifter with `BufferDone(samples)` and read them with `GetSamples(frames)`. `ResamplePrepare(frames, channels)` returns the required input count, and `ResampleOut(samples, outputFrames)` returns interleaved output. Use `Extended` with an official `RESAMPLE_EXT_*` integer for resampling mode, feed direction, preallocation or fractional reset. Feed mode takes a boolean. Pitch shifters accept channel-limit and output-BPM operations. PCM sinks accept planar samples through `WriteDoubles` and expose format, bit depth, rate adjustment, block time and peak methods. `Extended` returns the SDK status for format-specific operations. MIDI event lists accept `{frameOffset, bytes}` and use a byte cursor.

`PCM_Sink_GetExtension` uses the host default for an empty or shorter-than-four-byte configuration. An unknown four-byte encoder tag returns an empty string.

`PCM_Sink_CreateEx` accepts `cfg = null` and `cfg_sz = 0` for extended sample rates or channel counts when the host reports WAVE as its default encoder. The output contains WAVE data regardless of the filename suffix. The signed byte-rate limit applies.

MP3 and Opus accept extended input rates from 1–999 Hz and above 1.536 MHz through 4 MHz with up to eight requested channels using either a four-byte format tag or complete settings from the host encoder dialog in the same document. For MP3 requests with 3–8 channels, pass the channel count reported by `GetNumChannels` to `WriteDoubles`. Below 200 Hz, one write can contain at most `floor(65536 * sampleRate / (200 * channels))` frames. Time spent writing low-rate samples in the encoder is excluded from the script budget. The installed encoder determines the output rate.

With the four-byte Vorbis tag (`vggo`) or a complete configuration, the bridge accepts requests for up to 255 channels from 1 Hz to 4 MHz within the byte-rate limit. Check for `null` if the host cannot create the encoder. Read a full configuration from the host dialog in the same document or use a published native configuration. Below 200 Hz, `WriteDoubles` accepts up to `max(N, floor(65536 * sampleRate / (200 * channels)))` frames per call. `N` is 256 when the channel count matches `GetNumChannels()` and 16 otherwise. Use a managed buffer for large sample planes to preserve block size within the 256 KiB input limit. For low-rate Vorbis and configurations above 128 channels, `WriteDoubles` compensates the script deadline for time spent in the host encoder.

`method(pitch, 'Extended', 1)` queries `REAPER_PITCHSHIFT_EXT_GETMINMAXPRODUCTS` and returns `{returnValue, out: {minimum, maximum}}`. Use `null` or leave out an output argument to request its value. Pass `{omit: true}` to skip that output. Skipped and unavailable values are `null`. The third native pointer may be omitted or explicitly passed as null.

For managed DSP blocks, pass `{buffer, samples}` to `BufferDone` or `ResampleOut`. Here `samples` counts interleaved values. `GetSamples(frames, outputBuffer)` and `ResampleOut(input, outputFrames, outputBuffer)` return `{frames, buffer}` for the output written. Use `ResamplePrepare(frames, channels, true)` to prepare larger managed blocks. A managed block holds up to 131,072 doubles. The SDK reports the actual frame count, and a pitch shifter may return the output in several reads. Per `run()` task, managed pitch-shifter reads can spend up to 50 ms inside the SDK in addition to the 25 ms execution budget.

To prepare pitch-shifter input separately, call `method(pitch, 'GetBuffer', frames, inputBuffer)` with a document buffer sized for the interleaved block. Fill the buffer from byte offset zero, then call `method(pitch, 'BufferDone', framesFilled)` to submit its prefix. `Reset` cancels a pending block.

`PCM_Source_CreateFromSimple(null, relativeWavPath)` opens an entry-local WAV of up to 2 MiB. It accepts canonical integer PCM and 32-bit or 64-bit IEEE float, including their `WAVE_FORMAT_EXTENSIBLE` subtypes. Extensible integer samples use left-aligned valid bits. Pass `({channels, rate, samples}, null)` to create an immutable PCM source. Supply interleaved samples inline or as `{buffer, frames}` with SDK double samples.

Pass `{nativeDecoder:id}` as the decoder to use a native factory published through `reaweb_native_objects.h`. The SDK takes ownership of the decoder on success. An explicit filename requires host file access.

`PeakBuild_Create` and `PeakBuild_CreateEx` accept `{copy:source}` with host file access. REAPER builds peaks using an independent decoder from a supported file-backed source. The original remains usable.

Use `method(source, 'Extended', operation, ...args)` on a live PCM source. The result includes the SDK status and named outputs.

| Selector | Additional arguments | Output |
| --- | --- | --- |
| `0x10001` (`OPENEDITOR`) | Independent MIDI source only. Pass `GetMainHwnd()`, optionally followed by two `null` values. | `returnValue` |
| `0x10002` (`GETEDITORSTRING`) | Index `0` or `1`, optional `null` to omit editor history | `returnValue`, `out.description`, `out.hadEditor` (null when skipped) |
| `0x10006` (`GETASSOCIATED_RPP`) | — | `out.path` (requires host file access) |
| `0x10007` (`GETMETADATA`) | Key, byte capacity | `out.value` |
| `0x10008` (`SETASSECONDARYSOURCE`) | Destination editor's primary take source. Independent sources also accept `null`. Project takes optionally accept `{move: true}` or `{share: true}`. | `returnValue`. Move also returns `out.detached` and `out.attached`. |
| `0x1000B` (`SETSECONDARYSOURCELIST`) | Array of secondary MIDI take source handles, optional `closeUnlisted` flag. Pass `[], true` to clear. | `returnValue`. Clear also returns `out.closed` and `out.remaining`. |
| `0x1000C` (`ISOPENEDITOR`) | Omit or pass `0` to query, `1` to close. Optional final `null` omits flags. | `returnValue` (SDK status), `out.flags`, `out.hidden` |
| `0x1000D` (`SETEDITORGRID`) | Whole-note division, integer swing mode, swing amount | `returnValue` |
| `0x10010` (`GETITEMCONTEXT`) | — | `out.item`, `out.take`, `out.track` (validated project handles or null) |
| `0x10004` (`SETITEMCONTEXT`) | Item and its take from the current project, for a source declaring synchronous access | SDK status |
| `0x10005` (`ADDMIDIEVENTS`) | `{events, frames, sampleRate, time?, itemTime?, playRate?, latency?, mode?, quantize?, quantizeCutoff?, pooled?}` | `returnValue` |
| `0x10012` (`GETBITRATE`) | — | `out.bitrate` |
| `0x10013` (`ENUMMETADATA`) | Index | `out.key`, `out.value` |
| `0x10014` (`GETINFOSTRING`) | Byte capacity | `out.value` |
| `0x10009` (`SHOWMIDIPREVIEW`) | Owned MIDI event list or `null` to stop | `returnValue` |
| `0x20008` (`WRITE_METADATA`) | Entry-relative path, ordered `[key, value]` pairs, flags `0–3` (default `2`) | SDK status in `returnValue` |
| `0x40000` (`GETBPMANDINFO`) | — | `out.bpm`, `out.offset` (seconds) |
| `0x80000` (`GETNTRACKS`) | — | `returnValue` (track count), `out.channelMask` |
| `0x80001` (`GETTITLE`) | — | `out.title` |
| `0x80002` (`ENUMTEMPOMAP`) | Index | `out.change: {time, qn, bpm, numerator, denominator, linear}` |
| `0x80004` (`GETNOTATIONSETTINGS`) | Selector `0`, `1`, or `2` | `returnValue` and `out.keySigMap`, `out.semitones`, or `out.clef1` and `out.clef2`, respectively |
| `0x90001` (`WANT_TRIM`) | — | `out.samples` (decimal string), `out.start`, `out.end` |
| `0x90004` (`EXPORTTOFILE`) | New `.mid` or `.midi` inside the app directory | `returnValue` |
| `0x90006` (`ENUMSLICES`) | `null` for count, a slice index for its beat-snap offset, or index and `true` for an owned decoder | `out.count`, `out.bpm`, `out.offset`, optional `out.decoder` |
| `0x90008` (`SETPREVIEWTEMPO`) | `0` requests project tempo, or specify 1–2,400 BPM. Requires write access. | `returnValue` (source status) |
| `0x90009` (`GETRAWMIDIEVENTS`) | `{sampleRate, frames, start?, bpm?}` and SDK `RAWMIDI` flags | `out.events` (owned list) |
| `0x9000B` (`NOTIFYPREVIEWPLAYPOS`) | Preview position in seconds or `null` on stop. Requires write access. | `returnValue` (source status) |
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

`OPENEDITOR` and `SETASSECONDARYSOURCE` require write and host UI access. A document-owned, detached MIDI source can request an editor or pass an open primary MIDI take source or `null` to request attachment without creating a take. REAPER 7.86 returned `0` for independent memory and file sources in these tests. Check `ISOPENEDITOR` before relying on the association. Close any active association with `ISOPENEDITOR(1)` before releasing the source.

For project takes, use two distinct MIDI take sources from the active project. The default attachment mode requires editor status `0` on the receiver and an active destination editor.

Pass `{share: true}` to attach a secondary take to a second open editor without detaching it from the first. The take must be secondary in exactly one other editor. Sharing excludes temporary managed takes. The call returns the SDK status. Close either editor to keep the association in the other.

Pass `{move: true}` to detach a secondary source and attach it to the destination editor in one request. The destination can be an open inactive editor while another MIDI editor is active. The bridge verifies the destination before detaching, rejects ambiguous editor membership, and preserves the current focus. `returnValue` is `1` when attachment is verified and `0` otherwise. If detaching succeeds and attaching fails, the result has `out.detached: true` and `out.attached: false`. Retry from the detached state with the same option. A source already attached to the destination returns success without another detach.

`method(primaryTake, "ActivateMidiEditor")` requires host UI access. It activates an open floating or docked MIDI editor without moving the pointer. macOS and Linux require an active MIDI editor to locate the target. It returns `true` only when REAPER confirms the active editor and take.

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

A move can set `releaseCachedFiles: true` with the shared host configuration grant (bit 512). On Windows, after a sharing violation, the bridge calls `reduce_open_files(2)` once, then revalidates the project references, file identity and bytes before retrying. macOS and Linux use normal file removal, which allows unlinking an open file. Files that cannot be removed remain in `retained`.

When a move returns `retry`, call `method(retry, 'Retry')` to finish removing retained files without saving again. The handle belongs to the original document and project. The bridge checks the unchanged saved project, open project references, adjacent backups, Undo history, file identity and file bytes. Retry returns `removed` and `retained`. Release the handle when finished.

```javascript
if (result.retry) {
  const pending = await reaper.native.run('return method(...input)', [result.retry, 'Retry'])
  if (pending.retained.length === 0) await reaper.native.release(result.retry)
}
```

The bridge creates no automatic Undo entry. An explicit Undo can remove the item and `read` then reports `attached: false`.

Call `SETSECONDARYSOURCELIST` on the source of the active MIDI editor's primary take with write and host UI access. Supply distinct, project-owned MIDI take sources from the current project. Each source must be closed or already secondary to that editor. `closeUnlisted` defaults to `false` and accepts a boolean or `0`/`1`. With a nonempty list, `true` detaches omitted sources.

The bridge clears project-owned secondary MIDI take sources with `[], true`, using individual SDK closes. It returns `1` when the primary editor stays open and no secondary sources remain, or `0` for an incomplete clear. `out.closed` counts verified detachments. `out.remaining` is `null` if the final editor state cannot be verified. Completed detachments persist across retries. Takes also enumerated by another verified MIDI editor are left attached. A native empty-list call in Windows REAPER 7.86 kept the current secondary sources attached.

`PCM_Source_BuildPeaks` can build caches for document-owned WAV snapshots and for owned sources opened with host file access. With host file access, borrowed WAVE, AIFF, FLAC, MP3, Ogg Vorbis, Opus and WavPack sources and validated MIDI take sources use independent copies. Audio copies retain the bounds and reverse state of up to 20 `SECTION` layers. Borrowed WAVE, OPUS and WAVPACK sources support up to 22 layers on macOS and Linux. Deep copies can block the host thread for several seconds. File-backed REX take sources with up to one `SECTION` layer also use an independent copy. If mode `0` returns zero, no further build call is needed. Once a build starts, use mode `1` until it completes and mode `2` to finalize it. Using `release(handle)` on an active borrowed build ends the build and releases its copy, even after the take has been removed. A new borrowed build reclaims stale copies from earlier builds.

A file-backed `VIDEO` source with up to sixteen `SECTION` layers can build audio peaks for media with an audio stream, including clips with picture and audio. The original decoder and its independent copy must report available audio with the same stream classification, channel count and positive sample rate.

`GETLAPPING` accepts up to 8,192 inline samples or 131,072 samples in a document buffer. Read managed samples with `ReadDoubles`. Entries beyond the returned count retain their previous values. The source selects whether lapping data is available.

`GETEDITORSTRING` and `GETSUGGESTEDTEXT` synchronously copy up to 4,095 UTF-8 bytes from verified loaded-module storage. Windows also checks that the returned address is read-only. An unverified pointer returns `NATIVE_UNAVAILABLE`.

`GETIMAGE` synchronously copies a PNG or JPEG still-source bitmap when its storage is verified to belong to a loaded module. Approximate and returned dimensions are limited to 1024 × 1024. The returned document bitmap can be read independently of the source and released with `reaper.native.release`.

`SHOWMIDIPREVIEW` requires write and host UI access. Pass `null` on a project take's `MIDI` source to request all notes off and read the SDK status. This status alone does not confirm audible output.

A project MIDI take open exclusively in the active editor accepts an event list. Release the original after the call. The bridge keeps a private copy until the editor window closes, with a limit of 2048 copies and a 16 MiB event budget per window. In REAPER 7.86 tests the primary source read the list and the secondary source returned `0`. Neither produced track MIDI events.

Document-owned PCM sources require a preview contract registered through `ReaWeb_DeclareSourceMidiPreview`. Under `REAWEB_SOURCE_MIDI_PREVIEW_COPY_V1`, the provider copies the required events before returning. Under `REAWEB_SOURCE_MIDI_PREVIEW_RETAIN_V1`, the provider may read a private bridge copy asynchronously. Pass `null` to stop. The provider must acknowledge stop before the copy can be reclaimed. A stop or replacement awaiting acknowledgement returns `RESOURCE_BUSY`. Release the original list after the start call. The provider must stop all readers before its source destructor returns.

`REAWEB_SOURCE_MIDI_PREVIEW_COMPLETION_V1` also lets the provider acknowledge natural completion for the generation it copied at start. `method(source, 'AuditionStatus')` polls the provider on the host thread and returns `{active, generation}`. The generation is a decimal string, and `active` means the provider has yet to acknowledge release of the current list. The host polls outstanding lists during its normal ticks, including when the page makes no calls. The bridge releases its private list after the matching generation is acknowledged or the provider confirms stop.

`WRITE_METADATA` requires write and host file access. Bit `1` merges metadata. Bit `2` requires a new file and prevents in-place updates. Use `2` (default) or `3` to preserve the input.

Flags `0` and `1` allow the decoder to **modify the original even when given a different output path**. The document must own a file source opened from a regular file under the entry directory with no additional hard links. An existing output path must match that source. The SDK returns `1` for a new file, `2` for an in-place update and `0` if no update was made. Use format-specific keys. The limit is 256 pairs and 64 KiB of key and value storage.

For MP3, use `TITLE` to write the standard ID3v2 `TIT2` frame. REAPER 7.86 can store `ID3:TIT2` as a custom text field.

For MIDI sources, `GETNOTATIONSETTINGS` selector `0` copies up to 8,192 native key-map values in groups of four. Selector `1` reads the display transposition in semitones. Selector `2` returns the raw unsigned clef bytes. An unwritten clef is `null`. Windows REAPER 7.86 wrote only `clef1`, including after reopening a project that retained an independent lower-staff clef change.

`method(list, 'ReadRange', cursor, count)` returns `{events, next, done}` from an owned MIDI list. `method(input, 'GetReadBuf', cursor, count)` copies a page of the current device buffer. Start at byte cursor 0 and follow `next`. Each page carries up to 256 events and 48 KiB of event payload. A device cursor applies until the next buffer swap.

`GETRAWMIDIEVENTS` reads a project-owned MIDI take with up to 65,536 frames. Pass `1` for notes, `2` for unfiltered events or `3 | (channelMask << 4)` for filtered channels. Release the result list after reading it.

`ADDMIDIEVENTS` uses a document-owned event list. `latency` passes signed seconds to the SDK and defaults to `0`. The source determines event placement. `mode` defaults to `-1` (literal append). Use `-2` to append without applying default CC curves, `0` for overdub, `1` for replacement or `0x10000 | channelMask` for channel-targeted replacement. A zero mask selects no channels for replacement and still passes incoming events to the SDK. Overdub and replacement require ordered events with at least three bytes per event and complete note pairs within one block. Set `pooled: true` to apply these modes to a shared event pool.

For overdub and replacement, pass a positive quarter-note grid as `quantize`, or pass `{quantamt, quantstrength?, swingamt?, range_min?, range_max?, sizemode?, movemode?}`. Strength is 1–100 with a default of 100. Swing is 0–100 and defaults to 0. The range limits are ordered percentages and default to 0–100. Size mode `0` preserves length and `1` quantizes the note end. Move mode `-1` moves earlier, `0` allows either direction and `1` moves later.

With quantization enabled, `quantizeCutoff` is an optional limit in seconds from the write block's start. Zero leaves the SDK limit disabled. Replacement blocks can retain the recorded cutoff without enabling quantization. The host can clamp both note endpoints to the same position.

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

`PCM_Sink_CreateMIDIFileEx` accepts a live inactive project handle and an explicit BPM.

Preview descriptors accept `position` in seconds and `outputChannel`. Hardware output uses the SDK channel index and optional `1024` mono bit. Track output uses a project track index or a `track` handle with `outputChannel: -1`.

With host file access, a preview can take a file-backed WAVE, AIFF, FLAC, MP3, or Ogg Vorbis source borrowed from a project take. `PlayTrackPreview2Ex` also accepts borrowed Opus and WavPack sources and supports up to 22 `SECTION` layers around supported decoders. On macOS and Linux, WAVE, OPUS and WAVPACK support 23 layers. Copying and releasing deeply nested sources can block the host thread for seconds. Borrowed REX files allow up to one `SECTION` layer and require a matching decoder, file path, channel count and sample rate. The preview holds an independent copy that preserves each layer's bounds and reverse state until playback stops.

`PlayTrackPreview2Ex` can preview audio from a file-backed `VIDEO` source with or without picture and up to sixteen `SECTION` layers. The independent copy must match the file, audio stream classification, positive sample rate and channel count.

`method(preview, 'Update', {position?, volume?, loop?})` updates a running owned preview under the SDK lock and requires Native write access. The result and `native.read(preview)` report its current position, volume, loop setting, peak and output channel. `PlayTrackPreview2Ex` and its preview updates accept `volume` from −64 to 64. A negative value inverts the audio signal.

`PlayPreview` routes to a device output and `PlayTrackPreview2` can route to a project track. Read the preview handle for its current position. Use `Track_GetPeakInfo` for the destination track's meter. Stop with `StopPreview` or `StopTrackPreview2`, respectively, or release the handle.

With host file access, `PlayTrackPreview2` and `PlayTrackPreview2Ex` accept an explicit inactive project and a numeric `outputChannel` track index. Pass that same project to `StopTrackPreview2`.

`PlayTrackPreview2Ex` can preview a copy of a project-local MIDI take with a destination track handle. Omitting `midiTempo` uses REAPER's default preview tempo. Pass `midiTempo` from 1 to 2,400 BPM for a fixed tempo. Pass `null` as the project argument to use the current project. Use `StopTrackPreview2` or release the preview handle to stop. Start a new preview to change its BPM.

`midiTempo: 0` and `sliceTempo: 0` request native project tempo on the preview copy. Output depends on the decoder. The built-in MIDI source in REAPER 7.86 can accept zero without producing notes.

`PlayPreviewEx` passes finite `measure_align` values to REAPER. `PlayTrackPreview2Ex` accepts nonnegative values through `1048576.5`, including fractional values. REAPER schedules the onset. After switching project tabs, reacquire the project and target track before starting a preview. Both APIs accept a negative value for immediate playback.

With host file access, a project take's file-backed `SECTION` can preview from an independent copy that retains its section settings.

With an owned file-backed REX source and a destination track handle, pass `sliceTempo` from 1 to 2,400 BPM. The bridge applies this tempo to a private preview copy. `position` is the offset in seconds at the specified tempo. The host must decode the file as `REX`. In the tested REAPER 7.86 macOS arm64 and Linux x86-64 installations, the SDK opened the REX2 sample as a zero-length `WAVE` source with no audio, so these installations cannot use this mode with that sample.

With a fixed `sliceTempo` and both `PlayTrackPreview2Ex` scheduling arguments set to zero, `method(preview, 'SetSliceTempo', bpm)` stops and restarts that copy at the same source beat. Looping previews preserve the beat within the current source cycle. The result is `{bpm, position, sourceBeat}`. A failed restart keeps the preview stopped at its source beat. Retry with the same handle or cancel with `StopTrackPreview2` or release.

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

`get_config_var(name, null)` copies a verified setting into `returnValue` and reports the SDK byte count in `out.szOut`. Scalars return numbers, text returns a string, and MIDI tables, color tables and sink configurations return byte arrays. A 64-bit ReaScript counter returns `{int64}`. The bridge verifies active-project storage using SDK project offsets. See `describe('get_config_var').configFields` for the field layouts.

`projmasternch`, `projmasterpanlaw`, `projmasterpanlawflags`, `projmasterpanmode` and `projmastervuflags` read the current project’s master track. When the raw address differs from the project field, the named offset and the documented track property must resolve to the same storage.

`projmetrobeatlen`, `projmetroclick`, `projmetrov1` and `projmetrov2` use named SDK project offsets to read the synthesized click length in milliseconds, waveform selection, primary beat volume and secondary beat volume.

`__metronome_ptr` returns a borrowed PCM source handle while the active project supplies a source. A project revision or a source change invalidates the handle. An absent SDK field returns `null`. A live field without a verified layout returns `INVALID_ARGUMENT`. On Windows, an unreadable address returns `NATIVE_RESULT`. Use `get_config_var_string` for settings exposed as INI text.

Use `GetSetProjectInfo` with `RENDER_CHANNELS` and `RENDER_SRATE` for the named render settings. `get_config_var` preserves the raw SDK values. On Windows REAPER 7.86, `projrendernch` returns the render sample rate and `projrendersrate` returns the channel count.

Pass the name returned by `GetEnvelopeName` to `GetTakeEnvelopeByName` for an existing take envelope. This also works with localized names.

`OscLocalMessageToHost` dispatches addresses through REAPER's default OSC patterns. Use the `CSurf_OnOscControlMessage` variants for learned action bindings. Both accept `null` for the numeric argument pointer. `CSurf_OnOscControlMessage2` also accepts `null` for the string pointer.

`StartPreviewFade` accepts finite nonnegative durations in seconds. On Windows REAPER 7.86, it accepts a `PlayTrackPreview2Ex` preview. A legacy `PlayTrackPreview` can play successfully and still return zero from the fade request. The deprecated `GetAudioAccessorHash` can return empty for both track and take accessors that read audio successfully. Use `AudioAccessorStateChanged` for change detection.
