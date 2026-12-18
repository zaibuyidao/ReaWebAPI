# ReaWebAPI

## Release Notes

- Fixed MIDI replacement writes rejecting an empty channel mask or a recorded quantization cutoff when quantization is off.
- Fixed timeouts after drawing wide COPY strokes and relaxed source-alpha gain checks for system bitmaps at different drawing scales, including transfers to and from unscaled software bitmaps.
- On macOS and Linux, WAVE, Opus and WavPack support 22 nested `SECTION` layers for peak building and 23 for track preview.
- Low-rate Vorbis sinks accept 256-frame writes at the encoder’s reported channel count.
- Added macOS and Linux support for `GetColorThemeStruct` fields, indexed reads and additional fonts. Indexed reads now cover 136 more named colors on all platforms.
- Fixed a Linux hang or exit when a failed `ExecProcess` launch triggered host cleanup in the child process.

- `GetTakeStretchMarker` supports lookup by item or source position.
- `GetTrackInfo` accepts an omitted `flags` output.
- Fixed false negatives in `ValidatePtr2` when checking a borrowed `PCM_source*` against another project.
- Fixed a script timeout that could occur after `Main_SaveProjectEx` saved a project while relocating media on a slow mounted volume.
- `GetPlayLoopCnt` accepts `{omit: true}` to omit the skipped render pass output.
- `CreateMIDIOutput` returns `null` for out-of-range device indices, matching the SDK.
- `PCM_Source_BuildPeaks` supports up to 22 nested `SECTION` layers for borrowed WAVE sources on macOS and Linux.
- `PlayTrackPreview2Ex` accepts `measure_align` values up to `1048576.5`.
- With complete settings from the host dialog, `PCM_Sink_CreateEx` accepts MP3 requests for up to eight channels at extended rates and FLAC requests above 1.536 MHz through 4 MHz. The encoder determines the actual output.
- `projectconfig_var_addr` can update multiple lock options, switch grid modes directly and combine swing with frame or measure grids in active and inactive project tabs.
- `LICE_ThickFLine` allows a larger drawing budget for wide strokes on top-down, document-owned system bitmaps. Scaled blits and background drawing on macOS and Linux now account for source alpha when validating gain.
- Fixed Native timeouts during large system bitmap creation and scaling.
- On macOS and Linux, `LICE__SetFromHFont` can retain, borrow or take ownership of published fonts.
- On macOS and Linux, `GetColorTheme` and `GetColorThemeStruct('fonts')` now return timeline and item font snapshots.
