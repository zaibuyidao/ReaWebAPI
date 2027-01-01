#pragma once
#include <cmath>
#include <cstdint>

namespace reaweb {
// The host's optional nearest-index output may be populated while it scans
// earlier entries, even if it subsequently returns an exact hit. Request an
// exact lookup first. Never infer the returned index from that scratch value.
template<class Lookup>
auto video_cache_lookup(Lookup lookup, int64_t requested, bool allow_nearest, int64_t& matched) {
  matched = requested;
  auto frame = lookup(nullptr);
  if (!frame && allow_nearest) frame = lookup(&matched);
  return frame;
}

inline bool video_cache_distance_ok(int state, double fps, int64_t requested, int64_t matched) {
  return state != 0 || fps <= 5 || std::abs(double(matched) - double(requested)) <= 3 * fps;
}

// A forward playback miss may return a previous frame. Never rewind a
// continuous stream to satisfy it. An exact hit still follows the host.
inline bool video_cache_candidate_ok(int state, double fps, int64_t requested, int64_t matched,
                                     bool has_frame, int64_t previous) {
  return video_cache_distance_ok(state, fps, requested, matched) &&
    !(state == 0 && has_frame && matched != requested && matched < previous);
}

// Query states 1/2 can hold an approximate frame while the cursor moves.
// The preview requires an exact match after a jump, even inside this window.
struct VideoCacheWindow {
  double last_change = 0, previous_change = 0;
  int64_t last = 0;
  bool initialized = false;
  bool allow(int state, int64_t index, double now, bool discontinuity, int misc_flags = 0) {
    if (discontinuity || (state != 1 && state != 2)) initialized = false;
    if (state == 1 || state == 2) {
      if (!initialized || last != index) {
        previous_change = initialized ? last_change : 0;
        last_change = now;
        last = index;
        initialized = true;
      }
      return !discontinuity && previous_change > 0 && now - previous_change < 0.750;
    }
    return !discontinuity && ((state == 0 && !(misc_flags & 1)) || state == 3);
  }
};
}
