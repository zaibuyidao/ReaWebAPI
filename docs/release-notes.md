# ReaWebAPI

## Release Notes

- Pass `LICE_FillConvexPolygon` coordinates, gain, and mode directly to the REAPER SDK. The host handles edge selection, clipping, and blending.
- Allow additional native `LICE_ScaledBlit` cases for wide reverse sampling, source-alpha gain, and mode flags.
- Align `LICE_ThickFLine` with SDK blend handling and extend verified distant, integer-boundary, high-gain, and wide-stroke drawing modes. Use clipped visible pixels and antialiasing spans for large opaque and half-opacity strokes, including shallow diagonals.
