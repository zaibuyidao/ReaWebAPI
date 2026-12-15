# ReaWebAPI

## Release Notes

- Forward signed scale values in `GetIconThemePointerForDPI` and blend operations 6–239 in `LICE_ScaledBlit`.
- Support signed 32-bit window and viewport coordinates and borrowed `OpenMediaExplorer` window handles on macOS and Linux.
- Support activating floating MIDI editors on macOS with `ActivateMidiEditor`.
- Allow two MIDI editors to share a secondary take with `{share: true}`.
- Pass `latency` through to `ADDMIDIEVENTS` and support MIDI preview event lists for project takes.
- Add preview position notifications and allow MIDI and slice previews to request the project tempo with `0` BPM.
- Support `WRITE_METADATA` flags `0` and `1`, which allow in-place updates. The default remains `2` (save as).
