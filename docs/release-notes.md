# ReaWebAPI

## Release Notes

- Build the matching Linux WebView helper when building the extension target.

- Make WAVE peak generation in `PCM_Sink_CreateEx` available within the same limits as WAVE creation.
- Accept an empty `PCM_Sink_CreateEx` configuration for extended WAVE settings when WAVE is the host default.
- Support extended sample rates, up to 512 channels, and peak generation for explicit AIFF, CAF and WavPack configurations in `PCM_Sink_CreateEx`.
- Accept extended `PCM_Sink_CreateEx` settings declared by installed native encoders for an exact configuration, channel count, rate and peak flag.
- Build peak caches for borrowed WavPack and up to 19 `SECTION` layers, and reclaim stale decoder copies.
- Support `PCM_Source_BuildPeaks` on validated MIDI take copies.
- Support FLAC output with peak generation at 1–999 Hz.
- Accept 800–999 Hz input with default MP3 and Opus configurations and preserve native encoder resampling. Charge native write time separately from the script budget.
- Draw larger polygons with `LICE_FillConvexPolygon` by reducing scanline points or retaining the convex hull in physical coordinates within WDL's edge-search budget. Validate the physical edge slopes of small clipped polygons.
- Support `LICE_ScaledBlit` channel copies across bitmap scales, including flipped sources when the visible rectangle fits physical storage after destination clipping. Accept near-limit source advances for a single visible sample.
- Fix `LICE_ThickFLine` work-limit rejections for fully covered opaque-copy and additive strokes, including corner clipping, clipping both endpoints and short cross-axis excess from inward rounding.
- Expose the minimum and maximum product outputs of the native pitch shifter.
- Support margin redistribution, overlapping scaled margins, clipped bands and region flags on large sliced backgrounds in `WDL_VirtualWnd_ScaledBlitBG`.
- Prevent false timeouts when REAPER completes a slow `SetItemStateChunk` load.
- Support inverted gain on `PlayTrackPreview2Ex`, including gain updates during playback.
