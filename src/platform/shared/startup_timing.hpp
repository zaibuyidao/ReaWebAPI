#pragma once
#include "core/core.hpp"
#include <array>
#include <chrono>
#include <optional>

namespace reaweb {
// Main-thread observations. Values are offsets, not additive phase durations.
class StartupTiming {
public:
  using Clock = std::chrono::steady_clock;
  enum Stage { Open, EnvironmentWait, EnvironmentReady, ControllerStart, ControllerReady,
    Navigation, Loaded, Handshake, FrameRequested, FrameReady, Revealed,
    Discovered, Connected, Parameters, EditorSize, SizeRequested, Present,
    CapabilitiesReady, ParametersStart, EditorSizeStart,
    BindingReady, AssociationReady, HostPrepared, SizeRestored, CacheMatched, ReparentReady, HostAttached, StateNotified, Count };
private:
  Clock::time_point origin_;
  std::array<double, Count> marks_;
  const char* kind_ = "create";
  bool enabled_ = true;
public:
  explicit StartupTiming(Clock::time_point origin = Clock::now()) { reset("create", origin); }
  void set_enabled(bool enabled) {
    if (enabled_ == enabled) return;
    enabled_ = enabled;
    marks_.fill(-1);
    // A partially observed startup cannot be reconstructed. Resume on the next reset.
  }
  void reset(const char* kind, std::optional<Clock::time_point> origin = {}) {
    kind_ = kind;
    if (!enabled_) return;
    origin_ = origin ? *origin : Clock::now();
    marks_.fill(-1); marks_[Open] = 0;
  }
  void mark(Stage stage, std::optional<Clock::time_point> at = {}) {
    if (!enabled_ || marks_[Open] < 0 || marks_[stage] >= 0) return;
    marks_[stage] = std::chrono::duration<double, std::milli>((at ? *at : Clock::now()) - origin_).count();
  }
  Json snapshot() const {
    static const char* names[] = {"openMs", "environmentWaitStartMs", "environmentReadyMs", "controllerStartMs",
      "controllerReadyMs", "navigationMs", "loadCompleteMs", "runtimeHandshakeMs", "frameRequestMs", "frameReadyMs",
      "revealCompleteMs", "fxDiscoveredMs", "connectMs", "parametersReadyMs", "editorSizeReadyMs", "sizeRequestMs", "presentMs",
      "capabilitiesReadyMs", "parametersStartMs", "editorSizeStartMs",
      "bindingReadyMs", "associationReadyMs", "hostPreparedMs", "sizeRestoredMs", "cacheMatchedMs", "reparentReadyMs", "hostAttachedMs", "stateNotifiedMs"};
    Json marks = Json::object();
    for (size_t i = 0; i < Count; ++i) if (marks_[i] >= 0) marks[names[i]] = marks_[i];
    return {{"kind", kind_}, {"clock", "native-steady"}, {"milestones", std::move(marks)}};
  }
};
}
