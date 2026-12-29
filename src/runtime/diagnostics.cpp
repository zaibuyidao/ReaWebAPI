#include "runtime/diagnostics.hpp"
#include "runtime/external_settings.hpp"
#include <algorithm>
#include <charconv>
#include <condition_variable>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <set>
#include <sstream>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#endif

namespace reaweb {
namespace {
std::string trim(std::string text) {
  const auto first = text.find_first_not_of(" \t\r"), last = text.find_last_not_of(" \t\r");
  return first == std::string::npos ? "" : text.substr(first, last - first + 1);
}
std::string read_ini(const std::filesystem::path& path) {
  if (!std::filesystem::exists(path)) return {};
  if (std::filesystem::file_size(path) > 1024 * 1024) throw Error("SETTINGS_INVALID", "ReaWebAPI.ini exceeds 1 MiB");
  std::ifstream stream(path, std::ios::binary);
  if (!stream) throw Error("SETTINGS_IO", "Cannot read ReaWebAPI.ini");
  return {std::istreambuf_iterator<char>(stream), {}};
}
bool valid_target(std::string_view value) {
  return !value.empty() && value.size() <= 240 &&
    value.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string_view::npos;
}
template<typename T> bool decimal(std::string_view text, T& value) noexcept {
  if (text.empty() || (text.size() > 1 && text.front() == '0')) return false;
  const auto end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, value);
  return parsed.ec == std::errc{} && parsed.ptr == end;
}
// Instance identifiers are local to one Runtime. A timed capture must not
// silently restart its countdown when REAPER next launches.
DiagnosticSettings persistent(DiagnosticSettings settings) {
  const bool instance = settings.kind == DiagnosticTarget::Window || settings.kind == DiagnosticTarget::Fx;
  if (settings.mode == DiagnosticMode::Debug && (instance || settings.minutes)) settings.mode = DiagnosticMode::Basic;
  if (instance) { settings.kind = DiagnosticTarget::All; settings.target.clear(); }
  return settings;
}
}
bool DiagnosticSettings::matches(const std::string& app, int window, uint64_t fx) const noexcept {
  if (kind == DiagnosticTarget::All) return true;
  if (kind == DiagnosticTarget::Apps) {
    if (app.empty()) return false;
    std::string_view ids(target);
    while (!ids.empty()) {
      const auto end = ids.find(',');
      if (ids.substr(0, end) == app) return true;
      if (end == std::string_view::npos) break;
      ids.remove_prefix(end + 1);
    }
    return false;
  }
  uint64_t id{};
  if (!decimal(target, id) || !id) return false;
  return kind == DiagnosticTarget::Window ? window > 0 && id == static_cast<uint64_t>(window)
                                         : kind == DiagnosticTarget::Fx && id == fx;
}
void validate_diagnostic_settings(const DiagnosticSettings& settings) {
  const bool debug = settings.mode == DiagnosticMode::Debug;
  if (!debug && settings.mode != DiagnosticMode::Off && settings.mode != DiagnosticMode::Basic)
    throw Error("SETTINGS_INVALID", "Unknown diagnostic mode.");
  if (settings.categories > static_cast<unsigned>(DiagnosticCategory::All) || (debug && !settings.categories))
    throw Error("SETTINGS_INVALID", "Select at least one valid diagnostic category.");
  if (settings.minutes && settings.minutes != 5 && settings.minutes != 15 && settings.minutes != 30)
    throw Error("SETTINGS_INVALID", "Choose Manual, 5, 15 or 30 minutes.");
  if (settings.kind == DiagnosticTarget::Apps) {
    if (settings.target.empty() && !debug) return;
    if (settings.target.size() > 4095)
      throw Error("SETTINGS_INVALID", "The App ID list exceeds 4095 characters.");
    std::set<std::string_view> seen;
    std::string_view ids(settings.target);
    for (;;) {
      const auto end = ids.find(',');
      const auto id = ids.substr(0, end);
      if (!valid_target(id) || !seen.insert(id).second)
        throw Error("SETTINGS_INVALID", "Enter distinct App IDs separated by commas. Use a-z, 0-9 and - (1 to 240 characters per ID).");
      if (end == std::string_view::npos) break;
      ids.remove_prefix(end + 1);
    }
  } else if (settings.kind == DiagnosticTarget::Window || settings.kind == DiagnosticTarget::Fx) {
    if (settings.target.empty() && !debug) return;
    uint64_t number{};
    if (!decimal(settings.target, number) || !number ||
        (settings.kind == DiagnosticTarget::Window && number > std::numeric_limits<int>::max()))
      throw Error("SETTINGS_INVALID", "Select a live window or JSFX instance.");
  } else if (settings.kind != DiagnosticTarget::All || !settings.target.empty()) {
    throw Error("SETTINGS_INVALID", "Invalid diagnostic target.");
  }
}
DiagnosticSettings read_diagnostic_settings(const std::filesystem::path& file) noexcept {
  try {
    DiagnosticSettings settings;
    std::string mode, kind, legacy_target;
    bool app_debug = false, runtime_debug = false;
    std::istringstream input(read_ini(file)); std::string line; bool section = false;
    while (std::getline(input, line)) {
      line = trim(line);
      if (!line.empty() && line[0] == '[') { section = line == "[Diagnostics]"; continue; }
      const auto equals = line.find('=');
      if (!section || equals == std::string::npos) continue;
      const auto key = trim(line.substr(0, equals)), value = trim(line.substr(equals + 1));
      if (key == "Mode") mode = value;
      else if (key == "TargetKind") kind = value;
      else if (key == "Target") settings.target = value;
      else if (key == "Categories" && !decimal(value, settings.categories)) return {DiagnosticMode::Off};
      else if (key == "Minutes" && !decimal(value, settings.minutes)) return {DiagnosticMode::Off};
      else if (key == "Warnings") settings.warnings = value == "1";
      else if (key == "AppDebug") app_debug = value == "1";
      else if (key == "RuntimeDebug") runtime_debug = value == "1";
      else if (key == "TargetAppId") legacy_target = value;
    }
    if (mode.empty()) {
      // A legacy Runtime capture never opted other Apps into detailed JS logs.
      if (runtime_debug) {
        settings.mode = DiagnosticMode::Debug;
        settings.categories &= ~static_cast<unsigned>(DiagnosticCategory::JavaScript);
      } else if (valid_target(legacy_target)) {
        settings.kind = DiagnosticTarget::Apps;
        settings.target = legacy_target;
        if (app_debug) settings.mode = DiagnosticMode::Debug;
      }
    } else {
      if (mode == "Off") settings.mode = DiagnosticMode::Off;
      else if (mode == "Debug") settings.mode = DiagnosticMode::Debug;
      else if (mode != "Basic") return {DiagnosticMode::Off};
      if (kind == "Apps") settings.kind = DiagnosticTarget::Apps;
      else if (kind == "Window") settings.kind = DiagnosticTarget::Window;
      else if (kind == "Fx") settings.kind = DiagnosticTarget::Fx;
      else if (!kind.empty() && kind != "All") return {DiagnosticMode::Off};
    }
    validate_diagnostic_settings(settings);
    return persistent(std::move(settings));
  } catch (...) { return {DiagnosticMode::Off}; }
}
void write_diagnostic_settings(const std::filesystem::path& file, const DiagnosticSettings& selected) {
  validate_diagnostic_settings(selected);
  const auto settings = persistent(selected);
  std::istringstream input(read_ini(file)); std::string line, output; bool section = false;
  while (std::getline(input, line)) {
    const auto text = trim(line);
    if (!text.empty() && text[0] == '[') section = text == "[Diagnostics]";
    if (!section) output += line + "\n";
  }
  const std::string mode = settings.mode == DiagnosticMode::Off ? "Off" :
    settings.mode == DiagnosticMode::Debug ? "Debug" : "Basic";
  output += "[Diagnostics]\nMode=" + mode +
    "\nTargetKind=" + (settings.kind == DiagnosticTarget::Apps ? "Apps" : "All") +
    "\nTarget=" + settings.target + "\nCategories=" + std::to_string(settings.categories) +
    "\nMinutes=" + std::to_string(settings.minutes) + "\nWarnings=" + (settings.warnings ? "1" : "0") + "\n";
  if (output.size() > 1024 * 1024) throw Error("SETTINGS_INVALID", "ReaWebAPI.ini exceeds 1 MiB");
  auto temporary = file; temporary += ".diagnostics-" + external_token().substr(0, 16) + ".tmp";
  try {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
#ifndef _WIN32
    std::filesystem::permissions(temporary, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
#endif
    stream << output; stream.close();
    if (!stream) throw Error("SETTINGS_IO", "Cannot save diagnostics settings.");
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
      throw Error("SETTINGS_IO", "Cannot replace ReaWebAPI.ini");
#else
    std::filesystem::rename(temporary, file);
#endif
  } catch (...) { std::error_code ignored; std::filesystem::remove(temporary, ignored); throw; }
}
std::string Diagnostics::filename(const std::string& app) {
  // Existing App IDs are lowercase ASCII. A prefix also avoids Windows device names.
  if (app.empty()) return "runtime.log";
  if (!valid_target(app)) throw Error("INVALID_ARGUMENT", "Invalid diagnostic App ID");
  return "app-" + app + ".log";
}
namespace {
void write_batch(const fs::path& path, const std::string& line) {
  const auto directory = path.parent_path();
  fs::create_directories(directory);
  if (fs::is_symlink(fs::symlink_status(path))) return;
  if (fs::exists(path) && fs::file_size(path) + line.size() > Diagnostics::file_limit) {
    for (int n = 3; n >= 1; --n) {
      auto source = path; if (n > 1) source += "." + std::to_string(n - 1);
      auto destination = path; destination += "." + std::to_string(n);
      if (fs::exists(destination)) fs::remove(destination);
      if (fs::exists(source)) fs::rename(source, destination);
    }
  }
  if (!fs::exists(path)) {
    std::vector<fs::directory_entry> files;
    for (const auto& entry : fs::directory_iterator(directory)) {
      const auto name = entry.path().filename().string();
      const auto suffix = name.find(".log");
      if (!entry.is_symlink() && entry.is_regular_file() &&
          (name.rfind("app-", 0) == 0 || name.rfind("runtime.log", 0) == 0) && suffix != std::string::npos &&
          (name.substr(suffix) == ".log" || name.substr(suffix) == ".log.1" || name.substr(suffix) == ".log.2" || name.substr(suffix) == ".log.3")) files.push_back(entry);
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.last_write_time() < b.last_write_time(); });
    for (size_t i = 0; files.size() - i >= Diagnostics::file_count; ++i) fs::remove(files[i]);
  }
  std::ofstream stream(path, std::ios::binary | std::ios::app);
#ifndef _WIN32
  fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write);
#endif
  stream << line; stream.flush();
}
std::string timestamp(std::chrono::system_clock::time_point wall) {
  const auto seconds = std::chrono::system_clock::to_time_t(wall);
  std::tm utc{};
#ifdef _WIN32
  gmtime_s(&utc, &seconds);
#else
  gmtime_r(&seconds, &utc);
#endif
  std::ostringstream out;
  out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S") << '.' << std::setw(3) << std::setfill('0') <<
    std::chrono::duration_cast<std::chrono::milliseconds>(wall.time_since_epoch()).count() % 1000 << 'Z';
  return out.str();
}
bool identifier(std::string_view value, size_t limit, bool dotted = true) {
  return !value.empty() && value.size() <= limit &&
    value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == std::string_view::npos &&
    (dotted || value.find('.') == std::string_view::npos);
}
// Never accept the entire browser object, arbitrary message text or request payloads.
void browser_metadata(const Json& source, Json& entry) {
  auto flags = [](const Json& value, Json& output, std::initializer_list<const char*> keys) {
    for (const auto* key : keys) {
      auto it = value.find(key);
      if (it != value.end() && (it->is_boolean() || it->is_null())) output[key] = *it;
    }
  };
  if (source.contains("isolation")) {
    const auto& policy = source["isolation"];
    Json result = Json::object();
    flags(policy, result, {"active", "supported"});
    if (policy.contains("documentGeneration") && policy["documentGeneration"].is_number_integer())
      result["documentGeneration"] = policy["documentGeneration"];
    for (auto key : {"requested", "stage", "failureStage", "reason"}) {
      auto it = policy.find(key);
      if (it != policy.end() && (it->is_null() || *it == "required" || *it == "off" ||
          *it == "pending" || *it == "document" || *it == "failed" || *it == "handshake" ||
          *it == "navigation" || *it == "document-policy" || *it == "NOT_TESTED" ||
          *it == "CROSS_ORIGIN_ISOLATION_FAILED" || *it == "CROSS_ORIGIN_ISOLATION_UNSUPPORTED"))
        result[key] = *it;
    }
    entry["isolation"] = std::move(result);
  }
  if (!source.contains("browser")) return;
  const auto& browser = source["browser"];
  Json result = Json::object();
  flags(browser, result, {"secureContext", "crossOriginIsolated", "sharedArrayBuffer", "wasmSharedMemory",
    "worker", "blobWorker", "webgl2"});
  if (browser.contains("workers")) for (auto kind : {"worker", "blobWorker"}) {
    if (!browser["workers"].contains(kind)) continue;
    flags(browser["workers"][kind], result["workers"][kind],
      {"crossOriginIsolated", "sharedArrayBuffer", "wasmSharedMemory", "sharedRoundTrip"});
  }
  if (browser.contains("errors")) for (auto kind : {"worker", "blobWorker", "webgl2"}) {
    if (!browser["errors"].contains(kind)) continue;
    const auto& code = browser["errors"][kind];
    if (code == "DOCUMENT_NOT_READY" || code == "CONTEXT_FAILED" || code == "SHARED_MEMORY_FAILED" ||
        code == "WORKER_LOAD_OR_EXECUTION_FAILED" || code == "WORKER_MESSAGE_FAILED" ||
        code == "WORKER_CREATE_OR_SEND_FAILED" || code == "PROBE_TIMEOUT" ||
        code == "PROBE_RESOURCE_FAILED" || code == "PROBE_RESOURCE_UNAVAILABLE")
      result["errors"][kind] = code;
  }
  entry["browser"] = std::move(result);
}
Json metadata(const Json& fields) {
  Json entry = Json::object();
  if (!fields.is_object()) return entry;
  for (const auto* key : {"generation", "fxIndex", "activation", "durationMs", "count", "revision",
      "pendingCalls", "queuedCalls", "outputPending", "hostMessages", "webMessages", "pagePending", "oldestAgeMs",
      "oldestStarted", "streamPackets", "activeStreams", "timeouts", "queueRejected", "sendFailures", "scriptErrors",
      "promiseErrors", "callbackErrors", "streamErrors", "streamCloses", "scriptLine", "scriptColumn"}) {
    auto it = fields.find(key);
    if (it != fields.end() && it->is_number()) entry[key] = *it;
  }
  for (const auto* key : {"method", "service", "operation", "timeoutMethod", "fxLocation", "fxSessionId"}) {
    auto it = fields.find(key);
    if (it != fields.end() && it->is_string() && identifier(it->get_ref<const std::string&>(), 128)) entry[key] = *it;
  }
  if (fields.contains("fxGuid")) {
    const auto& guid = fields["fxGuid"];
    if (guid.is_array() && guid.size() == 16 && std::all_of(guid.begin(), guid.end(), [](const Json& byte) {
      return byte.is_number_integer() && byte >= 0 && byte <= 255;
    })) entry["fxGuid"] = guid;
  }
  browser_metadata(fields, entry);
  return entry;
}
}

struct Diagnostics::Writer {
  struct Record {
    std::chrono::system_clock::time_point time;
    Level level;
    Scope scope;
    std::string event, app, result;
    int window;
    Json fields;
  };
  static constexpr size_t capacity = 1024, batch_size = 64;
  const fs::path directory;
  const std::string session = external_token().substr(0, 24);
  std::string owner;
  std::mutex mutex;
  std::condition_variable wake, drained;
  std::deque<Record> queue;
  bool stopping = false, exited = true, busy = false;
  uint64_t dropped = 0;
  std::thread thread;

  explicit Writer(const fs::path& path) : directory(path) {
    std::ostringstream id; id << std::this_thread::get_id(); owner = id.str();
  }
  ~Writer() {
    stop();
    if (thread.joinable()) thread.join();
  }
  // Draining outstanding work on Off never waits for the disk on the UI thread.
  void stop() {
    std::lock_guard<std::mutex> lock(mutex);
    stopping = true;
    wake.notify_one();
  }
  void flush() {
    std::unique_lock<std::mutex> lock(mutex);
    drained.wait(lock, [this]{ return queue.empty() && !busy; });
  }
  void push(Record record) {
    std::lock_guard<std::mutex> lock(mutex);
    // Keep the last 128 slots for ERROR and the preceding 128 for WARN.
    const auto limit = capacity - (record.level == Level::Error ? 0 : record.level == Level::Warn ? 128 : 256);
    if (queue.size() >= limit) { ++dropped; return; }
    stopping = false;
    if (exited) {
      if (thread.joinable()) thread.join();
      thread = std::thread([this]{ run(); });
      exited = false;
    }
    queue.push_back(std::move(record));
    if (queue.size() == 1) wake.notify_one();
  }
  void run() {
    std::array<Record, batch_size> batch;
    std::unique_lock<std::mutex> lock(mutex);
    for (;;) {
      wake.wait(lock, [this]{ return stopping || !queue.empty(); });
      if (queue.empty()) break;
      const auto count = std::min(queue.size(), batch.size());
      for (size_t i = 0; i < count; ++i) { batch[i] = std::move(queue.front()); queue.pop_front(); }
      // Report a saturated queue even if no more events arrive before shutdown.
      const auto lost = dropped;
      dropped = 0;
      busy = true;
      lock.unlock();
      try {
        std::map<std::string, std::string> files;
        if (lost) batch.front().fields["queueDropped"] = lost;
        for (size_t i = 0; i < count; ++i) {
          auto& r = batch[i];
          auto& entry = r.fields;
          const char* levels[] = {"ERROR", "WARN", "INFO", "DEBUG"};
          entry.update({{"time", timestamp(r.time)}, {"level", levels[static_cast<int>(r.level)]},
            {"scope", r.scope == Scope::Runtime ? "runtime" : "app"}, {"event", r.event}, {"sessionId", session},
            {"appId", r.app}, {"windowId", r.window}, {"result", r.result}, {"threadId", owner}});
          const auto line = entry.dump(-1, ' ', true, Json::error_handler_t::replace) + '\n';
          if (line.size() > 8192) continue;
          if (r.scope == Scope::Runtime || r.app.empty()) files["runtime.log"] += line;
          if (!r.app.empty()) files[filename(r.app)] += line;
        }
        for (const auto& file : files) {
          try { write_batch(directory / file.first, file.second); } catch (...) {}
        }
      } catch (...) {} // Logging is best-effort, including under memory pressure.
      // Free JSON trees before taking the producer lock or going idle.
      for (size_t i = 0; i < count; ++i) batch[i] = Record{};
      lock.lock();
      busy = false;
      if (queue.empty()) drained.notify_all();
    }
    exited = true;
  }
};
Diagnostics::Diagnostics(const std::filesystem::path& resource) noexcept {
  try {
    directory_ = resource / "ReaWebAPI" / "Diagnostics";
    settings_ = read_diagnostic_settings(resource / "ReaWebAPI.ini");
  } catch (...) { directory_.clear(); }
}
Diagnostics::~Diagnostics() = default;
void Diagnostics::flush() noexcept {
  if (std::this_thread::get_id() == owner_ && writer_) writer_->flush();
}
void Diagnostics::configure(const DiagnosticSettings& settings) noexcept {
  if (std::this_thread::get_id() != owner_) return;
  try {
    validate_diagnostic_settings(settings);
    settings_ = settings;
    rates_.clear();
    if (settings_.mode == DiagnosticMode::Off && writer_) writer_->stop();
  } catch (...) {}
}
bool Diagnostics::enabled(Level level, Scope, const std::string& app, int window, uint64_t fx,
    DiagnosticCategory category) const noexcept {
  if (std::this_thread::get_id() != owner_ || settings_.mode == DiagnosticMode::Off || directory_.empty()) return false;
  if (settings_.mode == DiagnosticMode::Basic) return level == Level::Error || (level == Level::Warn && settings_.warnings);
  return (settings_.categories & static_cast<unsigned>(category)) && settings_.matches(app, window, fx);
}
void Diagnostics::event(Level level, Scope scope, const char* event_name, const std::string& app, int window,
    const char* result, const Json& fields, uint64_t fx, DiagnosticCategory category) noexcept {
  if (!enabled(level, scope, app, window, fx, category)) return;
  try {
    if ((!app.empty() && !valid_target(app)) || !identifier(event_name, 128)) return;
    const auto key = app + ":" + std::to_string(window) + ":" + event_name + ":" + std::to_string(int(level));
    if (rates_.size() >= 1024 && !rates_.count(key)) rates_.clear();
    auto& rate = rates_[key]; const auto now = Clock::now();
    if (now - rate.start >= std::chrono::seconds(1)) { rate.start = now; rate.count = 0; }
    if (++rate.count > 20) { ++rate.suppressed; return; }
    auto details = metadata(fields);
    if (rate.suppressed) { details["suppressed"] = rate.suppressed; rate.suppressed = 0; }
    if (fx) details["fxInstanceId"] = fx;
    if (!writer_) writer_ = std::make_unique<Writer>(directory_);
    writer_->push({std::chrono::system_clock::now(), level, scope, event_name, app,
      identifier(result, 64, false) ? result : "error", window, std::move(details)});
  } catch (...) {}
}
}
