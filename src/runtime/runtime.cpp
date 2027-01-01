#include "runtime/runtime.hpp"
#include "runtime/fs.hpp"
#include <algorithm>
#include <vector>

namespace reaweb {
namespace {
std::string diagnostic_method(const Json& request) {
  const auto method = request.find("method");
  return method != request.end() && method->is_string() ? method->get<std::string>() : std::string();
}
std::string diagnostic_name(const Json& request, const char* field) {
  const auto found = request.find(field);
  return !request.contains("args") && found != request.end() && found->is_string() ? found->get<std::string>() : std::string();
}
// Bound both serialization work and escaped output size. Stop inspecting large
// arrays/objects as soon as the budget is exhausted; they stay on the worker.
bool small_message(const Json& value, size_t& budget) {
  if (value.is_binary() || value.is_discarded()) return false;
  if (budget < 32) return false;
  budget -= 32;
  if (value.is_string()) {
    const auto size = value.get_ref<const std::string&>().size();
    if (size > budget / 6) return false;
    budget -= size * 6;
  } else if (value.is_structured()) {
    for (const auto& item : value.items()) {
      if (value.is_object()) {
        if (item.key().size() > budget / 6) return false;
        budget -= item.key().size() * 6;
      }
      if (!small_message(item.value(), budget)) return false;
    }
  }
  return true;
}
}
Runtime::Runtime(Host host, fs::path resource, std::function<void(const std::string&)> log, DockApi dock)
  : host_(std::move(host)), services_([this](auto handle, const auto& service, int window, const auto& name, Json data) {
      service_event(handle, service, window, name, std::move(data));
    }), producers_(host_, streams_), video_(host_, streams_, {}, make_video_scheduler(), [this] { video_tick(); }), realtime_(host_, streams_), fx_writer_(host_, TrackControls::Source::fxParameters), dock_(std::move(dock)), resource_(std::move(resource)), log_(std::move(log)), diagnostic_log_(resource_), main_thread_(std::this_thread::get_id()) {
  configure_counters();
  diagnostic_log_.event(Diagnostics::Level::Debug, Diagnostics::Scope::Runtime, "runtime.start.begin");
  project_ = host_.current_project();
  host_generation_ = host_.project_generation ? host_.project_generation() : 0;
  project_epoch_ = 1;
  register_native_monitors(monitors_, host_);
  ReaWeb_ServiceCallbacks builtin{sizeof(ReaWeb_ServiceCallbacks), REAWEB_SERVICE_ABI, this,
    [](void* context, uint64_t handle, uint64_t request, int, const char* method, const char* payload) -> int {
      auto& runtime = *static_cast<Runtime*>(context);
      const std::string operation(method);
      Json result;
      if (operation == "getInfo") result = {{"version", REAWEB_VERSION}, {"serviceABI", REAWEB_SERVICE_ABI}};
      else {
        if (payload && std::string(payload) != "null") return REAWEB_INVALID_ARGUMENT;
        if (operation == "getHostVersion") result = host_version(runtime.host_);
        else if (operation == "getProjectSummary") result = project_summary(runtime.host_);
        else if (operation == "getTransportSnapshot") {
          if (!runtime.host_.event_snapshot) return REAWEB_SERVICE_ERROR;
          result = runtime.host_.event_snapshot("transportchange");
          if (!result.value("available", false)) return REAWEB_SERVICE_ERROR;
        } else return REAWEB_METHOD_NOT_FOUND;
      }
      if (!request) return REAWEB_OK;
      return runtime.services_.complete(handle, request, result.dump().c_str(), REAWEB_OK, nullptr);
    }, nullptr};
  uint64_t handle = 0;
  services_.add("runtime", &builtin, &handle);
  diagnostic_log_.event(Diagnostics::Level::Info, Diagnostics::Scope::Runtime, "runtime.start.end");
}
Runtime::~Runtime() {
  video_.shutdown();
  realtime_.shutdown();
  diagnostic_log_.event(Diagnostics::Level::Debug, Diagnostics::Scope::Runtime, "runtime.stop.begin");
  jsfx_discovery_.reset();
  for (auto& item : sessions_) release_jsfx(*item.second);
  jsfx_blocked_.clear();
  external_.reset();
  services_.shutdown();
  try { finish_undo(); } catch (...) {}
  for (const auto& item : sessions_) {
    release_shortcuts(*item.second);
    streams_.detach_window(item.first);
    producers_.close_window(item.first);
    tasks_.cancel_window(item.first);
    file_writers_.cancel_window(item.first);
    services_.cancel_window(item.first);
    trace(*item.second, "webview.release.begin");
    try { persist(*item.second, true); detach(*item.second); } catch (...) {}
    native_bridge_.clear_handles(*this,*item.second);
    if (item.second->diagnostic_host_connected) trace(*item.second, "lua.channel.end", Diagnostics::Level::Info);
    trace(*item.second, "instance.unbind", Diagnostics::Level::Info);
  }
  sessions_.clear();
  native_bridge_.retry_midi_cleanup();
  jsfx_instances_.clear();
  jsfx_native_.reset();
  apps_.clear();
  jsfx_platform_.reset();
  warmed_platform_.reset();
  diagnostic_log_.event(Diagnostics::Level::Info, Diagnostics::Scope::Runtime, "runtime.stop.end");
}
void Runtime::check_thread() const {
  if (std::this_thread::get_id() != main_thread_)
    throw Error("WRONG_THREAD", "ReaWebAPI must be called from REAPER's main thread");
}
Json Runtime::web_runtime(const Session& session) const {
  Json browser = {{"secureContext", nullptr}, {"crossOriginIsolated", nullptr}, {"sharedArrayBuffer", nullptr},
    {"wasmSharedMemory", nullptr}, {"worker", nullptr}, {"blobWorker", nullptr}, {"webgl2", nullptr}};
  browser.update(session.browser_report);
  const bool required = session.app->resources && session.app->resources->isolation_required();
  const auto active = browser.at("crossOriginIsolated");
  Json supported = active == true ? Json(true) : Json();
#ifdef _WIN32
  supported = true;
#endif
  if (session.isolation_error == "CROSS_ORIGIN_ISOLATION_UNSUPPORTED") supported = false;
  return {{"contract", 1}, {"mode", session.app->mode}, {"appId", session.app->id},
    {"origin", session.app->origin}, {"storageIsolation", "origin"}, {"localResources", bool(session.app->resources)},
    {"crossOriginIsolation", {{"requested", required ? "required" : "off"}, {"supported", supported}, {"active", active},
      {"reason", session.isolation_error.empty() ? (active.is_null() ? Json("NOT_TESTED") : Json()) : Json(session.isolation_error)},
      {"stage", !session.isolation_error.empty() ? "failed" : active.is_null() ? "pending" : "document"},
      {"failureStage", session.isolation_failure_stage.empty() ? Json() : Json(session.isolation_failure_stage)},
      {"documentGeneration", session.generation}}}, {"browser", browser}};
}
void Runtime::browser_report(Session& session, const Json& report) {
  if (!report.is_object()) return;
  for (const auto* key : {"secureContext", "crossOriginIsolated", "sharedArrayBuffer", "wasmSharedMemory", "worker", "blobWorker", "webgl2"}) {
    if (report.contains(key) && (report[key].is_boolean() || report[key].is_null())) session.browser_report[key] = report[key];
  }
  if (report.contains("errors") && report["errors"].is_object()) {
    Json errors = Json::object();
    const std::set<std::string> codes{"DOCUMENT_NOT_READY", "CONTEXT_FAILED", "SHARED_MEMORY_FAILED", "WORKER_LOAD_OR_EXECUTION_FAILED",
      "WORKER_MESSAGE_FAILED", "WORKER_CREATE_OR_SEND_FAILED", "PROBE_TIMEOUT", "PROBE_RESOURCE_FAILED", "PROBE_RESOURCE_UNAVAILABLE"};
    for (const auto* key : {"worker", "blobWorker", "webgl2"})
      if (report["errors"].contains(key) && report["errors"][key].is_string() && codes.count(report["errors"][key].get<std::string>()))
        errors[key] = report["errors"][key];
    session.browser_report["errors"] = std::move(errors);
  }
  if (report.contains("workers") && report["workers"].is_object()) {
    Json workers = Json::object();
    for (const auto* kind : {"worker", "blobWorker"}) if (report["workers"].contains(kind) && report["workers"][kind].is_object()) {
      for (const auto* key : {"crossOriginIsolated", "sharedArrayBuffer", "wasmSharedMemory", "sharedRoundTrip"}) {
        const auto value = report["workers"][kind].value(key, Json());
        if (value.is_boolean() || value.is_null()) workers[kind][key] = value;
      }
    }
    session.browser_report["workers"] = std::move(workers);
  }
}
Json Runtime::host_call(int id, const std::string& method, const Json& args) {
  auto& s = *sessions_.at(id);
  if (method == "ReaWeb_VideoCapabilities") {
    auto result = video_.capabilities();
    const bool native = !s.jsfx && s.window && s.window->video_presenter_available();
    result["nativePresentation"] = {{"available", native}, {"backend", native ? Json(s.window->video_presenter_backend()) : Json(nullptr)}};
    return result;
  }
  if (method == "ReaWeb_VideoSourceInfo") return video_.source_info();
  if (method == "ReaWeb_VideoState") return video_.state();
  if (method == "ReaWeb_VideoDiagnostics") return video_.diagnostics();
  if (method == "ReaWeb_VideoOpen") return video_.open(args[0], id);
  if (method == "ReaWeb_VideoSurfaceOpen") {
    if (s.jsfx || !s.window || !s.window->video_presenter_available())
      throw Error("VIDEO_PRESENTATION_UNAVAILABLE", "Native video presentation is unavailable in this window");
    if (!s.window->visible()) throw Error("VIDEO_PAGE_HIDDEN", "Show the window before opening project video");
    bool created = false;
    // Both Metal and D3D11 consume even-sized planes directly. Only the
    // Windows backend can advertise the DirectDraw display override.
    const auto name = video_.open(args[0], id, &created, true);
    try {
      return streams_.attach_video_presenter(name, id, s.generation, s.app->origin,
        [&s](const Json& descriptor) { return s.window->video_presenter(descriptor); });
    } catch (...) {
      if (created) video_.discard_unattached(name);
      throw;
    }
  }
  if (method == "ReaWeb_VideoSurfaceLayout" || method == "ReaWeb_VideoSurfaceDiagnostics" || method == "ReaWeb_VideoSurfaceClose") {
    if (!args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected a video surface token");
    const auto token = args[0].get<std::string>();
    auto presenter = streams_.video_presenter(token, id, s.generation);
    if (method == "ReaWeb_VideoSurfaceClose") {
      if (presenter) streams_.detach(token, id);
      return true;
    }
    if (method == "ReaWeb_VideoSurfaceDiagnostics") return streams_.video_presenter_diagnostics(token, id, s.generation);
    if (!presenter || presenter->closed()) throw Error("STREAM_CLOSED", "Video surface is closed");
    validate_video_surface_layout(args[1]);
    presenter->layout(args[1]);
    return true;
  }
  if (method == "ReaWeb_GetFxRef") return fx_writer_.getFxRef(args[0], project_epoch_);
  if (method == "ReaWeb_SetFxParameter") return fx_writer_.setFxParameter(args[0], args[1], args[2], project_epoch_);
  if (method == "ReaWeb_RealtimeCapabilities") return realtime_.capabilities();
  if (method == "ReaWeb_RealtimeDiagnostics") return realtime_.diagnostics(id);
  if (method == "ReaWeb_RealtimeSubscribe") {
    if (!args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected realtime source name");
    return realtime_.subscribe(args[0].get<std::string>(), args[1], id);
  }
  if (method == "ReaWeb_RealtimeUnsubscribe") {
    if (!args[0].is_number_integer() || args[0].get<double>() < 1 || args[0].get<double>() > 9007199254740991.0)
      throw Error("INVALID_ARGUMENT", "Expected realtime subscription id");
    realtime_.unsubscribe(args[0].get<uint64_t>(), id); return true;
  }
  if (method == "ReaWeb_AnalysisOpen") {
    if (!args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected analysis stream kind");
    return producers_.audio(args[0].get<std::string>(), args[1], id);
  }
  if (method == "ReaWeb_MeterReset") {
    if (!args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected a built-in meter stream name");
    producers_.reset_meter(args[0].get<std::string>(), id); return true;
  }
  if (method == "ReaWeb_MIDIOpen") {
    if (!args[0].is_number_integer() || args[0].get<double>() < -1 || args[0].get<double>() > 65535) throw Error("INVALID_ARGUMENT", "Expected MIDI device index");
    return producers_.midi(args[0].get<int>(), id);
  }
  if (method == "ReaWeb_GetDevices") return producers_.devices();
  if (method == "ReaWeb_StreamOpen") {
    if (!args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected a stream name");
    auto descriptor = streams_.attach(args[0].get<std::string>(), id, s.generation, s.app->origin,
      [&s](const std::string& token, uint32_t bytes) { return s.jsfx ? std::shared_ptr<VideoMemory>{} : s.window->video_memory(token, bytes); });
    producers_.attached(args[0].get<std::string>());
    return descriptor;
  }
  if (method == "ReaWeb_StreamDetach") {
    if (!args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected a consumer token");
    streams_.detach(args[0].get<std::string>(), id); return true;
  }
  if (method == "ReaWeb_StreamDiagnostics") return streams_.info();
  if (method == "ReaWeb_WatchBegin") {
    if (!args[0].is_string() || !args[1].is_object() || !args[1].value("recursive", Json(false)).is_boolean())
      throw Error("INVALID_ARGUMENT", "Expected a path and watch options");
    const auto path = args[0].get<std::string>();
    if (path.empty() || path.size() > 32768 || path.find('\0') != std::string::npos) throw Error("INVALID_PATH", "Invalid watch path");
    return tasks_.watch(fs::absolute(s.entry.parent_path() / fs::u8path(path)).lexically_normal(), args[1].value("recursive", false), id);
  }
  if (method == "ReaWeb_WatchEnd" || method == "ReaWeb_TimerStop") {
    if (!args[0].is_number_unsigned()) throw Error("INVALID_ARGUMENT", "Expected a native task id");
    if (method == "ReaWeb_WatchEnd") tasks_.unwatch(args[0].get<uint64_t>(), id); else tasks_.cancel(args[0].get<uint64_t>(), id);
    return true;
  }
  if (method == "ReaWeb_TimerStart") {
    if (!args[0].is_object()) throw Error("INVALID_ARGUMENT", "Expected timer options");
    for (const auto& option : args[0].items()) if (option.key() != "delay" && option.key() != "interval")
      throw Error("INVALID_ARGUMENT", "Unknown timer option");
    const auto delay = args[0].value("delay", Json(0)), interval = args[0].value("interval", Json(0));
    for (const auto& value : {delay, interval}) if (!value.is_number_integer() || value.get<double>() < 0 || value.get<double>() > 86400000)
      throw Error("INVALID_ARGUMENT", "Timer delay/interval must be 0..86400000 milliseconds");
    uint64_t timer = 0;
    const auto status = tasks_.timer(delay.get<uint32_t>(), interval.get<uint32_t>(), 0, nullptr, nullptr, &timer, id);
    if (status) throw Error(ServiceRegistry::code(status), "Cannot create native timer");
    return timer;
  }
  if (method == "ReaWeb_HostSend") {
    if (!args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected a host message string");
    enqueue_message(s, args[0].get_ref<const std::string&>(), false);
    return true;
  }
  if (method == "ReaWeb_GetAppInfo") return s.app->info;
  if (method == "ReaWeb_GetPlatform") return runtime_platform();
  if (method == "ReaWeb_GetArchitecture") return runtime_architecture();
  if (method == "ReaWeb_GetBounds") {
    auto bounds = s.window->bounds();
    if (!bounds.is_object()) throw Error("HOST_UNAVAILABLE", "Window geometry unavailable");
    bounds["mode"] = is_docked(id) ? "docked" : "floating"; bounds["units"] = "native";
    return bounds;
  }
  if (method == "ReaWeb_SetBounds") {
    if (s.jsfx) throw Error("WINDOW_HOSTED", "REAPER controls the JSFX editor bounds");
    if (is_docked(id)) throw Error("WINDOW_DOCKED", "REAPER controls Docker geometry; undock before setting bounds");
    if (!args[0].is_object() || args[0].empty()) throw Error("INVALID_ARGUMENT", "Expected window bounds");
    auto bounds = s.window->bounds();
    if (!bounds.is_object()) throw Error("HOST_UNAVAILABLE", "Window geometry unavailable");
    for (const auto& field : args[0].items()) {
      const bool size = field.key() == "width" || field.key() == "height";
      if ((!size && field.key() != "x" && field.key() != "y") || !field.value().is_number_integer() ||
          field.value().get<double>() < (size ? 100 : -1000000) || field.value().get<double>() > (size ? 16384 : 1000000))
        throw Error("INVALID_ARGUMENT", "Invalid window bounds: dimensions 100..16384; coordinates -1000000..1000000");
      bounds[field.key()] = field.value();
    }
    bounds["maximized"] = false;
    const bool visible = s.window->visibility_requested();
    s.window->restore_placement(bounds);
    if (!visible) s.window->set_visible(false);
    return host_call(id, "ReaWeb_GetBounds", Json::array());
  }
  if (method == "ReaWeb_SetVisible") {
    if (!args[0].is_boolean()) throw Error("INVALID_ARGUMENT", "Expected visibility boolean");
    if (args[0].get<bool>()) show(id);
    else s.window->set_visible(false);
    return window_state(s);
  }
  if (method == "ReaWeb_GetTheme") return theme_colors(host_);
  if (method == "ReaWeb_GetLogs") return s.logs.is_array() ? s.logs : Json::array();
  if (method == "ReaWeb_Log") {
    const auto& entry = args[0];
    if (!entry.is_object() || !entry.contains("message") || !entry["message"].is_string() ||
        !entry.contains("level") || !entry["level"].is_string()) throw Error("INVALID_ARGUMENT", "Expected a log level and message");
    const auto level = entry["level"].get<std::string>(), message = entry["message"].get<std::string>();
    if ((level != "debug" && level != "info" && level != "warn" && level != "error") || message.size() > 16384)
      throw Error("INVALID_ARGUMENT", "Invalid log level or message larger than 16 KiB");
    if (diagnostic_log_.settings().mode != DiagnosticMode::Off) append_log(s, {{"level", level}, {"source", "javascript"}, {"message", message}});
    const auto line = "[App " + std::to_string(id) + "] [" + level + "] " + message;
    auto console = host_.native_function ? reinterpret_cast<void (*)(const char*)>(host_.native_function("ShowConsoleMsg")) : nullptr;
    // Developer output is not a host failure and must not overwrite the Lua
    // ReaWeb_GetLastError value used to diagnose failed extension operations.
    if (console) console(("[ReaWebAPI] " + line + "\n").c_str());
    else log_(line);
    return true;
  }
  if (method == "ReaWeb_LifecycleSubscribe") {
    if (!args[0].is_boolean()) throw Error("INVALID_ARGUMENT", "Expected a lifecycle subscription boolean");
    s.lifecycle_enabled = args[0].get<bool>(); return true;
  }
  if (method == "ReaWeb_LifecycleComplete") {
    if (!args[0].is_string() || s.lifecycle_token.empty() || args[0] != s.lifecycle_token)
      throw Error("LIFECYCLE_STALE", "Cleanup token no longer active");
    complete_lifecycle(s); return true;
  }
  if (method == "ReaWeb_Reload") {
    if (!lifecycle(s, "reload")) { s.allow_reload = true; s.window->reload(); }
    return true;
  }
  if (method == "ReaWeb_GetDiagnostics") return diagnostics(id);
  if (method == "ReaWeb_GetWindowState") return window_state(s);
  if (method == "ReaWeb_SetMouseMode") return set_mouse_mode(id, args[0]);
  if (method == "ReaWeb_SetMouseRegions") return set_mouse_regions(id, args[0]);
  if (method == "ReaWeb_SetFrameless") {
    if (!args[0].is_boolean()) throw Error("INVALID_ARGUMENT", "Expected a frameless boolean");
    if (s.jsfx) throw Error("WINDOW_HOSTED", "REAPER controls the JSFX editor frame");
    const auto value = args[0].get<bool>();
    s.window->set_frameless(value); s.frameless = value;
    return window_state(s);
  }
  if (method == "ReaWeb_SetCornerRadius") {
    if (!args[0].is_number() || !std::isfinite(args[0].get<double>()) || args[0].get<double>() < 0 || args[0].get<double>() > 64)
      throw Error("INVALID_ARGUMENT", "Corner radius must be a finite number from 0 to 64");
    if (s.jsfx) throw Error("WINDOW_HOSTED", "REAPER controls the JSFX editor frame");
    const auto value = args[0].get<double>();
    s.window->set_corner_radius(value); s.corner_radius = value;
    return window_state(s);
  }
  if (method == "ReaWeb_Focus") return focus(id);
  if (method == "ReaWeb_SetIconVisible") {
    if (!args[0].is_boolean()) throw Error("INVALID_ARGUMENT", "Expected an icon visibility boolean");
    const auto visible = args[0].get<bool>();
    s.window->set_icon_visible(visible);
    s.icon_visible = visible;
    return true;
  }
  if (method == "ReaWeb_SetTitle") {
    if (!args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected a window title");
    auto title = args[0].get<std::string>();
    if (title.empty() || title.size() > 256 || title.find('\0') != std::string::npos)
      throw Error("INVALID_ARGUMENT", "Title must contain 1 to 256 UTF-8 bytes without NUL");
    set_title(s, title); s.title_explicit = true;
    return true;
  }
  if (method == "ReaWeb_SetDawKeyboard") {
    if (!args[0].is_boolean()) throw Error("INVALID_ARGUMENT", "Expected a boolean");
    const bool enabled = args[0].get<bool>();
    if (enabled && !dock_.daw_space) throw Error("HOST_UNAVAILABLE", "REAPER shortcut routing is unavailable");
    if (!enabled) release_daw_space(s);
    s.daw_keyboard = enabled;
    s.window->evaluate(std::string("window.__reawebSetDawKeyboard?.(") + (enabled ? "true" : "false") + ");");
    return enabled;
  }
  if (method == "ReaWeb_SetShortcutRouting") {
    if (!args[0].is_boolean()) throw Error("INVALID_ARGUMENT", "Expected a boolean");
    return set_shortcut_routing(id, args[0].get<bool>());
  }
  if (method == "ReaWeb_SetKeyboardCapture") {
    if (!args[0].is_boolean()) throw Error("INVALID_ARGUMENT", "Expected a boolean");
    s.capture_keyboard = args[0].get<bool>();
    return s.capture_keyboard;
  }
  if (method == "ReaWeb_OpenDev") return open_dev(args[0].get<std::string>(), s.entry.parent_path());
  if (method == "ReaWeb_OpenEx") return open_child(s, args[0].get<std::string>(), args[1]);
  if (method == "ReaWeb_BeginUndo" || method == "ReaWeb_EndUndo") return transaction_call(id, method, args);
  if (is_file_method(method) || FileWriters::handles(method) || method == "ReaWeb_SetIcon" || method == "ReaWeb_ClipboardReadText" ||
      method == "ReaWeb_ClipboardWriteText" || method == "ReaWeb_OpenExternal")
    throw Error("INVALID_REQUEST", "This host operation requires asynchronous dispatch");
  if (!args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected an event name");
  const auto& requested = args[0].get_ref<const std::string&>();
  if (std::find(runtime_events().begin(), runtime_events().end(), requested) == runtime_events().end())
    throw Error("UNKNOWN_EVENT", "Unknown host event");
  const auto& name = runtime_event_source(requested);
  if (method == "ReaWeb_Unsubscribe") {
    if (name == "native-drop") s.window->set_drop_enabled(false);
    s.subscriptions.erase(requested); s.events.erase(requested); return true;
  }
  if (name == "native-drop") s.window->set_drop_enabled(true);
  s.subscriptions.insert(requested);
  if (monitors_.contains(name)) return monitors_.snapshot(name);
  next_observation_ = Clock::now();
  if (name == "windowstatechange") return window_state(s);
  if (name == "projectchange") return project_event_;
  if (name == "itemselectionchange") return item_event_;
  if (name == "takeselectionchange") return take_event_;
  if (name == "transportchange") return transport_event_;
  if (name == "fxchange") return fx_event_;
  if (name == "selectionchange" || name == "track-selected") return selection_event_;
  if (name == "theme-changed") return theme_colors(host_);
  if (extra_events_.count(name)) return extra_events_.at(name);
  return nullptr;
}
// File decoders are scoped to this document. Their requests never contend
// with peak-building jobs and never run on the JSFX or device audio thread.
void Runtime::advance_source(Session& session, Session::FileSource& source) {
  Json response;
  auto& work = *source.request;
  try {
    auto value = source.job->read_step();
    if (!value) return;
    response = {{"id", work.data["id"]}, {"document", work.data["document"]}};
    response["result"] = std::move(*value);
  } catch (const Error& e) {
    response = error_response(work.data, e.code, e.what());
  } catch (const std::exception& e) {
    response = error_response(work.data, "AUDIO_ERROR", e.what());
  }
  source.job->cancel_read();
  auto done = std::move(work);
  source.request.reset();
  reply(session, std::move(done), std::move(response));
}

void Runtime::audio_source_call(Session& session, const Work& request) {
  const auto& args = request.data.at("args");
  auto result = [&](Json value) {
    reply(session, request, {{"id", request.data["id"]}, {"document", request.data["document"]}, {"result", std::move(value)}});
  };
  if (!args.is_array() || args.size() < 2 || !args[0].is_string())
    throw Error("INVALID_ARGUMENT", "Expected audio source operation");
  if (args[0] == "open" && args.size() == 2) {
    size_t total = 0;
    for (const auto& pair : sessions_) total += pair.second->audio_sources.size();
    if (session.audio_sources.size() >= 4 || total >= 16)
      throw Error("AUDIO_SOURCE_LIMIT", "Close an audio source before opening another");
    auto job = std::make_unique<AudioJob>(host_, session.entry.parent_path(), Json::array({args[1]}), false);
    auto info = job->step().value();
    const auto id = ++audio_source_sequence_;
    info["id"] = id;
    session.audio_sources[id].job = std::move(job);
    result(std::move(info));
    return;
  }
  auto identifier = [](const Json& v) {
    if (!v.is_number_integer() || v.get<double>() <= 0 || v.get<double>() > 9007199254740991.0)
      throw Error("INVALID_ARGUMENT", "Invalid audio source identifier");
    return v.get<uint64_t>();
  };
  auto it = session.audio_sources.find(identifier(args[1]));
  const bool close = args[0] == "close" && args.size() == 2;
  const bool cancel = args[0] == "cancel" && args.size() == 3;
  if (it == session.audio_sources.end()) {
    if (close || cancel) { result(false); return; }
    throw Error("AUDIO_CLOSED", "The audio source is no longer open");
  }
  auto& source = it->second;
  if (close || cancel) {
    const bool remove = source.request && (close || source.ticket == identifier(args[2]));
    std::optional<Work> work;
    if (remove) {
      source.job->cancel_read();
      work = std::move(source.request);
      source.request.reset();
    }
    if (close) session.audio_sources.erase(it);
    if (work) {
      auto error = error_response(work->data, "AUDIO_ABORTED", "Audio read cancelled");
      reply(session, std::move(*work), std::move(error));
    }
    result(close || remove);
    return;
  }
  if (args[0] != "read" || args.size() != 4)
    throw Error("INVALID_ARGUMENT", "Unknown audio source operation or argument count");
  if (source.request) throw Error("AUDIO_BUSY", "Another read is active on this source");
  source.ticket = identifier(args[2]);
  source.job->begin_read(args[3]);
  source.request = request;
  advance_source(session, source);
}

bool Runtime::start_async(Session& session, const Work& request) {
  const auto method = request.data.at("method").get<std::string>();
  const auto& args = request.data.at("args");
  if (service_call(session, request)) return true;
  if (method == "ReaWeb_DocumentTitle") {
    if (args.size() != 1 || !args[0].is_string())
      throw Error("INVALID_ARGUMENT", "Expected a document title");
    auto title = args[0].get<std::string>();
    if (title.find('\0') != std::string::npos)
      throw Error("INVALID_ARGUMENT", "Document title must not contain NUL");
    if (title.size() > 256) {
      size_t end = 256;
      while ((static_cast<unsigned char>(title[end]) & 0xc0) == 0x80) --end;
      title.resize(end);
    }
    if (!session.title_explicit) set_title(session, title.empty() ? session.default_title : title);
    reply(session, request, {{"id", request.data.at("id")}, {"document", request.data.at("document")},
      {"result", !session.title_explicit}});
    return true;
  }
  if (method == "ReaWeb_Favicon") {
    if (args.size() != 1 || !args[0].is_object() || !args[0].contains("revision") ||
        !args[0]["revision"].is_number_integer() || args[0]["revision"].get<double>() < 1 ||
        args[0]["revision"].get<double>() > 9007199254740991.0)
      throw Error("INVALID_ARGUMENT", "Expected a favicon revision");
    const auto& value = args[0];
    const auto revision = value["revision"].get<uint64_t>();
    const auto finish = [&](bool applied) {
      reply(session, request, {{"id", request.data.at("id")}, {"document", request.data.at("document")}, {"result", applied}});
    };
    if (session.icon_explicit || revision < session.favicon_revision) { finish(false); return true; }
    if (!value.contains("icon")) {
      if (revision == session.favicon_revision) { finish(false); return true; }
      session.favicon_revision = revision;
      ++session.icon_sequence; session.icon_pending = false;
      finish(true); return true;
    }
    if (revision != session.favicon_revision) { finish(false); return true; }
    if (value["icon"].is_null()) {
      ++session.icon_sequence; session.icon_pending = false;
      if (session.icon_source) session.window->clear_icon();
      session.icon_source.reset(); session.icon_sizes.clear(); session.icon_bitmaps.clear();
      session.icon_initialized = true; session.icon_explicit_source = false;
      session.icon_target = session.window->icon_target(); session.icon_dirty = false;
      finish(true); return true;
    }
    Work icon = request; icon.kind = Work::Icon; icon.text.clear(); icon.icon_from_page = true;
    icon.icon_sizes = session.window->icon_sizes(); icon.icon_sequence = session.icon_sequence + 1;
    if (!worker_.submit(std::move(icon))) throw Error("QUEUE_LIMIT", "Icon queue is full");
    ++session.icon_sequence; session.icon_pending = true;
    return true;
  }
  if (method == "ReaWeb_SetIcon") {
    if (args.size() != 1 || !args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected one PNG, ICO or SVG path");
    Work icon = request; icon.kind = Work::Icon; icon.text.clear();
    icon.path = fs::u8path(session.app->info.at("rootPath").get<std::string>());
    icon.icon_sizes = session.window->icon_sizes(); icon.icon_sequence = session.icon_sequence + 1;
    if (!worker_.submit(std::move(icon))) throw Error("QUEUE_LIMIT", "Icon queue is full");
    ++session.icon_sequence; session.icon_pending = true; session.icon_explicit = true;
    return true;
  }
  if (method == "ReaWeb_AudioSource") {
    if (!session.app->resources) throw Error("HOST_UNAVAILABLE", "File decoders require a local App document");
    if (session.diagnostic_mask) trace_call(session, method, "api.call.begin", "pending");
    audio_source_call(session, request);
    return true;
  }
  if (method == "ReaWeb_AudioFileInfo" || method == "ReaWeb_AudioWaveform") {
    if (session.diagnostic_mask) trace_call(session, method, "api.call.begin", "pending");
    size_t pending = 0; for (const auto& item : sessions_) pending += item.second->audio.size();
    if (pending >= 8) throw Error("QUEUE_LIMIT", "At most eight audio jobs may be pending");
    session.audio.push_back({request, std::make_unique<AudioJob>(host_, session.entry.parent_path(), args, method == "ReaWeb_AudioWaveform")});
    return true;
  }
  if (FileWriters::handles(method)) {
    Work file = request; file.path = session.entry.parent_path(); file.counted_output = true;
    file_writers_.submit(std::move(file)); ++session.output_pending;
    return true;
  }
  if (is_file_method(method)) {
    Work file = request; file.kind = Work::File; file.path = session.entry.parent_path(); file.text.clear(); file.counted_output = true;
    if (!worker_.submit(std::move(file))) throw Error("QUEUE_LIMIT", "File operation queue is full");
    ++session.output_pending;
    return true;
  }
  const bool media = method == "ReaWeb_OpenMedia" || method == "ReaWeb_CloseMedia";
  const bool drag = method == "ReaWeb_DragFiles" || method == "ReaWeb_DragText";
  const bool binary_clipboard = method == "ReaWeb_ClipboardReadBinary" || method == "ReaWeb_ClipboardWriteBinary";
  const bool refresh_rate = method == "ReaWeb_GetMaxRefreshRate";
  if (!media && !drag && !binary_clipboard && !refresh_rate && method != "ReaWeb_GetDisplays" && method != "ReaWeb_RevealPath" && method != "ReaWeb_ClipboardReadText" && method != "ReaWeb_ClipboardWriteText" && method != "ReaWeb_OpenExternal") return false;
  std::weak_ptr<Session> weak = sessions_.at(session.id);
  auto complete = [this, weak, request](Json result) mutable {
    auto s = weak.lock();
    if (!s || s->closing || s->generation != request.generation || s->window->closed()) return;
    Json response{{"id", request.data.at("id")}, {"document", request.data.at("document")}};
    response.update(result);
    reply(*s, std::move(request), std::move(response));
  };
  if (refresh_rate) {
    if (!args.empty()) throw Error("INVALID_ARGUMENT", "GetMaxRefreshRate takes no arguments");
    session.window->max_refresh_rate(std::move(complete)); return true;
  }
  if (media) {
    if (args.size() != 1 || !args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected one media path or URL");
    if (!session.app->resources) throw Error("HOST_UNAVAILABLE", "Media URLs require a local App document");
    auto input = args;
    if (method == "ReaWeb_OpenMedia") input[0] = existing_local_path(session.entry.parent_path(), args[0]).u8string();
    session.window->media(method, input, std::move(complete)); return true;
  }
  if (drag) {
    if (drag_owner_) throw Error("DRAG_BUSY", "A native drag is already active");
    auto payload = drag_payload(session.entry.parent_path(), method, args);
    drag_owner_ = session.id;
    try {
      session.window->start_drag(payload, [this, owner = session.id, complete = std::move(complete)](Json value) mutable {
        if (drag_owner_ == owner) drag_owner_ = 0;
        complete(std::move(value));
      });
    } catch (...) { drag_owner_ = 0; throw; }
    return true;
  }
  if (method == "ReaWeb_RevealPath") {
    if (args.size() != 1) throw Error("INVALID_ARGUMENT", "Expected one local path");
    auto path = existing_local_path(session.entry.parent_path(), args[0]);
    session.app->platform->desktop(method, Json::array({path.u8string()}), std::move(complete));
    return true;
  }
  if (method == "ReaWeb_GetDisplays") {
    if (!args.empty()) throw Error("INVALID_ARGUMENT", "GetDisplays takes no arguments");
    session.app->platform->desktop(method, args, std::move(complete)); return true;
  }
  if (binary_clipboard) {
    if (args.size() != (method == "ReaWeb_ClipboardReadBinary" ? 1u : 2u) || !args[0].is_string())
      throw Error("INVALID_ARGUMENT", "Expected a binary clipboard format and optional bytes");
    const auto format = args[0].get<std::string>();
    if (format.empty() || format.size() > 128 || format.find('/') == std::string::npos ||
        format.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/._+-") != std::string::npos)
      throw Error("INVALID_ARGUMENT", "Expected a MIME-style binary clipboard format");
    if (args.size() == 2) (void)decode_binary(args[1]);
    session.app->platform->desktop(method, args, std::move(complete)); return true;
  }
  {
    if (method == "ReaWeb_ClipboardReadText") {
      if (!args.empty()) throw Error("INVALID_ARGUMENT", "ClipboardReadText takes no arguments");
    } else {
      if (args.size() != 1 || !args[0].is_string()) throw Error("INVALID_ARGUMENT", "Expected one text argument");
      const auto text = args[0].get<std::string>();
      if (text.size() > value_limit || text.find('\0') != std::string::npos) throw Error("INVALID_ARGUMENT", "Text contains NUL or exceeds 16 MiB");
      if (method == "ReaWeb_OpenExternal") validate_external_url(text);
    }
    session.app->platform->desktop(method, args, std::move(complete));
  }
  return true;
}
bool Runtime::deliver_inline(Session& session, const Work& work, const Json& response) {
  // Replaceable frames have their own receive sequence. Reliable output keeps
  // its FIFO order, even when a newer frame bypasses queued worker output.
  if ((session.output_pending && response.value("event", "") != "frame") ||
      work.generation != session.generation || session.window->closed()) return false;
  size_t budget = 16 * 1024;
  if (!small_message(response, budget)) return false;
  try {
    session.window->evaluate("window.__reawebReceive(" + response.dump(-1, ' ', true, Json::error_handler_t::replace) + ");");
    if (work.reply && session.outstanding) --session.outstanding;
  } catch (const std::exception& error) { fail(session, error.what()); }
  return true;
}
void Runtime::reply(Session& session, Work work, Json response) {
  const auto now = session.diagnostic_performance ? Clock::now() : Clock::time_point{};
  if (session.diagnostic_mask) {
    const auto method = diagnostic_method(work.data);
    const auto service = diagnostic_name(work.data, "diagnosticService");
    if (method == "ReaWeb_AudioFileInfo" || method == "ReaWeb_AudioWaveform" || method == "ReaWeb_AudioSource" || !service.empty()) {
      const bool failed = response.contains("error") || (service == "jsfx" && response.contains("result") &&
        response["result"].contains("ok") && response["result"]["ok"] == false);
      trace_call(session, method, "api.call.end", failed ? "error" : "ok",
        session.diagnostic_performance ? std::chrono::duration<double, std::milli>(now - work.received).count() : -1,
        service, diagnostic_name(work.data, "diagnosticOperation"));
    }
  }
  if (session.diagnostic_performance && now - work.received >= std::chrono::milliseconds(500) && now >= session.diagnostic_slow_at) {
    session.diagnostic_slow_at = now + std::chrono::seconds(30);
    trace(session, "api.slow", Diagnostics::Level::Warn, "SLOW_COMPLETION", Diagnostics::Scope::Runtime,
      {{"method", diagnostic_method(work.data)},
       {"service", diagnostic_name(work.data, "diagnosticService")},
       {"operation", diagnostic_name(work.data, "diagnosticOperation")},
       {"durationMs", std::chrono::duration<double, std::milli>(now - work.received).count()}});
  }
  if (response.contains("error")) {
    session.last_error = response["error"].value("message", "Native error");
    if (diagnostic_log_.settings().mode != DiagnosticMode::Off) append_log(session, {{"level", "error"}, {"source", "native"}, {"message", session.last_error.substr(0, 8192)},
      {"code", response["error"].value("code", "NATIVE_ERROR")}, {"method", diagnostic_method(work.data)},
      {"service", diagnostic_name(work.data, "diagnosticService")}, {"operation", diagnostic_name(work.data, "diagnosticOperation")},
      {"requestId", response.value("id", Json())}});
  }
  if (deliver_inline(session, work, response)) return;
  work.kind = Work::Encode;
  work.counted_output = true;
  work.data = std::move(response);
  work.text.clear();
  if (!worker_.submit(std::move(work))) fail(session, "Bridge output queue limit exceeded");
  else ++session.output_pending;
}
void Runtime::video_tick() {
  check_thread();
  if (ticking_) return;
  ticking_ = true;
  struct Reset { bool& value; ~Reset() { value = false; } } reset{ticking_};
  for (auto& item : sessions_)
    if (item.second->window && !item.second->window->visible()) video_.close_window(item.first);
  video_.tick();
}
void Runtime::tick() {
  check_thread();
  if (ticking_) return;
  ticking_ = true;
  struct Reset { bool& value; ~Reset() { value = false; } } reset{ticking_};
  realtime_.housekeeping();
  native_bridge_.tick(*this);
  if (diagnostic_log_.settings().mode == DiagnosticMode::Debug) tick_diagnostics(Clock::now());
  // A new pass starts here, so the next ReaWeb_Receive may pump and dispatch.
  receive_dispatched_ = false;
  if (platform_warmup_pending_) {
    platform_warmup_pending_ = false;
    // The host timer runs on the STA UI thread, after extension registration.
#ifndef _WIN32
    if (idle_webviews_)
#endif
    try { prepare_platform(); } catch (const std::exception&) {}
  }
  if (external_) external_->sync();
  tick_daw_keyboard();
  tick_jsfx();
  if (auto platform = platform_.lock()) platform->pump();
  for (auto it = apps_.begin(); it != apps_.end();) {
    if (!it->second.expired()) ++it;
    else it = apps_.erase(it);
  }
  services_.tick(Clock::now(), Clock::now() + std::chrono::microseconds(500));
  producers_.tick();
  for (const auto& item : sessions_)
    if (item.second->window && !item.second->window->visible()) video_.close_window(item.first);
  video_.tick();
  // Accessor calls can exceed their sampling budget. Keep bridge replies and
  // stream detach requests progressing independently of that work.
  const auto deadline = Clock::now() + std::chrono::milliseconds(2);
  for (auto& event : tasks_.tick(Clock::now() + std::chrono::microseconds(250))) {
    auto session = sessions_.find(event.window);
    if (session == sessions_.end()) continue;
    auto& s = *session->second;
    if (!s.ready || s.closing || !s.subscriptions.count(event.name)) continue;
    Work output; output.kind = Work::Encode; output.session = s.id; output.generation = s.generation; output.counted_output = true;
    output.data = {{"document", s.document}, {"event", event.name}, {"sequence", ++s.event_sequence}, {"data", std::move(event.data)}};
    if (s.output_pending >= 256 || !worker_.submit(std::move(output))) fail(s, "Native task event queue limit exceeded");
    else ++s.output_pending;
  }
  observe(deadline);
  observe_native(deadline);
  // Push page frames here, on REAPER's extension timer callback. This runs
  // whether or not Lua sent anything, which is the whole point.
  pump_frames();
  if (undo_owner_ && Clock::now() >= undo_deadline_) finish_undo();
  // Sampling may overrun. Give each bridge stage its own bounded turn so
  // neither sampling nor a busy preceding stage can starve communication.
  const auto worker_deadline = Clock::now() + std::chrono::microseconds(500);
  Work work;
  for (int n = 0; n < 128 && Clock::now() < worker_deadline && (file_writers_.take(work) || worker_.take(work)); ++n) {
    auto it = sessions_.find(work.session);
    if (it == sessions_.end()) { if (work.kind == Work::Fault) log_(work.text); continue; }
    auto& s = *it->second;
    if (work.kind == Work::Fault) {
      if (work.path.empty()) fail(s, work.text);
      else { trace(s, "worker.fail", Diagnostics::Level::Warn, "IO_ERROR"); s.last_error = work.text; log_(work.text); }
      continue;
    }
    if (work.generation != s.generation || s.window->closed()) continue;
    if (work.kind == Work::Request) {
      if (!s.closing) s.queue.push_back(std::move(work));
    } else if (work.kind == Work::IconReady) {
      if (work.icon_sequence != s.icon_sequence) {
        work.icon_error = {{"code", "ICON_SUPERSEDED"}, {"message", "A newer icon request replaced this request"}};
      } else {
        s.icon_pending = false;
        if (!s.closing && work.icon_error.is_null()) {
          try {
            s.window->set_icon_visible(s.icon_visible);
            s.window->set_icon(work.icon_bitmaps);
            s.icon_source = work.icon_source; s.icon_sizes = work.icon_sizes;
            s.icon_bitmaps = std::move(work.icon_bitmaps);
            s.icon_target = s.window->icon_target(); s.icon_dirty = false; s.icon_initialized = true;
            if (work.reply) s.icon_explicit_source = !work.icon_from_page;
          } catch (const Error& error) { work.icon_error = {{"code", error.code}, {"message", error.what()}}; }
          catch (const std::exception& error) { work.icon_error = {{"code", "ICON_APPLY_FAILED"}, {"message", error.what()}}; }
        }
      }
      if (work.reply && !s.closing) {
        Json response{{"id", work.data.at("id")}, {"document", work.data.at("document")}};
        if (work.icon_error.is_null()) response["result"] = true;
        else response["error"] = work.icon_error;
        reply(s, std::move(work), std::move(response));
      } else if (!s.closing && !work.icon_error.is_null() && work.icon_sequence == s.icon_sequence) {
        s.last_error = work.icon_error.value("message", "Icon refresh failed");
        // Do not repeatedly retry a failed native application at the same DPI.
        s.icon_sizes = work.icon_sizes;
        log_(s.last_error);
      }
    } else if (work.kind == Work::Script) {
      try { if (!work.host_message || !s.closing) s.window->evaluate(work.text); }
      catch (const std::exception& e) { fail(s, e.what()); }
      if (work.host_message && !s.closing) {
        s.message_bytes -= work.message_bytes;
        --s.web_messages;
      }
      if (work.reply && s.outstanding) --s.outstanding;
      if (work.counted_output && s.output_pending) --s.output_pending;
      if (work.coalesced_event && s.events_pending) --s.events_pending;
    }
  }
  dispatch_requests(Clock::now() + std::chrono::milliseconds(1));
  const auto message_deadline = Clock::now() + std::chrono::microseconds(500);
  for (size_t n = 0; n < sessions_.size() && Clock::now() < message_deadline; ++n) {
    auto it = sessions_.upper_bound(message_cursor_);
    if (it == sessions_.end()) it = sessions_.begin();
    message_cursor_ = it->first;
    auto session = it->second;
    try { flush_messages(*session, message_deadline); }
    catch (const std::exception& error) { fail(*session, error.what()); }
  }
  if (external_) external_->flush();
  for (auto it = sessions_.begin(); it != sessions_.end();) {
    auto& s = *it->second;
    try {
      if (!s.closing && s.native_dock_request) {
        const auto docked = *s.native_dock_request; s.native_dock_request.reset();
        try { set_docked(s.id, docked); s.window->focus(); }
        catch (const std::exception& error) { s.last_error = error.what(); log_(s.last_error); }
      }
      s.window->tick();
      if (s.diagnostic_enabled || s.diagnostic_config_pending) diagnostic_tick(s, Clock::now());
#ifdef __linux__
      if (!s.jsfx && !s.closing && !s.window->closed() && s.window->visible())
        s.startup_timing->mark(StartupTiming::Revealed);
#endif
      if (!s.closing && !s.window->closed()) refresh_icon(s);
      if (!s.lifecycle_action.empty() && Clock::now() >= s.lifecycle_deadline) {
        append_log(s, {{"level", "warn"}, {"source", "runtime"}, {"message", "Lifecycle cleanup timed out after 2000 ms"}});
        complete_lifecycle(s);
      }
      if (!s.closing && !s.window->closed() && !s.audio.empty() && Clock::now() < deadline) {
        auto& audio = s.audio.front();
        std::optional<Json> response;
        try {
          if (auto output = audio.job->step()) response = Json{{"id", audio.request.data["id"]},
            {"document", audio.request.data["document"]}, {"result", *output}};
        } catch (const Error& error) { response = error_response(audio.request.data, error.code, error.what()); }
        catch (const std::exception& error) { response = error_response(audio.request.data, "AUDIO_ERROR", error.what()); }
        if (response) { auto request = std::move(audio.request); s.audio.pop_front(); reply(s, std::move(request), *response); }
      }
      if (!s.closing && !s.window->closed() && !s.audio_sources.empty() && Clock::now() < deadline) {
        auto it = s.audio_sources.upper_bound(s.last_audio_source);
        for (size_t n = 0; n < s.audio_sources.size(); ++n, ++it) {
          if (it == s.audio_sources.end()) it = s.audio_sources.begin();
          if (!it->second.request) continue;
          s.last_audio_source = it->first;
          advance_source(s, it->second);
          break;
        }
      }
      if (s.closing || s.window->closed()) {
        s.audio_sources.clear();
        release_jsfx(s);
        streams_.detach_window(s.id);
        producers_.close_window(s.id);
        realtime_.close_window(s.id);
        tasks_.cancel_window(s.id);
        file_writers_.cancel_window(s.id);
        services_.cancel_window(s.id);
        s.service_subscriptions.clear(); s.subscriptions.clear();
        clear_messages(s);
        // Close requests get a bounded chance to flush their reply before destroying the page.
        if (s.closing && !s.window->closed() && s.output_pending && Clock::now() - s.closing_since < std::chrono::milliseconds(250)) { ++it; continue; }
        if (undo_owner_ == s.id) finish_undo();
        persist(s, true);
        remember_closed(s);
        if (drag_owner_ == s.id) drag_owner_ = 0;
        trace(s, "webview.release.begin");
        detach(s);
        native_bridge_.clear_handles(*this,s);
        if (s.diagnostic_host_connected) trace(s, "lua.channel.end", Diagnostics::Level::Info);
        trace(s, "instance.unbind", Diagnostics::Level::Info);
        // Keep only diagnostic metadata across destruction, never extend the WebView lifetime.
        const auto app_id = s.app->id; const auto window_id = s.id; const auto fx = s.diagnostic_fx();
        it = sessions_.erase(it);
        if (diagnostic_log_.settings().mode == DiagnosticMode::Debug) configure_counters();
        diagnostic_log_.event(Diagnostics::Level::Debug, Diagnostics::Scope::Runtime, "webview.release.end", app_id, window_id, "ok", {}, fx);
        continue;
      }
      if (!s.ready && Clock::now() - s.started > std::chrono::seconds(30)) {
        trace(s, "webview.load.fail", Diagnostics::Level::Error, "BRIDGE_TIMEOUT");
        if (s.app->resources && s.app->resources->isolation_required()) {
          s.isolation_error = "CROSS_ORIGIN_ISOLATION_FAILED";
          s.isolation_failure_stage = "handshake";
          fail(s, s.isolation_error + ": document initialization timed out", s.isolation_error.c_str());
        } else fail(s, "WebView bridge did not become ready within 30 seconds");
      }
      auto state = window_state(s);
      if (state != s.last_state) { s.last_state = state; emit(s, "windowstatechange", std::move(state)); }
      persist(s);
      auto frame = s.events.find("frame");
      if (frame != s.events.end()) {
        Work output; output.session = s.id; output.generation = s.generation;
        output.data = {{"document", s.document}, {"event", "frame"}, {"sequence", s.event_sequence + 1}, {"data", frame->second}};
        if (deliver_inline(s, output, output.data)) { ++s.event_sequence; s.events.erase(frame); }
      }
      // Keep replacements in the per-name map until the previous event batch
      // drains. Encoded frames must not accumulate ahead of replies/messages.
      if (!s.events_pending && s.output_pending < 16) {
        for (auto& event : s.events) {
          Work output; output.kind = Work::Encode; output.session = s.id; output.generation = s.generation;
          output.counted_output = output.coalesced_event = true;
          output.data = {{"document", s.document}, {"event", event.first}, {"sequence", ++s.event_sequence}, {"data", event.second}};
          if (Clock::now() < deadline && deliver_inline(s, output, output.data)) continue;
          if (worker_.submit(std::move(output))) { ++s.output_pending; ++s.events_pending; }
          else { fail(s, "Bridge event queue limit exceeded"); break; }
        }
        s.events.clear();
      }
    } catch (const std::exception& e) { fail(s, e.what()); }
    ++it;
  }
  if (idle_webviews_ && Clock::now() < deadline &&
      std::none_of(sessions_.begin(), sessions_.end(), [](const auto& item) {
        const auto& s = *item.second;
        return !s.ready || s.outstanding || s.closing ||
          (s.window->presentation_pending() && s.window->visibility_requested());
      })) {
    if (auto platform = platform_.lock()) platform->idle();
  }
}

void Runtime::dispatch_requests(Clock::time_point deadline) {
  // One request per window per pass. The next tick resumes after the last serviced window.
  for (int n = 0, idle = 0; n < 64 && (!sessions_.empty() || external_) && Clock::now() < deadline; ++n) {
    if (external_turn_ || sessions_.empty()) {
      external_turn_ = false;
      if (external_ && external_->dispatch()) continue;
    }
    if (sessions_.empty()) break;
    auto it = sessions_.upper_bound(cursor_);
    if (it == sessions_.end()) it = sessions_.begin();
    cursor_ = it->first;
    auto s = it->second;
    if (s->closing || s->window->closed() || s->queue.empty()) {
      if (++idle >= static_cast<int>(sessions_.size()) && !(external_ && external_->dispatch())) break;
      continue;
    }
    idle = 0;
    external_turn_ = true;
    if (host_.current_project() != project_ || (host_.project_generation && host_.project_generation() != host_generation_))
      observe(deadline);
    auto request = std::move(s->queue.front()); s->queue.pop_front();
    const auto& data = request.data;
    Json response;
    try {
      const auto method = data.at("method").get<std::string>();
      const auto document = data.value("document", std::string());
      if (document.empty()) throw Error("INVALID_REQUEST", "A document token is required");
      if (Clock::now() - request.received > std::chrono::seconds(25)) throw Error("REQUEST_EXPIRED", "Request expired before native execution");
      if (data.contains("expiresAt")) {
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        if (!data["expiresAt"].is_number_integer()) throw Error("INVALID_REQUEST", "Invalid request deadline");
        if (data["expiresAt"].get<double>() <= static_cast<double>(now))
          throw Error("REQUEST_EXPIRED", "Request expired before native execution");
      }
      if (method == "__reawebHello") {
        if (data["args"] != Json::array({1})) throw Error("PROTOCOL_MISMATCH", "Unsupported bridge protocol");
        if (s->ready && s->document != document) throw Error("DOCUMENT_STALE", "Reload the page to start a new document");
        if (data.contains("browser")) browser_report(*s, data.at("browser"));
        if (s->app->resources && s->app->resources->isolation_required() && s->browser_report.value("crossOriginIsolated", Json()) != true) {
          s->isolation_error = "CROSS_ORIGIN_ISOLATION_FAILED";
          s->isolation_failure_stage = "handshake";
          fail(*s, s->isolation_error + ": required document did not establish cross-origin isolation", s->isolation_error.c_str());
          throw Error(s->isolation_error, s->last_error);
        }
        if (!s->ready) {
          s->daw_keyboard = daw_keyboard_default(*s);
          if (dock_.daw_space)
            s->window->evaluate(std::string("window.__reawebSetDawKeyboard?.(") + (s->daw_keyboard ? "true" : "false") + ");");
        }
        s->document = document; s->ready = true;
        if (s->shortcut_routing) s->window->evaluate("window.__reawebSetShortcutRouting?.(true," + Json(s->document).dump() + ");");
        update_diagnostics(*s);
        trace(*s, "webview.load.end", Diagnostics::Level::Info);
        s->startup_timing->mark(StartupTiming::Handshake);
        auto query = data; query["method"] = "ReaWeb_GetCapabilities"; query["args"] = Json::array();
        response = s->bridge->dispatch_request(query);
        response["result"]["webRuntime"] = web_runtime(*s);
        response["result"]["runtime"]["window"] = s->window->window_capabilities();
          response["result"]["runtime"]["window"]["shortcutRouting"] = {{"supported", bool(dock_.daw_shortcut) && !s->jsfx}, {"section", "main"}, {"editable", "page"}};
        if (jsfx_service_) response["result"]["runtime"]["jsfx"] = {{"protocolVersion", 1}};
        response["result"]["windowId"] = s->id;
        response["result"]["projectEpoch"] = project_epoch_;
      } else {
        if (!s->ready || s->document != document) throw Error("DOCUMENT_STALE", "The bridge document is no longer active");
        if (s->diagnostic_unresponsive && s->diagnostic_retries >= 3) {
          // A fresh request proves the page can send again. Permit another recovery attempt.
          s->diagnostic_retries = 2;
        }
        if (method == NativeBridge::method) {
          if (s->diagnostic_mask) trace_call(*s, method, "api.call.begin", "pending");
          response = native_bridge_.dispatch(*this, *s, request);
          if (s->diagnostic_mask) trace_call(*s, method, "api.call.end", "ok",
            response.contains("nativeMetrics") ? response["nativeMetrics"].value("mainMs", 0.0) : -1);
          ++s->processed;
          if (request.generation == s->generation && !s->closing) reply(*s, std::move(request), std::move(response));
          continue;
        }
        const bool project_call = method == "ReaWeb_BeginUndo" || method == "ReaWeb_GetTrackMeter" ||
          method == "ReaWeb_GetFxRef" || method == "ReaWeb_SetFxParameter" ||
          method == "ReaWeb_SetTrackValue" || method == "ReaWeb_GetSelectedTrackRef" || method == "ReaWeb_FileDialog" ||
          method == "ReaWeb_GetTrackMix" || method == "ReaWeb_TransportControl" || method == "ReaWeb_ApplyTrackGain";
        if (project_call && (request.project != project_epoch_ || data.value("project", project_epoch_) != project_epoch_))
          throw Error("PROJECT_CHANGED", "The current project changed. Refresh the tool state before trying again.", {{"projectEpoch", project_epoch_}});
        // Deliver directly before entering a potentially modal native call.
        // Queuing this on the worker would defer delivery until the call returns.
        s->window->evaluate("window.__reawebReceive(" + Json{{"id", data["id"]}, {"document", document}, {"started", true}}.dump() + ");");
        if (project_call && ((undo_owner_ && undo_owner_!=s->id) || native_bridge_.protects_project(s->id,project_)))
          throw Error("UNDO_BUSY", "Another page owns the managed Undo gesture");
        if ((undo_owner_ || native_bridge_.has_undo()) && project_call) s->bridge->validate_managed_call(method);
        if (start_async(*s, request)) { ++s->processed; continue; }
        if (s->diagnostic_mask) trace_call(*s, method, "api.call.begin", "pending");
        const auto call_started = s->diagnostic_performance ? Clock::now() : Clock::time_point{};
        response = s->bridge->dispatch_request(data);
        if (s->diagnostic_mask) trace_call(*s, method, "api.call.end", response.contains("error") ? "error" : "ok",
          call_started != Clock::time_point{} ? std::chrono::duration<double, std::milli>(Clock::now() - call_started).count() : -1);
        if (method == "ReaWeb_GetCapabilities" && response.contains("result")) {
          response["result"]["webRuntime"] = web_runtime(*s);
          response["result"]["runtime"]["window"] = s->window->window_capabilities();
          response["result"]["runtime"]["window"]["shortcutRouting"] = {{"supported", bool(dock_.daw_shortcut) && !s->jsfx}, {"section", "main"}, {"editable", "page"}};
          if (jsfx_service_) response["result"]["runtime"]["jsfx"] = {{"protocolVersion", 1}};
        }
      }
    } catch (const Error& e) { response = error_response(data, e.code, e.what(), e.details); }
    catch (const std::exception& e) { response = error_response(data, "INVALID_REQUEST", e.what()); }
    if (data.contains("method") && data["method"] == NativeBridge::method && request.project != project_epoch_)
      response["projectEpoch"] = project_epoch_;
    ++s->processed;
    reply(*s, std::move(request), std::move(response));
  }
}
}
