#pragma once
#include "core/core.hpp"
#include <filesystem>
#include <thread>
#include <map>
#include <chrono>

namespace reaweb {
enum class DiagnosticMode { Off, Basic, Debug };
enum class DiagnosticTarget { All, Apps, Window, Fx };
enum class DiagnosticCategory : unsigned {
  WebView = 1, JavaScript = 2, Native = 4, JSFX = 8, Audio = 16, Video = 32,
  Streams = 64, Performance = 128, All = 255
};
struct DiagnosticChoice {
  DiagnosticTarget kind;
  std::string label, value;
};
struct DiagnosticSettings {
  DiagnosticMode mode = DiagnosticMode::Basic;
  DiagnosticTarget kind = DiagnosticTarget::All;
  std::string target{};
  unsigned categories = static_cast<unsigned>(DiagnosticCategory::All), minutes = 0;
  bool warnings = false;
  bool matches(const std::string& app, int window, uint64_t fx) const noexcept;
  bool operator==(const DiagnosticSettings& other) const {
    return mode == other.mode && kind == other.kind && target == other.target &&
        categories == other.categories && minutes == other.minutes && warnings == other.warnings;
  }
};
void validate_diagnostic_settings(const DiagnosticSettings& settings);
DiagnosticSettings read_diagnostic_settings(const std::filesystem::path& file) noexcept;
void write_diagnostic_settings(const std::filesystem::path& file, const DiagnosticSettings& settings);

// Called only from the owning UI thread. Other threads are rejected before any I/O or lock.
class Diagnostics {
public:
  enum class Level { Error, Warn, Info, Debug };
  enum class Scope { Runtime, App };
  explicit Diagnostics(const std::filesystem::path& resource) noexcept;
  ~Diagnostics();
  void configure(const DiagnosticSettings& settings) noexcept;
  const DiagnosticSettings& settings() const noexcept { return settings_; }
  bool enabled(Level level, Scope scope, const std::string& app = {}, int window = 0, uint64_t fx = 0,
    DiagnosticCategory category = DiagnosticCategory::WebView) const noexcept;
  void event(Level level, Scope scope, const char* event, const std::string& app = {}, int window = 0,
    const char* result = "ok", const Json& fields = Json(), uint64_t fx = 0,
    DiagnosticCategory category = DiagnosticCategory::WebView) noexcept;
  // For explicit synchronization (e.g. tests). Never called on the Runtime tick.
  void flush() noexcept;
  const std::filesystem::path& directory() const { return directory_; }
  static std::string filename(const std::string& app);
  static constexpr uintmax_t file_limit = 2 * 1024 * 1024;
  static constexpr size_t file_count = 64;
private:
  std::thread::id owner_ = std::this_thread::get_id();
  DiagnosticSettings settings_;
  std::filesystem::path directory_;
  using Clock = std::chrono::steady_clock;
  struct Rate { Clock::time_point start{}; unsigned count = 0, suppressed = 0; };
  std::map<std::string, Rate> rates_;
  struct Writer;
  std::unique_ptr<Writer> writer_;
};
}
