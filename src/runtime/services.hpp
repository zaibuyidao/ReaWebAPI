#pragma once
#include "core/core.hpp"
#include "runtime/fs.hpp"
#include <memory>
#include <optional>

namespace reaweb {
const std::vector<std::string>& runtime_events();
const std::string* runtime_event_alias(const std::string& source);
const std::string& runtime_event_source(const std::string& name);
std::vector<std::string> with_runtime_event_aliases(std::vector<std::string> names);
Json theme_colors(const Host& host);
struct AppLaunchOptions {
  bool daw_keyboard = false;
  bool video_high_refresh_rate = false;
  std::optional<bool> isolation;
  static AppLaunchOptions parse(const Json& options, bool jsfx = false);
};
Json app_info(const fs::path& root, const fs::path& data, const std::string& id);
std::string runtime_platform();
std::string runtime_architecture();
Json system_diagnostics();
Json drag_payload(const fs::path& base, const std::string& method, const Json& args);

// Owned sources and all REAPER calls stay on the main thread. Peak building is
// advanced one native step per tick, never in a browser or file worker thread.
class AudioJob {
public:
  AudioJob(const Host& host, const fs::path& base, const Json& args, bool waveform);
  ~AudioJob();
  // Persistent decoders use the same verified, independently owned source.
  static constexpr int max_samples = 262144;
  void begin_read(const Json& options);
  std::optional<Json> read_step();
  void cancel_read();
  std::optional<Json> step();
private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}
