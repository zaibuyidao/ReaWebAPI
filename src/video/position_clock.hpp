#pragma once
#include <algorithm>
#include <cmath>

namespace reaweb {
struct VideoPositionClock {
  double position = 0, sampled_at = 0;
  double previous_rate = 1, previous_latency = 0;
  int play = -1, changes = -1;
  bool initialized = false;

  bool update(double current, double now, int playing, double rate, int revision, double latency = 0) {
    const bool running = (playing & 1) != 0;
    if (!std::isfinite(rate) || rate <= 0) rate = 1;
    // Allow for block-stepped write positions and automation. An abrupt rate
    // or device latency change invalidates the old presentation deadline.
    const double tolerance = running ? std::clamp(2 * latency + 0.025, 0.05, 0.15) * rate : 0.000001;
    const bool retimed = running && (std::abs(previous_latency - latency) > 0.001 ||
      std::abs(previous_rate - rate) > 0.05 * previous_rate);
    const bool moved = current != position;
    const double expected = position + ((play & 1) ? (now - sampled_at) * previous_rate : 0);
    const bool changed = !initialized || retimed || playing != play || revision != changes ||
      (moved && (current < position - 0.000001 ||
        std::abs(current - expected) > tolerance));
    // Repeated host positions do not advance the reference clock for seek detection.
    if (!initialized || moved || changed) { position = current; sampled_at = now; }
    previous_rate = rate; previous_latency = latency;
    play = playing; changes = revision; initialized = true;
    return changed;
  }
};
}
