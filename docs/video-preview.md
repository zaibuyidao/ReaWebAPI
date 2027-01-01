# Project video preview

`reaper.video` provides the final video of the project selected by REAPER's video window through Native Frame Streams or native presentation surfaces on Windows/macOS. The preview includes the project's video processing effects.

Run [reawebapi-video-preview.lua](../examples/integrations/video-preview/reawebapi-video-preview.lua) in `examples/integrations/video-preview` for the video demo. The video demo is not included in ReaPack.

## Host compatibility

Earlier compatibility runs covered REAPER 7.80, 7.81, 7.82, 7.83, 7.84, 7.85 and 7.86 on Windows x64, macOS arm64 and Linux x86_64. All three platforms were checked for RGBA playback and I420 pixel accuracy. Windows and macOS were also checked for native D3D11 and Metal presentation, respectively. The repository records the v0.3.10.26 test results in `docs/video-parity.zh-CN.md`.

The bundled Video Preview launcher requires ReaWebAPI v0.3.10.19 or later. Startup layout detection was introduced in v0.3.9.54. The backend locates the functions and data slots it needs in the loaded REAPER video module and validates their relationships before reading frames. If REAPER loads the video module later, detection runs when video is first requested. The result is cached for that module.

A new REAPER build can use the same detection rules when its video implementation and layout remain compatible. A change that prevents a unique match or fails a layout check disables the video backend. Validate new releases with actual project video on each target platform.

`getCapabilities()` reports `available: false` when detection fails or required host APIs are missing. In that case `openStream()` returns `VIDEO_HOST_UNSUPPORTED`. Project video preview requires no desktop-capture permission.

The historical layouts in `tests/video_reference_builds.hpp` remain available to the independent cadence probe. The fingerprint reader in `tests/video_reference/` is built only for the probe and regression tests. With `BUILD_TESTING=ON`, `video_fingerprint_tests --check <module>...` checks that historical registry.

## API

```js
await reaper.lifecycle.ready;
const videoArea = document.querySelector('#stage');
const canvas = videoArea.querySelector('canvas');
const context = canvas.getContext('2d');
const capabilities = await reaper.video.getCapabilities();
if (!capabilities.available) throw new Error(capabilities.error);
const stream = await reaper.video.openStream({
  source: 'project', resolution: 'fit', preserveAspect: true,
  width: Math.round(videoArea.clientWidth * devicePixelRatio),
  height: Math.round(videoArea.clientHeight * devicePixelRatio), updateRate: 'auto'
});
canvas.width = stream.info.width;
canvas.height = stream.info.height;
stream.on('data', frame => {
  if (canvas.width !== frame.width || canvas.height !== frame.height) {
    canvas.width = frame.width;
    canvas.height = frame.height;
  }
  context.putImageData(new ImageData(new Uint8ClampedArray(
    frame.bytes.buffer, frame.bytes.byteOffset, frame.bytes.byteLength
  ), frame.width, frame.height), 0, 0);
});
const clear = () => context.clearRect(0, 0, canvas.width, canvas.height);
stream.on('error', error => { clear(); console.error(error.code, error.message); });
stream.on('close', clear);
await reaper.lifecycle.on('cleanup', () => stream.close());
```

`getSourceInfo()` returns the final frame's `width`, `height`, `available`, `originalSupported` and `error`. Pending or absent frames report zero dimensions and null format and color fields. Without a stream, pending discovery retains the video backend for up to five seconds to allow asynchronous decoding.

Since v0.3.10.26 these fields are available before opening a stream and during capture.

| Field | Meaning |
| --- | --- |
| `hostFormat` | FourCC of the final host frame before conversion. A Video Processor can change it. Values are `RGBA`, `YV12`, `YUY2` or `null`. |
| `nativeFormat` | Existing planar format indicator. YV12 reports `i420`, other inputs report `null`. I420 stream eligibility also depends on dimensions, converter and matrix. |
| `colorMatrix`, `colorRange`, `colorConversion` | Project matrix for YUV, plus the recognized I420 range and converter. Unknown values are `null`. Windows display overrides appear in `surface.info` and leave these project values intact. |
| `projectFrameRate`, `dropFrame` | Project FPS and drop-frame timecode flag from `TimeMap_curFrameRate`. Both are `null` when the rate is unavailable. A project can have a frame rate even without video. The 75 FPS preview cap does not apply here. Drop-frame timecode describes frame numbering, independent of transport losses. |

`resolution` selects how output dimensions are resolved:

| Mode | Dimensions |
| --- | --- |
| `fit` | Requires physical viewport `width` and `height`. Fits the source inside this box without upscaling. Supply the actual video area's CSS size multiplied by device pixel ratio. |
| `source` | Uses the final frame's exact dimensions. Do not supply `width` or `height`. Unsupported sizes fail explicitly. |
| `custom` | Uses the supplied dimensions. Existing calls remain compatible, including the legacy 1280×720 defaults when omitted. |

`preserveAspect` defaults to `true`. Custom output uses opaque black letterboxing. Setting it to `false` allows stretching to the output box. The same-size conversion preserves RGB pixel values, while downscaled output uses area-weighted filtering and enlargement uses bilinear filtering. Original resolution does not imply HDR, higher bit depth or matching display color management. Pixel streams default to RGBA8 and can use I420 on supported frames.

`fit` and `source` require a valid decoded frame. Retry `VIDEO_FRAME_PENDING` after a short delay instead of substituting a guessed source size. Source-size changes update fit/source dimensions within the existing stream. Fit mode recalculates output inside the originally requested viewport bounds without upscaling. Changing the requested viewport or resolution mode still requires reopening. Custom streams retain their specified dimensions. Consumers share the resolution mode, requested viewport or custom dimensions, aspect policy and update rate. A conflicting request leaves other consumers intact.

Fit/source descriptors expose `dynamicResolution: true` and `layoutVersion: 3`. `info.width`, `info.height` and `info.stride` are attachment-time snapshots. Read `frame.width`, `frame.height` and `frame.stride` for each packet, and use `frame.bytes.byteLength` for its payload length. `info.maxBytes` is the 40 MiB capacity limit, not the current frame length. Custom streams retain fixed dimensions and layout version 1.

The returned object is an ordinary Native Stream consumer, including `latest()`, `on('data' | 'error' | 'close')` and `close()`. Media-frame timestamps are REAPER project seconds. A WebGL renderer can upload `frame.bytes` as an RGBA8 texture. Coalesce Canvas/WebGL updates through `requestAnimationFrame`.

On Linux, the verified SSE path converts BT.709 I420 directly to RGBA8. WebKit keeps pixel copies in JavaScript-managed typed arrays.

The demo’s **Web playback** menu applies to canvas and worker renderers. **Auto** draws on the next refresh. When the oldest packet has waited over 50 ms in a queue of at least three packets, or over 80 ms in a pair, it discards stale work. **Low latency** keeps only the newest packet. For RGBA8 frames of at least 16 MiB, the Linux WebGL renderer in this mode submits the upload and draw on arrival and flushes the commands. The compositor can combine multiple draws in a refresh. **Smooth** retains ordered delivery and waits for a second packet or about 16 ms at startup. The exported helper defaults to smooth for existing callers. All modes keep at most six packets within 128 MiB, release obsolete packets on a seek or invalidation, and stop scheduling animation callbacks when empty. A timeline change also invalidates unfinished macOS bitmap conversions. Native surfaces use their platform scheduler.

Project video retains up to three captured frames in order. Raw socket consumers can have three frames in flight, while shared-memory consumers use two. Both paths allow two frames waiting for transmission. A full waiting queue drops its oldest frame, so a slow consumer cannot accumulate unlimited latency or stall other consumers. Project video exchanges owned capture buffers and reuses outgoing payload storage within a 240 MiB capacity budget. Partial socket frames retain a publication reserve for the active profile, so slow socket consumers cannot exhaust storage needed by native-memory consumers. Switching to larger frames can wait for older in-flight frames to release their capacity. Under pressure, replaceable queued snapshots are discarded before admitting a new frame. Buffers still referenced by a consumer are never overwritten. Other Native Stream buffering policies are unchanged.

On supported Windows WebView2 runtimes, project video uses two read-only shared-memory slots per consumer. macOS delivers the same raw RGBA pixels through window-owned local resource URLs without an additional host-side copy. Linux uses a matching WebKit video module to map read-only native slots and copy each frame once into browser-owned memory. Keep `UserPlugins/reawebapi-video-<arch>/reawebapi-video-<arch>.so` alongside the matching helper. Socket metadata and ACKs protect both slots. The SDK completes each pixel copy before acknowledging it, preserving retained packet contents. Dynamic streams reserve two 40 MiB native slots per consumer, keeping their addresses stable while copying only each frame's valid pixels. Native slots have a separate 256 MiB total budget. Unsupported runtimes or exhausted budgets retain raw binary socket transport. Other streams keep their existing transport.

`getState()` exposes source dimensions, the latest captured project position, frame age, subscribers and availability. `getDiagnostics()` adds captured/produced frames, `clearedFrames`, capture failures, dropped frames, average capture FPS and `captureMs`, the most recent successful frame capture time. Empty polling does not overwrite that timing. `actualFPS` counts successful captures, not distinct visual content or displayed frames. Static images and lower-frame-rate media can still produce visually identical captures. Clear packets are excluded from `capturedFrames` and included in `producedFrames` when publication succeeds. `transportLatencyMs` measures the latest frame's send-to-ACK round trip from any consumer, including page callback handling but excluding Canvas/GPU presentation. It is `null` until an ACK arrives. Additional transport diagnostics remain in `reaper.stream.getDiagnostics()`.

### Reading frame selection and timing

In v0.3.10.26, `getDiagnostics().hostConfig` reports the video source project's fields `projvidw`, `projvidh`, `projvidflags`, `projfrbase`, `projfrdrop` and host fields `video_colorspace`, `video_delayms`, `video_defimglen`, `video_decprio`. Unknown values are `null`. These read-only settings describe the host configuration. Use `getSourceInfo()` for the effective source. Its `directDrawHD` is `active` for an observed Windows HD DirectDraw renderer, `configured` for a settings-based inference when the renderer is absent, or `null` otherwise.

`frameSelection` describes the last valid capture. Its `match` identifies an exact cache hit, a nearest fallback, a verified displayed or historical index, or a monitor-only frame. `cacheOffsetMs` is (selectedIndex − requestedIndex) × 1000 / project FPS. Negative values mean an earlier cached frame. `writePosition` is the sampled playback write head in seconds. REAPER's query already accounts for the instantaneous play rate, output latency and signed video delay. Applying the delay again will shift the preview twice. The packet timestamp remains the transport position. These measurements exclude compositor and physical display latency.

`frameSelection.miscFlags` records the running video module’s flags at capture time. Bit 0 disables approximate and historical matches in playback state 0. `unchangedReads` counts skipped duplicate captures, including stopped frames. `pendingReads` counts pending polls, `pendingMs` measures the current wait and `fallbackFrames` counts captures at a different index. A changed `timelineId` supersedes queued frames. Compare it with `frameSelection.timelineId` to detect a retained picture from before a seek. IDs wrap and are local to the stream. When consuming packets, compare successive IDs for inequality and release old queued buffers. Already transmitted packets can still arrive.

With cross-project video enabled in REAPER, a foreground tab without video can show another project's output. The stream belongs to the tab that opened it. Switching tabs closes that stream. A video source change within a tab keeps the stream, advances its timeline and follows the new project's frame rate, position, write clock and play rate.

The following read-only capture fields may be absent on older builds. Only display them when `frameSelection.timelineId` matches `timelineId`.

| Field | Meaning |
| --- | --- |
| `frameSelection.alternateProject` | The captured video comes from a different project tab |
| `frameSelection.fxMode` | Live integer `fx_mode` controlling FX placement relative to the cache |
| `frameSelection.playbackCacheSeconds` | Live `playback_cache` duration in seconds, independent of queue depth and nearby-frame tolerance |

Changing the cache settings in REAPER invalidates previously eligible fallback frames on the next poll. The extension leaves host preferences unchanged.

## Invalidation and state

A new stream first publishes an opaque black clear packet at the configured dimensions. When a seek has a source but its target frame is still decoding, all profiles can hold the earlier picture for up to 500 ms from the first pending read. The old picture keeps its original position. Ordinary decode waits in custom mode remain limited to 500 ms during playback or 100 ms while stopped. Missing input and REAPER rendering still clear the image. A clear packet removes retained content and does not indicate an available video source.

`status === 'ready'` identifies a valid source frame, including one retained during transient pending decode. Once cleared, `sourceWidth` and `sourceHeight` are `0` and `position` is `null`. Do not infer availability from packet arrival or black pixels alone. Clear the Canvas when the stream closes or reports an error.

| Error | Behavior |
| --- | --- |
| `VIDEO_RESOLUTION_LIMIT` | Reject oversized output on open. During a dynamic stream, clear the image and retain the connection until supported dimensions return |
| `VIDEO_PROFILE_CONFLICT` | Another consumer owns a different profile, without replacing its stream |
| `VIDEO_FRAME_PENDING` | Wait for a frame consistent with the current project state |
| `VIDEO_SOURCE_UNAVAILABLE` | No usable source frame or an invalid frame layout |
| `VIDEO_RENDER_BUSY` | Pause preview capture while REAPER is rendering, then resume |
| `VIDEO_PROJECT_CHANGED` | Close the old stream and require reopening for the current project |
| `VIDEO_HOST_UNSUPPORTED` | Reject opening when backend startup prerequisites are missing |

## Native I420

`format` defaults to `rgba8`. On verified Windows x64, macOS ARM64 and Linux x86_64 converters, `format: 'i420'` with `resolution: 'source'` copies the final native Y/U/V planes without an RGB conversion or new chroma subsampling. `openStream()` retains the requirement for widths divisible by 16 and even heights. Native `openSurface()` accepts valid even dimensions, copies each Y/U/V plane using its source row stride, and converts and scales on the GPU. CPU conversion restrictions are unchanged. The verified conversion is limited-range BT.709. Windows supports the verified FFmpeg 54 and 62 SSE conversions, Linux x86_64 supports the verified FFmpeg 60 SSE conversion, and macOS ARM64 uses the native NEON conversion. Other converter configurations retain RGBA. Other native formats, matrices and platforms reject the request with `VIDEO_FORMAT_UNSUPPORTED`. `capabilities.formats` advertises available paths. `sourceInfo.colorMatrix` can also identify BT.601/BT.2020 without enabling their I420 output.

An I420 packet contains full-size Y, then quarter-size U and V planes, packed without row padding. `frame.stride === frame.width` and `frame.bytes.byteLength === frame.width * frame.height * 3 / 2`. `info.maxBytes` remains the 40 MiB capacity limit. The descriptor carries `colorMatrix: 'bt709'`, `colorRange: 'limited'` and `colorConversion: 'reaper-sse' | 'reaper-neon'`. Use the indicated converter's integer rounding to reproduce CPU RGBA readback. The existing pixel budget applies to the equivalent RGBA dimensions. Format joins the first-consumer profile. Compatible size changes retain the I420 stream. Changes to native format, color matrix or converter that no longer satisfy the profile close it with `VIDEO_FORMAT_CHANGED` in video state. Reopen or fall back to RGBA.

The demo's web renderer keeps source-resolution I420 textures and draws into a surface sized in physical display pixels. Windows native I420 presentation prefers the D3D11 video processor, repacking the shared source planes as NV12 without resampling. Unsupported devices or dimensions retain the shader path. Windows shader and WebGL fallbacks use area-weighted YUV downscaling before the BT.709 display matrix. macOS Metal and macOS/Linux I420 WebGL retain bilinear RGB scaling after their host-specific integer YUV conversion. Windows area-filter shader footprints are bounded to 16 source pixels per axis, with bilinear enlargement. The system video processor uses driver-provided scaling without this application-level limit. Native REAPER output can still differ with its selected renderer and driver. Original-pixel mode keeps 1:1 drawing. Display resizing does not change stream dimensions. Unsupported sources and WebViews retain RGBA rendering.

## Native presentation on Windows and macOS

RGBA WebGL and Canvas 2D previews redraw at physical display dimensions while retaining their source pixels. WebGL uses area-weighted downscaling, and Canvas 2D requests high-quality smoothing. The macOS bitmap path retains source-sized bitmap presentation. Fit streams still update their capture bounds after the existing resize delay. Custom output retains its requested capture dimensions.

For native presentation, fullscreen containers need a transparent `::backdrop`. Hide surrounding page content while fullscreen is active. Keep control spacing inside opaque backgrounds, using padding instead of exposed margins. The Demo applies these styles only to native presentation.

Windows x64 and macOS ARM64 support direct RGBA8 texture upload and the verified I420 conversions above, using D3D11 and Metal respectively. RGBA8 does not require another RGB conversion.

`getCapabilities().nativePresentation` reports `{available, backend: 'd3d11' | 'metal' | null}`. When available, `openSurface(options?)` opens a native video layer beneath the page's HTML content. It accepts the video profile options and shares capture and frame upload across native previews using the same profile. Windows I420 surfaces scale shared source textures in each viewport. For HD I420 using REAPER's DirectShow output (normally EVR), a source-resolution D3D11 surface can select the BT.709 display path (`colorConversion: 'reaper-directdraw'`) independently of the project matrix. This profile is available only through native presentation. Driver scaling and color conversion can differ from shader output. Metal surfaces share the converted RGB texture. Keep the page backgrounds over the video region transparent and give overlaid controls their own backgrounds, as in the Demo. Existing `openStream()` pixel delivery, Windows worker delivery and Linux web rendering remain available.

The returned surface exposes frozen `info` with the attachment-time video descriptor and `renderer: 'native-d3d11' | 'native-metal'`, read-only `closed`, `error` and `readablePixels: false`, and asynchronous `setLayout({rect, clip, preserveAspect})`, `getDiagnostics()` and `close()`. `rect` and `clip` contain finite `x`, `y`, `width` and `height` in CSS viewport coordinates, without multiplying by device pixel ratio. Width and height must be nonnegative, and zero hides presentation. `preserveAspect` defaults to `true`. `on('close' | 'error', callback)` returns an unsubscribe function. There are no pixel events, `latest()` or `read()`, and `info` does not expose transport tokens or URLs. A surface is not a Canvas, and Canvas readback or webpage snapshots do not contain its native pixels.

Unavailable platforms return `VIDEO_PRESENTATION_UNAVAILABLE`. Each window can own one surface. Opening another returns `VIDEO_SURFACE_IN_USE`. Close the current surface before replacing its profile. Layout changes resize or clip presentation without changing capture dimensions. The demo's native fit mode requests `resolution: 'source'` and fits the display layout, preserving full source textures and allowing differently sized windows to share one profile. Custom mode still requests the chosen capture dimensions. Source-size changes retain the stream and native device. Textures are resized per reusable slot, and the Windows swapchain or Metal layer is retained when the viewport is unchanged. Use `getDiagnostics()` fields `sourceWidth` and `sourceHeight` for current native input dimensions.

Native presentation diagnostics describe submission and presentation activity, not physical screen scanout. `sourceUploadedFrames`, `sourceConvertedFrames` and `sourceDroppedFrames` describe the shared source and must not be summed across its surfaces. On Windows, `sourceConvertedFrames` counts each I420 frame once when it is first drawn. A detached surface reports `{closed: true}`, optionally with `errorCode` and `error` for a renderer failure. Source decoding, GPU load and display refresh still limit throughput. This path does not guarantee a fixed frame rate for an arbitrary number of windows.

Windows reports `presentationCounter: 'dxgi-observed'`. It counts newly observed source frames identified by DXGI presentation statistics, rather than successful `Present()` calls or differences between submission IDs. Unobserved intermediate frames are not inferred, so the count and FPS can be lower than the actual screen presentation rate. When statistics are unavailable, `presentationAvailable` is `false` and `presentedFrames`/`presentationFPS` are `null`. `hasFrame` remains independent of these counters. macOS counts Metal presentation callbacks. These measurements do not prove that every frame was visible on screen.

The demo retries native RGBA when the source does not support native I420. The Demo falls back to its web renderer when native presentation is unavailable or reports `VIDEO_RENDERER_UNAVAILABLE`. Windows uses its existing worker path, while macOS retains its web rendering fallbacks. The SDK does not silently turn an `openSurface()` result into a pixel stream. Applications choose their fallback explicitly. Native presentation does not enable WebView2 experimental texture streaming or alter ordinary window rendering settings.

When a viewport-fit Canvas preview reconnects after resizing, the Demo keeps the last drawn frame visible until the replacement draws its first frame.

The Windows native Demo shows target, capture, submission and DXGI observation rates together. It divides the change in `submittedFrames` by the elapsed seconds between polls. The first sample and a reset counter show a dash. Only the Demo adds `submittedFPS` to the top level of its diagnostics JSON. Submissions can remain queued across polling intervals. Check each active output when comparing displays. The DXGI estimate for this surface cannot identify other monitors' refresh rates.

The Windows Demo shows `sourceDroppedFrames` next to the surface's `droppedFrames`. The first counts incoming frames that found no free CPU slot. The second includes that shared count plus frames lost at this viewport. Count shared drops only once across multiple viewports. Unobserved DXGI submissions are tracked separately.

Windows surface diagnostics also include `presentationRetries` (new source frames that needed at least one retry on a busy swapchain), `unobservedPresents` (submission IDs skipped by statistics or evicted from the tracking queue), `statisticsFailures` (polls that could not obtain statistics) and `maxObservationGapMs` (longest sampling interval with a pending submission). Submission IDs include redraws. Keep unobserved submissions separate from both observed frames and drops.

On Windows, `refreshPeriodMs` estimates the refresh interval from DXGI synchronization samples and is `null` until enough samples arrive. The Demo also converts the unrounded interval into Hz. A 120 Hz refresh estimate still corresponds to a 60 fps target for a project playing at 60 fps with automatic updates. `singleRefreshSkips` counts unobserved submission IDs between two reports whose `PresentRefreshCount` advanced by exactly one. The queue must cover the entire ID range on that swapchain. This is a subset of `unobservedPresents`. Never add it to the drop count. A gap spanning multiple refreshes could also be a missed statistics sample.

On Windows, `initializing` indicates whether the D3D11 worker is still starting. When opening a cold surface, the bridge polls asynchronously for up to ten rounds within a 200 ms scheduling budget. An outstanding RPC or a suspended page can extend the elapsed time. The first frame can arrive later. Closing the page cancels the wait.

On Windows, `maximumFrameLatency` reports the configured swapchain limit in frames (1 or 2). `pendingPresents` counts submission IDs awaiting statistics, including redraws. `oldestPendingPresentMs` is the age of the oldest such ID, or zero for an empty queue. The pending count can exceed the swapchain limit.

`exposedSamplePoints` counts how many points in a 3 × 3 viewport grid hit the preview's top-level window or its children. It is `null` when unavailable. An overlay can intercept input while leaving video visible. This diagnostic never changes frame selection or rendering.

## Dedicated video worker on Windows

`openWorkerStream(worker, options?)` moves the WebView2 video mapping directly to a dedicated `Worker`. The worker receives and uploads pixels without a full-frame copy on the page thread. The returned connection exposes `info`, `closed`, `error`, `on('data'|'error'|'close', callback)` and `close()`. Data events contain frame metadata, without `bytes`, `data`, `latest()` or `read()`. The existing `openStream()` continues to return immutable owned packets, with RGBA as the default.

The Video Preview example implements the worker protocol in the `video-worker` and `worker-stream` sections of `index.html`. The SDK sends `{type:'reaweb-video', port, descriptor, buffer}`. The dedicated `MessagePort` carries `ready`, metadata `frame`, `error` and `closed` responses, and a `close` request. Shared slots are ACKed only after synchronous GPU upload or discard. Closing clears queued leases and transfers the mapping back in `closed` before detaching. Without a native mapping, the worker accepts the existing binary video transport. It does not impose a page-count limit.

Await `connection.close()` before terminating or reusing the worker. A failed worker or a one-second close timeout terminates that dedicated worker and detaches its consumer. Hidden-page and document cleanup also close these connections. The method requires WebView2 and rejects other engines with `UNSUPPORTED_FORMAT`. The demo uses it as the Windows web rendering path. Windows and macOS prefer native surfaces when available, while Linux retains web rendering.

## Ownership and limits

- `updateRate: 'auto'` follows the current project frame rate, including fractional rates such as 23.976 and 29.97, and updates while the stream remains open. The target is limited to 1–75 FPS, with a 30 FPS fallback when the project rate is unavailable. Numeric values retain the fixed 1–75 FPS mode, including fractional rates. Omitting the option selects `auto`, as does the Demo.
- State and diagnostics expose the requested `updateRate` and current `targetUpdateRate`. `stream.info.updateRate` is the numeric target at stream creation. Actual delivery depends on source decoding, host load and rendering. Displayed FPS is also limited by the display refresh rate. Auto and fixed modes are different shared profiles even when their current target rates match.
- One shared profile per current project. The first consumer selects format, I420 conversion, resolution mode, dimensions, fit bounds, aspect policy and update rate. Subsequent consumers must use the same values, otherwise `VIDEO_PROFILE_CONFLICT` is returned. Legacy custom defaults remain 1280×720. Each dimension is limited to 8192 and the RGBA payload to 40 MiB (10,485,760 pixels), covering UHD and DCI 4K. These are resource bounds, not resolution presets. Each of the three dynamic capture slots counts as 40 MiB against the existing 256 MiB shared producer-storage budget. The frame-rate range remains 1–75 FPS.
- Fit/source profiles adapt to final frame dimensions without reconnecting. Custom profiles keep their dimensions and optionally preserve aspect ratio with opaque black letterboxing. A dedicated video scheduler wakes the REAPER main thread independently of the extension timer. Internal video calls, pixel scaling/copying and publication remain on that thread. Frame transport uses the existing bounded binary stream.
- On Windows, an active project video stream enables high-resolution waits in the transport worker to reduce polling and ACK delays, with ordinary waits as a fallback. This leaves system timer resolution and the ACK protocol unchanged.
- During continuous playback, the backend reads an unseen selected host frame before advancing video. It checks the host display index on a cache mismatch and can search eight earlier indices during ordinary playback. It validates the project source, cached frame and monitor processing. The frame index or identity, source and monitor hashes, timestamps and format determine whether a frame needs another conversion. Auto follows distinct frames when project FPS × playback speed is at most 75. Above that threshold it limits capture to 75 FPS. The reported target remains the project-rate target. Numeric update rates retain their fixed deadlines. Unchanged or pending frames are retried at the next eligible scheduler wake. A stopped or paused frame with the same identity, dimensions, timestamps, indices and processing state is copied again after about 200 ms to catch in-place edits. Invalidation forces a fresh capture. This does not guarantee delivery of every source frame.
- For RGBA8 output, REAPER normally converts the frame to native RGBA in BGRA byte order. The extension copies, scales and reorders the channels. Verified I420 frames can also be converted directly using the host formulas. The extension does not decode media again. Source frame references remain local to capture. Only owned pixel bytes enter the stream.
- Video processing is activated on demand. The last consumer detaching releases the backend's scheduling state. An unclaimed stream expires after ten seconds. Closing, reloading and unloading use the existing stream cleanup.
- Hiding the App/page closes its video consumers, including a Dock transition that hides the page. Reopen when visible again. Opening from a hidden page rejects with `VIDEO_PAGE_HIDDEN`.
- Project changes close the old stream and increment its source epoch. Reopen after the project change. Consult state before presenting retained frames as current.

The backend depends on private REAPER functions and state. Compatibility across versions still requires host-level testing. RGBA, YV12 and YUY2 final frames were checked on Windows, macOS and Linux with REAPER 7.86. A YUY2 AVI was also tested on Windows with FFmpeg 62. Native output scaling, display color management and GPU presentation can differ from the captured source pixels.

Run `tests/video_reaper.py` against a new disposable profile for host acceptance. Compile/unit tests alone do not establish host-level video compatibility.

## Demo display and fullscreen

The Demo starts at original resolution and remembers the last output mode. Its Options menu combines display, output resolution and appearance controls. The default theme is dark, with a persistent light/dark choice. The native title-bar icon is hidden. Its video area reaches both page edges, while controls retain their own padding. The native fit preview retains source-resolution textures and updates only its display layout. Custom mode still selects capture dimensions. Web-rendered fit previews debounce resize and DPI changes and reopen when the requested physical viewport bounds change. Source-size changes update the active stream without reconnecting. Display controls toggle fullscreen, aspect preservation and original pixel size. Double-clicking the video also toggles fullscreen. Escape and the overlay button exit it.

With v0.3.10.26 the Demo shows the host format and project matrix separately from the stream format and output matrix. Project FPS is uncapped. DF and NDF describe timecode numbering. Hover over the project rate for the timecode description. Technical details include `sourceInfo`, capture `droppedFrames` and, on native surfaces, `surface.droppedFrames`. Older extensions can omit host format and timecode metadata.

Original pixel size selects source output and maps one video pixel to one display pixel. Floating windows resize within the current display work area and restore their previous size when disabled. Docked windows keep Docker geometry. Oversized images remain scrollable instead of placing controls off-screen.

Fullscreen uses a native fullscreen container on Windows and Linux, and WebKit element fullscreen on macOS. Linux requires an X11 window manager advertising fullscreen support. Unsupported WebViews report a visible error rather than treating maximization as fullscreen. The Demo shows source, stream and Canvas box dimensions separately, along with target, capture, receive and draw rates. Canvas submissions are not physical display scanout measurements.

High-resolution raw RGBA transport increases memory and copy bandwidth. Original 4K output is supported within the stated budgets, but 60 FPS is not guaranteed. Benchmark the source, profile, display and audio-device combination in use.

`tests/video_cadence.py` checks capture, reception and drawing callbacks, not final screen presentation. Separately sample the screen using a constant-frame-rate numbered fixture, then analyze CSV or JSON containing `samples` with `tests/video_display.py`. Specify the frame-number column, loop period and minimum frame rate. The analyzer also rejects missing and backward frame transitions. Calibrate the sampler first and keep the test window visible and display awake. Software virtual displays do not establish physical-screen acceptance.

The demo provides EN / CN language switching. On the web rendering fallback, verified original-resolution I420 sources use one GPU texture upload and host-specific integer conversion. Windows I420 uses an OffscreenCanvas worker when supported, while macOS and Linux I420 use main-thread WebGL2. macOS retains uncompressed ImageBitmap presentation for RGBA when available. Other RGBA paths use an OffscreenCanvas worker where supported, with main-thread WebGL or Canvas 2D fallback. The demo transfers packet ownership to its worker after reading metadata and bounds pending worker submissions to six frames. Diagnostics distinguish transport sequence gaps from renderer queue drops. Hardware and display refresh rate still limit presentation. The demo opts into `videoHighRefreshRate: true` through `ReaWeb_OpenEx`. For JSFX Web UI, set `JSFX_WebUI.videoHighRefreshRate` to `true` in the [association JSON](jsfx-webui.md#launch-settings). On macOS, newly created video windows disable WebKit’s near-60-Hz page-update preference through a guarded private feature API when available. The default is `false`, and other platforms retain their existing scheduling. Reopen the window after changing this setting. Unsupported WebKit versions keep system scheduling, which can limit updates to about 72 FPS on a 144 Hz display. This setting does not change source FPS or guarantee display throughput. See the [WebKit scheduling issue](https://bugs.webkit.org/show_bug.cgi?id=221673).

Outside editable fields, unmodified Space uses the existing DAW keyboard routing for REAPER playback, enabled by the demo launcher. Fullscreen exit restores the floating window’s REAPER owner on Windows.
