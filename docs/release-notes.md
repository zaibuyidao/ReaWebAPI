# ReaWebAPI

## Release Notes

- Return typed handles for envelope object properties and accept a null take in `GetDisplayedMediaItemColor2`.
- Support independent output omission in marker, envelope, MIDI event, source, track, FX and time map queries.
- Allow additional project queries, including time map and undo history reads, to access inactive tabs with host file access.
- Exclude host synchronization time from the script budget for `ApplyNudge` and track folder depth changes.
- Extend source-alpha gain for bilinear scaling to owned Windows system bitmaps with matching scales or both scales at least 0.5×. Expand the budget for wide copy strokes and axis-aligned add and multiply strokes.
- Support up to sixteen `SECTION` layers for video audio peaks and track previews. Raise the `PlayTrackPreview2Ex` alignment limit to 262144.25.
- Forward high-rate Vorbis requests up to 255 channels within the byte-rate limit. Fix timeouts during multichannel encoding and large bitmap destruction.
- Allow auto-crossfade changes in an explicit inactive project without changing the foreground toggle.
- Raise the `projfrbase` write limit to 10000. Allow base tempo changes at any edit cursor position on compatible stepped and linear tempo maps when stopped.
- Validate raw OSC bundles against the buffer size without a fixed nesting limit.
