#include "runtime/runtime.hpp"
#include <algorithm>
#include <string_view>

namespace reaweb {
namespace {
using Category = DiagnosticCategory;
constexpr unsigned bit(Category c) { return static_cast<unsigned>(c); }
Category call_category(std::string_view method, std::string_view service = {}) {
  if (service == "jsfx") return Category::JSFX;
  if (method.find("Video") != method.npos) return Category::Video;
  if (method.find("Stream") != method.npos || method.find("Realtime") != method.npos) return Category::Streams;
  if (method == "ReaWeb_AnalysisOpen" || method.find("Audio") != method.npos || method.find("Loudness") != method.npos ||
      method.find("Peak") != method.npos || method.find("Meter") != method.npos)
    return Category::Audio;
  if (method == "ReaWeb_Log" || method == "ReaWeb_GetLogs") return Category::JavaScript;
  return Category::Native;
}
Category event_category(std::string_view name, const Json& fields) {
  if (name.find("jsfx.") == 0) return Category::JSFX;
  if (name.find("javascript.") == 0) return Category::JavaScript;
  if (name == "api.slow" || name == "runtime.tick.delayed" || name == "bridge.slow" ||
      name == "bridge.request.stalled") return Category::Performance;
  if (name.find("api.") == 0) return call_category(fields.value("method", ""), fields.value("service", ""));
  if (name.find("lua.") == 0) return Category::Native;
  return Category::WebView;
}
}

std::vector<DiagnosticChoice> Runtime::diagnostic_choices() const {
  check_thread();
  std::vector<DiagnosticChoice> choices;
  std::set<std::string> apps;
  std::set<uint64_t> fx;
  for (const auto& item : sessions_) {
    const auto& s = *item.second;
    if (s.closing || !s.window || s.window->closed()) continue;
    const auto& app = s.app->id;
    auto name = s.default_title;
    if (s.jsfx && (name.empty() || name == ".webui")) name = s.entry.parent_path().parent_path().filename().u8string();
    if (name.empty()) name = app;
    if (apps.insert(app).second)
      choices.push_back({DiagnosticTarget::Apps, "App: " + name + " (" + app + ")", app});
    const auto window = std::to_string(s.id);
    if (s.jsfx && fx.insert(s.diagnostic_fx()).second) {
      const auto& binding = *s.jsfx->instance->binding;
      const auto target = binding.target();
      std::string location = target.monitoring ? "Monitoring" : target.take ? "Take" : target.input ? "Input" : "Track";
      if (target.track && !target.monitoring && host_.native_function) {
        using Valid = bool (*)(void*, void*, const char*);
        using TrackName = bool (*)(void*, char*, int);
        auto valid = reinterpret_cast<Valid>(host_.native_function("ValidatePtr2"));
        auto track_name = reinterpret_cast<TrackName>(host_.native_function("GetTrackName"));
        char label[256]{};
        if (valid && track_name && binding.project() == project_ && valid(project_, target.track, "MediaTrack*") &&
            track_name(target.track, label, sizeof label) && label[0]) location += std::string(" ") + label;
      }
      const auto instance = std::to_string(s.diagnostic_fx());
      choices.push_back({DiagnosticTarget::Fx, "JSFX #" + instance + ": " + name + " / " + location +
        " / FX " + std::to_string(binding.last_index()) + (s.jsfx->editor.host ? "" : " (parked)"), instance});
    }
    choices.push_back({DiagnosticTarget::Window, "Window #" + window + ": " +
      (s.title.empty() || s.title == ".webui" ? name : s.title), window});
  }
  return choices;
}

void Runtime::trace_call(const Session& s, const std::string& method, const char* event, const char* result, double duration,
    const std::string& service, const std::string& operation) {
  if (!(s.diagnostic_mask & bit(call_category(method, service)))) return;
  Json fields{{"method", method}};
  if (!service.empty()) { fields["service"] = service; fields["operation"] = operation; }
  if (duration >= 0 && s.diagnostic_performance) fields["durationMs"] = duration;
  trace(s, event, Diagnostics::Level::Debug, result, Diagnostics::Scope::Runtime, fields);
}

void Runtime::trace(const Session& s, const char* event, Diagnostics::Level level, const char* result, Diagnostics::Scope scope, const Json& extra) noexcept {
  const auto& app = s.app->id;
  const auto mode = diagnostic_log_.settings().mode;
  if (mode == DiagnosticMode::Off || (mode == DiagnosticMode::Basic && level > Diagnostics::Level::Warn)) return;
  try {
    const auto category = event_category(event, extra);
    if (!diagnostic_log_.enabled(level, scope, app, s.id, s.diagnostic_fx(), category)) return;
    Json fields = extra.is_object() ? extra : Json::object();
    fields.update({{"generation", s.generation}, {"pendingCalls", s.outstanding}, {"queuedCalls", s.queue.size()},
      {"outputPending", s.output_pending}, {"hostMessages", s.to_host.size()}, {"webMessages", s.web_messages}});
    if (std::string_view(event) == "webview.load.end")
      fields["durationMs"] = std::chrono::duration<double, std::milli>(Clock::now() - s.started).count();
    if (s.jsfx) {
      const auto& ui = *s.jsfx;
      const auto target = ui.instance->binding->target();
      fields.update({{"fxGuid", ui.instance->binding->guid()}, {"fxIndex", ui.instance->binding->last_index()},
        {"fxLocation", target.take ? "take" : target.input ? "input" : "track"},
        {"fxSessionId", ui.instance->session_id}, {"activation", ui.activation}, {"count", ui.count}, {"revision", ui.host_revision}});
    }
    diagnostic_log_.event(level, scope, event, app, s.id, result, fields, s.diagnostic_fx(), category);
  } catch (...) {}
}
void Runtime::configure_counters() {
  const auto& settings = diagnostic_log_.settings();
  const bool active = settings.mode == DiagnosticMode::Debug && (settings.kind == DiagnosticTarget::All ||
    std::any_of(sessions_.begin(), sessions_.end(), [&](const auto& item) {
      const auto& s = *item.second;
      return !s.closing && settings.matches(s.app->id, s.id, s.diagnostic_fx());
    }));
  const auto mask = active ? settings.categories : 0;
  producers_.set_diagnostics((mask & bit(Category::Audio)) != 0);
  if (jsfx_discovery_) jsfx_discovery_->set_diagnostics((mask & bit(Category::Performance)) != 0);
}
void Runtime::configure_diagnostics(const DiagnosticSettings& settings) {
  check_thread();
  validate_diagnostic_settings(settings);
  diagnostic_log_.configure(settings);
  configure_counters();
  diagnostic_until_ = settings.mode == DiagnosticMode::Debug && settings.minutes
    ? Clock::now() + std::chrono::minutes(settings.minutes) : Clock::time_point{};
  diagnostic_tick_at = {}; diagnostic_tick_warning = {};
  for (auto& closed : closed_diagnostics_) closed.second.detail = nullptr;
  for (auto& item : sessions_) {
    auto& s = *item.second;
    s.startup_timing->set_enabled(settings.mode != DiagnosticMode::Off);
    update_diagnostics(s);
    if (!s.diagnostic_mask) s.logs = nullptr;
  }
}
void Runtime::update_diagnostics(Session& s) noexcept {
  try {
    if (!s.ready || s.closing) {
      s.diagnostic_mask = s.diagnostic_retries = 0; s.diagnostic_pending = 0;
      s.diagnostic_enabled = s.diagnostic_performance = s.diagnostic_unresponsive = s.diagnostic_config_pending = false;
      s.diagnostic_errors = true; // Default of the next document before its handshake.
      s.diagnostic_page = s.logs = nullptr;
      return;
    }
    const auto& settings = diagnostic_log_.settings();
    const unsigned mask = settings.mode == DiagnosticMode::Debug && settings.matches(s.app->id, s.id, s.diagnostic_fx())
      ? settings.categories : 0;
    const bool enabled = (mask & (bit(Category::WebView) | bit(Category::JavaScript) | bit(Category::Performance))) != 0;
    const bool performance = (mask & bit(Category::Performance)) != 0;
    const bool errors = settings.mode == DiagnosticMode::Basic || (mask & bit(Category::JavaScript));
    if (s.diagnostic_mask != mask) s.logs = nullptr;
    s.diagnostic_mask = mask;
    if (s.diagnostic_enabled == enabled && s.diagnostic_performance == performance && s.diagnostic_errors == errors) return;
    s.diagnostic_enabled = enabled;
    s.diagnostic_performance = performance;
    s.diagnostic_errors = errors;
    s.diagnostic_config_pending = true;
    s.diagnostic_pending = 0; s.diagnostic_unresponsive = false; s.diagnostic_retries = 0;
    s.diagnostic_page = enabled ? Json::object() : Json(); s.diagnostic_slow_at = {}; s.diagnostic_next = {};
    diagnostic_tick(s, Clock::now());
  } catch (...) {}
}
void Runtime::tick_diagnostics(Clock::time_point now) {
  if (diagnostic_until_ != Clock::time_point{} && now >= diagnostic_until_) {
    auto settings = diagnostic_log_.settings();
    settings.mode = DiagnosticMode::Basic;
    configure_diagnostics(settings);
    return;
  }
  if (diagnostic_tick_at != Clock::time_point{} && now - diagnostic_tick_at >= std::chrono::seconds(2)) {
    for (auto& item : sessions_) {
      auto& s = *item.second;
      if (!s.diagnostic_enabled || s.closing) continue;
      if (s.diagnostic_performance && now >= diagnostic_tick_warning)
        trace(s, "runtime.tick.delayed", Diagnostics::Level::Warn, "HOST_TICK_GAP", Diagnostics::Scope::Runtime,
          {{"durationMs", std::chrono::duration<double, std::milli>(now - diagnostic_tick_at).count()}});
      s.diagnostic_pending = 0; s.diagnostic_unresponsive = false; s.diagnostic_retries = 0;
      s.diagnostic_next = now + std::chrono::seconds(5);
    }
    if (now >= diagnostic_tick_warning) diagnostic_tick_warning = now + std::chrono::seconds(30);
  }
  diagnostic_tick_at = now;
}
void Runtime::diagnostic_tick(Session& s, Clock::time_point now) noexcept {
  try {
    if (s.diagnostic_config_pending) {
      if (now < s.diagnostic_next || !s.ready || s.closing || s.window->closed()) return;
      s.diagnostic_next = now + std::chrono::seconds(5);
      s.window->evaluate("window.__reawebReceive(" + Json{{"document", s.document}, {"diagnosticEnabled", s.diagnostic_enabled},
        {"diagnosticRevision", ++s.diagnostic_sequence},
        {"diagnosticPerformance", s.diagnostic_performance}, {"diagnosticErrors", s.diagnostic_errors}}.dump() + ");");
      s.diagnostic_config_pending = false;
    }
    if (!s.diagnostic_enabled) return;
    if (!s.ready || s.closing || !s.lifecycle_action.empty() || s.window->closed() ||
        !s.window->visible() || (s.jsfx && !s.jsfx->editor.host)) {
      s.diagnostic_pending = 0; s.diagnostic_unresponsive = false; s.diagnostic_retries = 0;
      s.diagnostic_next = now + std::chrono::seconds(5);
      return;
    }
    if (s.diagnostic_pending) {
      if (!s.diagnostic_unresponsive && now - s.diagnostic_probe_at >= std::chrono::seconds(15)) {
        s.diagnostic_unresponsive = true;
        s.diagnostic_next = now + std::chrono::seconds(5);
        trace(s, "bridge.unresponsive", Diagnostics::Level::Warn, "PROBE_TIMEOUT", Diagnostics::Scope::Runtime,
          {{"durationMs", std::chrono::duration<double, std::milli>(now - s.diagnostic_probe_at).count()}});
      }
      // Retire a lost reply without filling the renderer queue on a hard hang.
      // More attempts require fresh page traffic, a matching reply or a visibility reset.
      if (!s.diagnostic_unresponsive || s.diagnostic_retries >= 3 || now < s.diagnostic_next) return;
      ++s.diagnostic_retries;
    }
    if (now < s.diagnostic_next) return;
    s.diagnostic_pending = ++s.diagnostic_sequence;
    s.diagnostic_probe_at = now;
    s.diagnostic_next = now + std::chrono::seconds(s.diagnostic_retries ? (15 << s.diagnostic_retries) : 5);
    s.window->evaluate("window.__reawebReceive(" + Json{{"document", s.document}, {"diagnosticProbe", s.diagnostic_pending},
      {"diagnosticPerformance", s.diagnostic_performance}, {"diagnosticErrors", s.diagnostic_errors}}.dump() + ");");
  } catch (...) {
    s.diagnostic_pending = 0; s.diagnostic_next = now + std::chrono::seconds(5);
    if (s.diagnostic_enabled && now >= s.diagnostic_slow_at) {
      s.diagnostic_slow_at = now + std::chrono::seconds(30);
      trace(s, "bridge.probe.fail", Diagnostics::Level::Warn, "PROBE_SEND_FAILED");
    }
  }
}
void Runtime::diagnostic_receive(Session& s, const std::string& message) noexcept {
  try {
    if (!s.diagnostic_enabled || !s.ready || !s.diagnostic_pending || message.size() > 2048) return;
    const auto data = Json::parse(message.substr(19));
    if (!data.is_object() || data.value("document", Json()) != s.document ||
        data.value("probe", Json()) != s.diagnostic_pending) return;
    Json fields = Json::object();
    for (const auto* key : {"pagePending", "oldestAgeMs", "oldestStarted", "streamPackets", "activeStreams", "timeouts", "queueRejected", "sendFailures",
        "scriptErrors", "promiseErrors", "callbackErrors", "streamErrors", "streamCloses", "scriptLine", "scriptColumn"}) {
      const auto value = data.value(key, Json());
      if (!value.is_number_unsigned() || value.get<double>() > 9007199254740991.0) return;
      fields[key] = value;
    }
    if (data.contains("method") && data["method"].is_string()) fields["method"] = data["method"];
    if (data.contains("timeoutMethod") && data["timeoutMethod"].is_string()) fields["timeoutMethod"] = data["timeoutMethod"];
    fields["durationMs"] = std::chrono::duration<double, std::milli>(Clock::now() - s.diagnostic_probe_at).count();
    s.diagnostic_pending = 0;
    if (s.diagnostic_retries) {
      s.diagnostic_retries = 0;
      s.diagnostic_next = Clock::now() + std::chrono::seconds(5);
    }
    if (!s.diagnostic_unresponsive && fields["durationMs"].get<double>() >= 1000 && Clock::now() >= s.diagnostic_slow_at) {
      s.diagnostic_slow_at = Clock::now() + std::chrono::seconds(30);
      trace(s, "bridge.slow", Diagnostics::Level::Warn, "SLOW_PROBE", Diagnostics::Scope::Runtime, fields);
    }
    if (s.diagnostic_unresponsive) {
      trace(s, "bridge.responsive", Diagnostics::Level::Warn, "recovered", Diagnostics::Scope::Runtime, fields);
      s.diagnostic_unresponsive = false;
    }
    if (fields["pagePending"].get<uint64_t>() && fields["oldestAgeMs"].get<uint64_t>() >= 30000 &&
        (!s.diagnostic_page.value("pagePending", uint64_t(0)) || s.diagnostic_page.value("oldestAgeMs", uint64_t(0)) < 30000))
      trace(s, "bridge.request.stalled", Diagnostics::Level::Warn, "LONG_PENDING", Diagnostics::Scope::Runtime, fields);
    bool changed = false;
    for (const auto* key : {"timeouts", "queueRejected", "sendFailures", "scriptErrors", "promiseErrors", "callbackErrors", "streamErrors", "streamCloses"})
      if (fields[key].get<uint64_t>() > s.diagnostic_page.value(key, uint64_t(0))) changed = true;
    trace(s, changed ? "javascript.health.warning" : "bridge.health", changed ? Diagnostics::Level::Warn : Diagnostics::Level::Debug,
      changed ? "COUNTERS_CHANGED" : "ok", Diagnostics::Scope::Runtime, fields);
    s.diagnostic_page = std::move(fields);
  } catch (...) {}
}
void Runtime::open_diagnostics_folder() {
  check_thread();
  const auto& path = diagnostic_log_.directory();
  if (path.empty()) throw Error("DIAGNOSTICS_IO", "Diagnostics directory is unavailable");
  fs::create_directories(path);
  prepare_platform()->desktop("ReaWeb_RevealPath", Json::array({path.u8string()}), [this](Json result) {
    if (result.contains("error")) log_("Could not open diagnostics log folder");
  });
}

void Runtime::fail(Session& session, const std::string& message, const char* code) {
  trace(session, "runtime.fail", Diagnostics::Level::Error, code);
  if (session.jsfx) {
    release_jsfx(session);
    auto host = session.jsfx->editor.host;
    if (host && host->valid()) jsfx_blocked_[host->parent()] = host;
  }
  session.last_error = message;
  session.failed = true;
  if (!session.closing) session.closing_since = Clock::now();
  session.closing = true;
  if (session.window) session.window->cancel_pending_show();
  clear_messages(session);
  log_(message);
}

bool Runtime::devtools(int id) {
  check_thread();
  if (!is_open(id)) return false;
  sessions_.at(id)->window->devtools();
  return true;
}

Json Runtime::diagnostics(int id) const {
  check_thread();
  auto it = sessions_.find(id);
  if (it == sessions_.end()) {
    auto closed = closed_diagnostics_.find(id);
    if (closed != closed_diagnostics_.end()) {
      const auto& state = closed->second;
      Json result = state.detail.is_object() ? state.detail : Json{
        {"version", REAWEB_VERSION}, {"documentGeneration", state.generation}, {"lastError", state.error},
        {"window", {{"id", id}}}, {"webRuntime", {{"appId", state.app}}},
        {"recentLogs", state.detail.is_array() ? state.detail : Json::array()}};
      result["stage"] = state.failed ? "failed" : "closed";
      result["window"]["visible"] = result["window"]["focused"] = false;
      result["pendingCalls"] = result["queuedCalls"] = 0;
      result["bridgeHealth"].update({{"enabled", false}, {"performance", false}, {"categories", 0},
        {"probePending", false}, {"unresponsive", false}});
      return result;
    }
    throw Error("WINDOW_CLOSED", "Unknown window id");
  }
  const auto& s = *it->second;
  Json result = s.window->diagnostics();
  result["idleWebViews"] = s.app->platform->idle_diagnostics();
  result["startup"] = s.startup_timing->snapshot();
  result["bridgeHealth"] = s.diagnostic_page;
  result["bridgeHealth"]["performance"] = s.diagnostic_performance;
  result["bridgeHealth"]["categories"] = s.diagnostic_mask;
  result["bridgeHealth"]["enabled"] = s.diagnostic_enabled;
  result["bridgeHealth"]["probePending"] = s.diagnostic_pending != 0;
  result["bridgeHealth"]["unresponsive"] = s.diagnostic_unresponsive;
  result["startup"]["windowId"] = s.id;
  result["startup"]["documentGeneration"] = s.generation;
  if (s.jsfx) {
    if (jsfx_discovery_) result["jsfxObserver"] = jsfx_discovery_->diagnostics();
    result["startup"]["sessionId"] = s.jsfx->instance->session_id;
    result["startup"]["activation"] = s.jsfx->activation;
  }
  result["webRuntime"] = web_runtime(s);
  result["system"] = system_diagnostics();
  result["streams"] = streams_.info();
  result["audioCapture"] = producers_.diagnostics();
  result["video"] = video_.diagnostics();
  result["realtime"] = realtime_.diagnostics(id);
  if (s.jsfx) result["jsfx"] = {{"cached", !s.jsfx->editor.host}, {"activation", s.jsfx->activation},
    {"presented", s.jsfx->presented}, {"fxGuid", s.jsfx->instance->binding->guid()}, {"fxIndex", s.jsfx->instance->binding->last_index()},
    {"presentationMs", s.jsfx->presentation_ms}};
  result.update({{"version", REAWEB_VERSION}, {"protocol", 1}, {"window", window_state(s)},
    {"stage", s.closing ? "closing" : s.ready ? "ready" : "loading"}, {"documentGeneration", s.generation},
    {"projectEpoch", project_epoch_}, {"pendingCalls", s.outstanding}, {"queuedCalls", s.queue.size()},
    {"processedCalls", s.processed}, {"lastError", s.last_error}, {"schedulerBudgetMs", 2},
    // Frame channel. framesPushed keeps rising even when the page is idle and
    // Lua is between defers; that is the property this change adds.
    // luaFrameAgeMs reports how stale Lua's own content is.
    {"frames", {{"pushed", s.frames_pushed}, {"intervalMs", frame_interval.count()},
      {"luaWrites", s.lua_frame_writes},
      {"luaFrameAgeMs", s.lua_frame.empty() ? Json() :
        Json(std::chrono::duration<double, std::milli>(Clock::now() - s.lua_frame_at).count())}}},
    {"lifecycleAction", s.lifecycle_action}, {"audioJobs", s.audio.size()}, {"audioSources", s.audio_sources.size()}, {"recentLogs", s.logs.is_array() ? s.logs : Json::array()}});
  return result;
}

void Runtime::remember_closed(const Session& s) {
  // Outside Debug keep only enough data for ReaWeb_GetDiagnostics on a closed ID.
  // Build that JSON lazily, without touching any audio, browser or video subsystem.
  ClosedWindow state{s.failed, s.generation, s.app->id, s.last_error.substr(0, 8192), {}};
  if (s.diagnostic_mask && diagnostic_log_.settings().mode == DiagnosticMode::Debug) state.detail = diagnostics(s.id);
  else if (diagnostic_log_.settings().mode == DiagnosticMode::Basic && !s.logs.empty()) {
    // Preserve one terminal failure (e.g. lifecycle timeout), not the entire log ring.
    const auto& last = s.logs.back();
    if (last["level"] == "warn" || last["level"] == "error") state.detail = Json::array({last});
  }
  if (closed_diagnostics_.size() >= 32) closed_diagnostics_.erase(closed_diagnostics_.begin());
  closed_diagnostics_.emplace(s.id, std::move(state));
}
void Runtime::append_log(Session& session, Json entry) {
  const auto mode = diagnostic_log_.settings().mode;
  if (mode == DiagnosticMode::Off) return;
  try {
    const auto level = entry.value("level", "debug");
    const auto source = entry.value("source", "runtime");
    const auto severity = level == "error" ? Diagnostics::Level::Error : level == "warn" ? Diagnostics::Level::Warn :
      level == "info" ? Diagnostics::Level::Info : Diagnostics::Level::Debug;
    if (mode == DiagnosticMode::Debug) {
      const auto category = source == "javascript" ? Category::JavaScript :
        source == "native" ? call_category(entry.value("method", ""), entry.value("service", "")) : Category::WebView;
      if (!(session.diagnostic_mask & bit(category))) return;
    } else if (severity > Diagnostics::Level::Warn && source != "javascript") return;
    trace(session, source == "javascript" ? "javascript.log" : source == "native" ? "api.fail" : "lifecycle.timeout", severity,
      source == "native" ? entry.value("code", std::string("API_ERROR")).c_str() : source == "runtime" ? "TIMEOUT" : "reported",
      source == "javascript" ? Diagnostics::Scope::App : Diagnostics::Scope::Runtime,
      {{"method", entry.value("method", std::string())}, {"service", entry.value("service", std::string())},
       {"operation", entry.value("operation", std::string())}});
  } catch (...) {}

  entry["windowId"] = session.id;
  entry["appId"] = session.app->id;
  entry["documentGeneration"] = session.generation;
  entry["time"] = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  if (session.logs.size() >= (mode == DiagnosticMode::Debug ? 200u : 16u)) session.logs.erase(session.logs.begin());
  session.logs.push_back(std::move(entry));
}
}
