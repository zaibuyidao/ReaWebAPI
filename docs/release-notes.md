# ReaWebAPI

## Release Notes

- Read audio files by time or frame with `reaper.audio.openSource()`. Choose the output sample rate and channel count.
- Process long files in cancellable PCM blocks. Closing or reloading the page releases its decoders.
