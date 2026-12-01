# ReaWebAPI

## Release Notes

- Read nested commands from owned menu copies. Return typed spectral values after take-property writes and execute read-triggered spectral commands once per call.
- Expand Native SDK parameter support for optional outputs, typed object properties, MIDI color indices, metronome skip beats and document-owned control surfaces.
- Accept 1 MiB document buffers for MIDI event I/O and managed sorting. Support byte offsets for sorting data and scratch buffers.
- Handle signed and reversed geometry in additional LICE operations. Add integer overflow checks to clipping and fixed-point blending.
- Expand source fractions and playback rates for media section rendering. Accept managed PCM input in both peak calculators.
- Fix short output buffers for authorized path resolution and empty-buffer reads of legacy project state APIs.
- Complete authorized project loads and switches before invalidating prior project handles. Validate linked subproject handles against their current source.
- Fix macOS and Linux regression-test linking for owned menu snapshots by routing menu inspection through the host adapter.
