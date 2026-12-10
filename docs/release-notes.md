# ReaWebAPI

## Release Notes

- Prevent large `LICE_Clear` operations from consuming the JavaScript execution deadline. Bound the cumulative clear work per Native task.
- Fix timeouts during managed reads of large native pitch-shifter blocks.
- Accept `releaseCachedFiles` for verified project media moves on macOS and Linux.
- Fix MIDI peak drawing when the SDK supplies optional `min` values greater than the corresponding `max` values.
- On macOS and Linux, allow moving secondary MIDI sources to a verified inactive editor and preserve shared sources when clearing the secondary list.
- Support activating a verified docked MIDI editor on macOS.
