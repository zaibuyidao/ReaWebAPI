#pragma once
#include "platform/platform.hpp"
#include "core/worker.hpp"
#include "runtime/file_writer.hpp"
#include "web/web_resources.hpp"
#include "runtime/services.hpp"
#include "runtime/host_service.hpp"
#include "runtime/native_monitor.hpp"
#include "runtime/native_stream.hpp"
#include "runtime/video.hpp"
#include "runtime/native_tasks.hpp"
#include "runtime/native_producers.hpp"
#include "runtime/realtime.hpp"
#include "runtime/track_controls.hpp"
#include "runtime/external_settings.hpp"
#include "runtime/diagnostics.hpp"
#include "runtime/jsfx_webui.hpp"
#include "runtime/jsfx_control.hpp"
#include <deque>
#include <optional>
#include <set>
#include <thread>

namespace reaweb {
struct NativeHandles;
struct NativeTask;
struct NativeMidiAttachment;
// A frame is pushed on this cadence, independent of how often the timer runs and
// of how often Lua updates its content. Lua owns what a frame contains; the
// extension owns when the page sees it. Diagnostics report this same value.
//
// Why 8: the timer already paces this channel, so the value is only a floor
// against a burst, and a floor above the timer's own period deletes real frames.
// A timer probe over 25 runs measured a median period of 31.7 ms and a minimum
// of 10.16 ms, the minimum being the pass REAPER runs right after a 130 to 141 ms
// stall. 16 ms sat above that minimum and dropped exactly those passes, which are
// the first frames after a stall. 8 ms is below every period in all 25 runs, so
// it drops nothing the timer delivered, and it still bounds a faster burst.
constexpr auto frame_interval = std::chrono::milliseconds(8);

class ClientModule {
public:
  virtual ~ClientModule() = default;
  virtual void configure(const ExternalSettings&) = 0;
  virtual uint16_t port() const = 0;
  virtual void sync() = 0;
  virtual bool dispatch() = 0;
  virtual void project_loaded() = 0;
  virtual void subscriptions(std::map<std::string, size_t>& counts) const = 0;
  virtual void event(const std::string& name, const Json& data) = 0;
  virtual void service_event(uint64_t handle, const std::string& service, int window, const std::string& name, const Json& data) = 0;
  virtual void flush() = 0;
};

class Runtime {
public:
  Runtime(Host host, fs::path resource, std::function<void(const std::string&)> log, DockApi dock = {});
  ~Runtime();
  void schedule_webview_warmup() { check_thread(); platform_warmup_pending_ = true; }
  void configure_webviews(unsigned idle_count);
  int open(const std::string& path, const fs::path& base = {});
  bool grant_native(const std::string& path, int access);
  bool handle_project_save_action(int command);
  int open_instance(const std::string& path, const std::string& instance_key, const std::string& name = {}, bool multiple = false, bool hidden = false, bool frameless = false, bool resizable = true, bool transparent = false, OverlayOptions overlay = {}, AppLaunchOptions launch = {});
  int open_ex(const std::string& path, const std::string& options);
  int open_dev(const std::string& url, const fs::path& base = {});
  bool is_open(int id) const;
  bool close(int id);
  bool devtools(int id);
  bool set_docked(int id, bool docked, const std::function<void(void*)>& add = {}, bool allow_show = true);
  bool set_mouse_mode(int id, const Json& mode);
  bool set_shortcut_routing(int id, bool enabled);
  bool routes_shortcuts(void* handle, const std::function<bool(void*, void*)>& is_child) const;
  bool set_mouse_regions(int id, const Json& regions);
  bool is_docked(int id) const;
  bool is_ready(int id) const;
  bool focus(int id);
  bool show(int id);
  bool send(int id, const std::string& message);
  std::string receive(int id);
  bool set_frame(int id, const std::string& text);
  Json diagnostics(int id) const;
  bool captures_keyboard(void* handle, const std::function<bool(void*, void*)>& is_child, bool daw_only = false) const;
  void tick();
  void video_tick();
  ServiceRegistry& services() { return services_; }
  StreamHub& streams() { return streams_; }
  NativeTasks& tasks() { return tasks_; }
  NativeProducers& producers() { return producers_; }
  VideoManager& video() { return video_; }
  void configure_diagnostics(const DiagnosticSettings& settings);
  std::vector<DiagnosticChoice> diagnostic_choices() const;
  DiagnosticSettings diagnostic_settings() const { check_thread(); return diagnostic_log_.settings(); }
  void open_diagnostics_folder();
  void initialize_jsfx(JsfxDiscovery discovery);
#ifdef REAWEB_EXTERNAL_CLIENTS
  void configure_external(const ExternalSettings& settings);
  uint16_t external_port() const { return external_ ? external_->port() : 0; }
#endif
private:
  // The runtime only schedules an attached module. It owns no network or session state.
  std::shared_ptr<ClientModule> external_;
  bool external_turn_ = false;
  struct App {
    std::string id, origin, mode, launcher_source;
    Json info;
    std::shared_ptr<void> binding;
    std::shared_ptr<WebResources> resources;
    std::shared_ptr<class LoopbackOrigin> loopback;
    std::shared_ptr<Platform> platform;
  };
  struct NativeOwner;
  struct Session;
#ifdef REAWEB_EXTERNAL_CLIENTS
  friend class ExternalNative;
#endif
  class NativeBridge {
  public:
    static constexpr int all_access = 32767;
    static constexpr const char* method = "ReaWeb_Native";
    struct State {
      std::string key;
      std::shared_ptr<NativeHandles> handles;
      int limit = 0;
    };
    bool grant(Runtime& runtime, const std::string& path, int access);
    void open_session(Session& session, int limit);
    int access(const Session& session) const;
    std::string script_prefix(const Session& session) const;
    void clear_handles(Runtime& runtime, NativeOwner& session);
    void attach(NativeOwner& owner) { detached_.insert(&owner); }
    void detach(Runtime& runtime, NativeOwner& owner) {
      detached_.erase(&owner);
      clear_handles(runtime, owner);
    }
    Json execute(Runtime&, NativeOwner&, int permissions, bool stale_project, bool context_query,
                 const std::function<bool()>& revoked, const std::function<Json(NativeTask&)>& invoke);
    void project_changed(Runtime& runtime);
    void tick(Runtime& runtime);
    void retry_midi_cleanup();
    bool save_action(Runtime& runtime, int command);
    bool has_undo() const { return !undo_levels_.empty(); }
    bool protects_project(int session, void* project) const;
    void finish_undo(Runtime& runtime, int owner);
    Json dispatch(Runtime& runtime, Session& session, const Work& work);
  private:
    // Non-window owners participate in project invalidation, save and undo like documents.
    std::set<NativeOwner*> detached_;
    std::map<fs::path, int> grants_;
    std::deque<std::shared_ptr<NativeMidiAttachment>> midi_cleanup_;
    Clock::time_point next_midi_cleanup_{};
    struct UndoScope { int owner; unsigned depth; Clock::time_point deadline; };
    std::map<void*, UndoScope> undo_levels_;
    void finish_undo_project(Runtime& runtime, void* project);
    bool handling_save_action_ = false;
    void release_midi_for_save(Runtime& runtime, void* project, const std::function<void()>& check);
    Json request(Runtime& runtime, Session& session, const Work& work, Json& metrics);
  };
  struct JsfxInstance {
    uint64_t diagnostic_id = 0; // First window ID, stable while this FX binding survives.
    std::unique_ptr<JsfxBinding> binding;
    std::string session_id = external_token();
    uint64_t revision = 0;
    std::unique_ptr<JsfxControl> native;
    std::string native_error;
    Clock::time_point last_used = Clock::now();
  };
  struct NativeOwner {
    int id = 0;
    fs::path entry;
    NativeBridge::State native;
  };
  struct Session : NativeOwner {
    int slot = 0;
    fs::path state_path;
    std::string state_entry;
    AppLaunchOptions launch;
    std::string ident, document, title, default_title, last_error;
    bool title_explicit = false;
    std::optional<std::pair<std::string, std::string>> instance;
    std::shared_ptr<App> app;
    std::shared_ptr<Window> window;
    std::shared_ptr<StartupTiming> startup_timing = std::make_shared<StartupTiming>(Clock::time_point{});
    std::unique_ptr<Bridge> bridge;
    std::deque<Work> queue;
    std::deque<std::string> to_web, to_host;
    size_t message_bytes = 0, web_messages = 0;
    std::set<std::string> subscriptions;
    bool subscribed(const std::string& source) const {
      if (subscriptions.count(source)) return true;
      const auto* alias = runtime_event_alias(source);
      return alias && subscriptions.count(*alias);
    }
    std::map<uint64_t, std::set<std::string>> service_subscriptions;
    std::map<std::string, Json> events;
    Json last_state, saved_state, pending_state;
    // Frame channel. The extension pushes on its own cadence; Lua only supplies
    // the content it owns. Keeping these separate is what stops a slow defer
    // from stalling the page.
    std::string lua_frame;
    Clock::time_point lua_frame_at = Clock::now(), next_frame = Clock::now();
    uint64_t frame_sequence = 0, frames_pushed = 0, lua_frame_writes = 0;
    Clock::time_point started = Clock::now(), state_changed = Clock::now();
    Clock::time_point closing_since = Clock::now();
    uint64_t generation = 0, event_sequence = 0, processed = 0;
    size_t outstanding = 0, output_pending = 0, events_pending = 0;
    bool diagnostic_host_connected = false, diagnostic_jsfx_released = false;
    Clock::time_point diagnostic_next{}, diagnostic_probe_at{}, diagnostic_slow_at{};
    uint64_t diagnostic_sequence = 0, diagnostic_pending = 0;
    bool diagnostic_unresponsive = false, diagnostic_enabled = false, diagnostic_config_pending = false;
    bool diagnostic_errors = true, diagnostic_performance = false;
    unsigned diagnostic_mask = 0, diagnostic_retries = 0;
    Json diagnostic_page;
    uint64_t diagnostic_fx() const { return jsfx ? jsfx->instance->diagnostic_id : 0; }
    Json browser_report = Json::object();
    std::string isolation_error, isolation_failure_stage;
    bool ready = false, capture_keyboard = true;
    bool daw_keyboard = false, space_down = false;
    std::deque<char> space_events;
    bool shortcut_routing = false;
    std::deque<ShortcutKey> shortcut_events;
    std::map<int, ShortcutKey> shortcut_down;
    bool closing = false;
    bool background_start = false, pending_dock = false;
    bool frameless = false, resizable = true;
    double corner_radius = 0;
    bool transparent = false;
    OverlayOptions overlay;
    bool preserve_dock = false;
    std::optional<bool> native_dock_request;
    std::shared_ptr<const IconSource> icon_source;
    std::vector<IconBitmap> icon_bitmaps;
    std::vector<int> icon_sizes;
    void* icon_target = nullptr;
    uint64_t icon_sequence = 0;
    bool icon_pending = false;
    bool icon_explicit = false;
    bool icon_explicit_source = false;
    bool icon_visible = true, icon_dirty = false, icon_initialized = false;
    uint64_t favicon_revision = 0;
    bool failed = false;
    struct Jsfx {
      JsfxEditor editor;
      std::shared_ptr<JsfxInstance> instance;
      Json values = Json::array(), changes = Json::array();
      int scan = 0, count = 0;
      std::vector<int> editing;
      std::string gesture_id;
      bool group_edit = false;
      uint64_t host_revision = 0, activation = 1;
      bool initialized = false, presented = false;
      double presentation_ms = 0;
      std::string undo;
      Clock::time_point next_poll{}, last_edit{}, last_used = Clock::now();
      Clock::time_point discovered{};
    };
    std::shared_ptr<Jsfx> jsfx;
    bool daw_keyboard_enabled() const { return daw_keyboard && (!jsfx || bool(jsfx->editor.host)); }
    bool lifecycle_enabled = false, allow_reload = false;
    std::string lifecycle_action, lifecycle_token;
    Clock::time_point lifecycle_deadline;
    Json logs;
    struct Audio { Work request; std::unique_ptr<AudioJob> job; };
    std::deque<Audio> audio;
    struct FileSource {
      std::unique_ptr<AudioJob> job;
      std::optional<Work> request;
      uint64_t ticket = 0;
    };
    std::map<uint64_t, FileSource> audio_sources;
    uint64_t last_audio_source = 0;
  };
  Host host_;
  ServiceRegistry services_;
  StreamHub streams_;
  std::unique_ptr<JsfxNativeHub> jsfx_native_;
  NativeTasks tasks_;
  NativeProducers producers_;
  VideoManager video_;
  RealtimeManager realtime_;
  TrackControls fx_writer_;
  NativeMonitorManager monitors_;
  DockApi dock_;
  fs::path resource_;
  std::function<void(const std::string&)> log_;
  Diagnostics diagnostic_log_;
  std::weak_ptr<Platform> platform_;
  std::shared_ptr<Platform> warmed_platform_;
  bool platform_warmup_pending_ = false;
  unsigned idle_webviews_ = 0;
  std::shared_ptr<Platform> prepare_platform(const std::string& app = {});
  std::map<std::string, std::weak_ptr<App>> apps_;
  std::map<int, std::shared_ptr<Session>> sessions_;
  NativeBridge native_bridge_;
  std::map<std::string, Json> state_cache_;
  struct ClosedWindow {
    bool failed;
    uint64_t generation;
    std::string app, error;
    Json detail;
  };
  std::map<int, ClosedWindow> closed_diagnostics_;
  int next_id_ = 0;
  int cursor_ = 0;
  int message_cursor_ = 0;
  Worker worker_;
  FileWriters file_writers_;
  int undo_owner_ = 0;
  int drag_owner_ = 0;
  uint64_t undo_sequence_ = 0;
  std::string undo_token_, undo_label_;
  void* undo_project_ = nullptr;
  Clock::time_point undo_deadline_;
  void* project_ = nullptr;
  uint64_t project_epoch_ = 0, selection_revision_ = 0;
  uint64_t host_generation_ = 0;
  uint64_t host_selection_revision_ = 0;
  int project_changes_ = -1;
  int selection_index_ = 0, selection_count_ = -1;
  bool selection_pending_ = true;
  uint64_t selection_hash_ = 0, last_selection_hash_ = 0;
  Clock::time_point next_observation_ = Clock::now();
  Json project_event_, selection_event_;
  Json item_event_, take_event_, transport_event_, fx_event_;
  int item_index_ = 0, item_count_ = -1, take_count_ = 0;
  uint64_t item_hash_ = 0, take_hash_ = 0, last_item_hash_ = 0, last_take_hash_ = 0;
  uint64_t item_revision_ = 0, take_revision_ = 0;
  std::map<std::string, Json> extra_events_;
  std::map<std::string, uint64_t> extra_revisions_;
  std::vector<std::string> track_scan_, last_tracks_;
  int track_scan_count_ = -1, extra_change_ = -1;
  uint64_t extra_epoch_ = 0, track_revision_ = 0;
  bool tracks_initialized_ = false;
  Json saved_project_state_;
  Clock::time_point next_theme_ = Clock::now();
  Clock::time_point next_devices_ = Clock::now();
  uint64_t lifecycle_sequence_ = 0, audio_source_sequence_ = 0;
  bool ticking_ = false;
  Clock::time_point diagnostic_tick_at{}, diagnostic_tick_warning{}, diagnostic_until_{};
  void configure_counters();
  void tick_diagnostics(Clock::time_point now);
  friend struct RuntimeDiagnosticsTest;
  void remember_closed(const Session& session);
  void trace_call(const Session&, const std::string& method, const char* event, const char* result, double duration = -1,
    const std::string& service = {}, const std::string& operation = {});
  // Set by receive() when it pumped the WebView IPC and dispatched requests,
  // cleared when a new timer pass starts. A Lua pass polls up to 32 times, and
  // only the first of those may pay for a pump and a dispatch.
  bool receive_dispatched_ = false;
  std::thread::id main_thread_;
  JsfxDiscovery jsfx_discovery_;
  std::shared_ptr<Platform> jsfx_platform_;
  uint64_t jsfx_service_ = 0;
  int jsfx_poll_cursor_ = 0;
  Clock::time_point next_jsfx_discovery_{};
  std::map<void*, std::shared_ptr<JsfxEditorHost>> jsfx_blocked_;
  std::vector<std::shared_ptr<JsfxInstance>> jsfx_instances_;
  struct JsfxSize {
    JsfxEditorDiscovery::Size size;
    uint64_t revision = 1;
  };
  std::map<std::string, JsfxSize> jsfx_sizes_;
  JsfxSize& jsfx_size(const JsfxAssociation&);
  Json jsfx_size_state(Session&);
  void tick_jsfx();
  void release_jsfx(Session& session);
  void park_jsfx(Session& session);
  void attach_jsfx(Session& session, const JsfxEditor& editor);
  Json jsfx_state(Session& session);
  Json jsfx_call(int window, const std::string& method, const Json& payload);
  Json jsfx_result(int window, const std::string& method, const Json& payload);
  void end_jsfx_edit(Session& session);
  void release_daw_space(Session& session);
  void release_shortcuts(Session& session);
  void tick_shortcuts();
  bool daw_keyboard_default(Session& session);
  void tick_daw_keyboard();
  void check_thread() const;
  void enqueue_message(Session& session, const std::string& message, bool to_web);
  void clear_messages(Session& session);
  void flush_messages(Session& session, Clock::time_point deadline);
  int open_impl(const std::string& path, const fs::path& base, const std::string& dev_url, const std::string& launcher_source = {}, bool hidden = false, bool frameless = false, bool resizable = true, bool transparent = false, std::shared_ptr<Session::Jsfx> jsfx = {}, OverlayOptions overlay = {}, int native_limit = NativeBridge::all_access,
    AppLaunchOptions launch = {}, std::shared_ptr<App> parent = {});
  int open_child(Session& parent, const std::string& path, const Json& options);
  void attach_pending_dock(Session& session);
  bool start_async(Session& session, const Work& request);
  void audio_source_call(Session& session, const Work& request);
  void advance_source(Session& session, Session::FileSource& source);
  void refresh_icon(Session& session);
  void set_title(Session& session, const std::string& title);
  void finish_undo(int flags = -1);
  Json transaction_call(int id, const std::string& method, const Json& args);
  std::string begin_undo(int id, void* project, std::string label);
  void begin_undo_level(void* project, bool active_form);
  void end_undo_level(void* project, const std::string& label, int flags, bool active_form = false);
  void detach(const Session& session);
  Json window_state(const Session& session) const;
  Json web_runtime(const Session& session) const;
  void browser_report(Session& session, const Json& report);
  Json host_call(int id, const std::string& method, const Json& args);
  void navigate(Session& session);
  void reply(Session& session, Work work, Json response);
  bool deliver_inline(Session& session, const Work& work, const Json& response);
  void emit(Session& session, const std::string& name, Json data);
  void observe(Clock::time_point deadline);
  void observe_extra(Clock::time_point deadline, int changes);
  void observe_native(Clock::time_point deadline);
  bool service_call(Session& session, const Work& request);
  void service_event(uint64_t handle, const std::string& service, int window, const std::string& name, Json data);
  bool lifecycle(Session& session, const std::string& action);
  bool defer_reload(int id);
  void complete_lifecycle(Session& session);
  void trace(const Session& session, const char* event, Diagnostics::Level level = Diagnostics::Level::Debug,
    const char* result = "ok", Diagnostics::Scope scope = Diagnostics::Scope::Runtime, const Json& fields = Json()) noexcept;
  void update_diagnostics(Session& session) noexcept;
  void diagnostic_tick(Session& session, Clock::time_point now) noexcept;
  void diagnostic_receive(Session& session, const std::string& message) noexcept;
  void append_log(Session& session, Json entry);
  void persist(Session& session, bool force = false);
  void fail(Session& session, const std::string& message, const char* code = "RUNTIME_ERROR");
  void pump_frames();
  void dispatch_requests(Clock::time_point deadline);
};
}
