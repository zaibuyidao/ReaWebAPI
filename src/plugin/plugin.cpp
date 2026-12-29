#include <reaper_plugin.h>
#include "plugin/preferences.hpp"
#include "runtime/runtime.hpp"
#include "runtime/native_api.hpp"
#include "public/reaweb_native_objects.h"
#include "core/file_time.hpp"
#include <cstring>
#include <atomic>
#include <memory>
#include <vector>
#include <cstdio>
#include <string_view>
#ifdef __linux__
#include <unistd.h>
#endif

namespace {
using namespace reaweb;
std::string guid_text(const GUID* value) {
  if (!value) return std::string();
  char text[40];
  std::snprintf(text, sizeof(text), "{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
    static_cast<unsigned>(value->Data1), value->Data2, value->Data3, value->Data4[0], value->Data4[1],
    value->Data4[2], value->Data4[3], value->Data4[4], value->Data4[5], value->Data4[6], value->Data4[7]);
  return std::string(text);
}
#ifdef __linux__
// A failed ExecProcess exec can run exit handlers in the forked child.
// Only the host owns the UI connections and the worker threads.
struct RuntimeOwner {
  const pid_t pid = getpid();
  std::unique_ptr<Runtime> instance;
  ~RuntimeOwner() {
    if (getpid() != pid) instance.release();
  }
};
RuntimeOwner runtime_owner;
auto& runtime = runtime_owner.instance;
#else
std::unique_ptr<Runtime> runtime;
#endif
int (*register_api)(const char*, void*) = nullptr;
void (*console)(const char*) = nullptr;
std::string last_error;
std::vector<std::pair<std::string, void*>> registrations;
thread_local bool on_plugin_thread=false;
HWND plugin_main_window=nullptr;
std::map<std::pair<int,std::string>,std::shared_ptr<void>> published_native_objects;
struct PublishedFont {
  HFONT font=nullptr;
  ~PublishedFont() { if (font) DeleteObject(font); }
};
#ifndef _WIN32
bool is_swell_font(HGDIOBJ object) {
  // SWELL has no GetObjectType. Only another font displaces the selected font.
  LOGFONT spec{};
  spec.lfHeight=-12;
  auto reference=CreateFontIndirect(&spec);
  if (!reference) return false;
  auto dc=SWELL_CreateMemContext(nullptr,2,2);
  bool valid=false;
  if (dc) {
    auto previous=SelectObject(dc,reference);
    valid=previous && SelectObject(dc,object)==reference;
    if (previous) SelectObject(dc,previous);
    SWELL_DeleteGfxContext(dc);
  }
  DeleteObject(reference);
  return valid;
}
#endif
bool can_publish_dock_window(void* object) {
  const auto window=static_cast<HWND>(object);
  if (!window || window==plugin_main_window || !IsWindow(window)) return false;
#ifdef _WIN32
  DWORD process=0;
  GetWindowThreadProcessId(window,&process);
  return process==GetCurrentProcessId();
#else
  return true;
#endif
}
bool valid_published_object(int kind,void* object) {
  if (kind==REAWEB_NATIVE_CONTROL_SURFACE) return true;
  if (kind==REAWEB_NATIVE_COMPARATOR) return static_cast<ReaWeb_NativeComparator*>(object)->compare!=nullptr;
  if (kind==REAWEB_NATIVE_DECODER_FACTORY) return static_cast<ReaWeb_NativeDecoderFactory*>(object)->create!=nullptr;
  if (kind==REAWEB_NATIVE_AUDIO_HOOK) return static_cast<audio_hook_register_t*>(object)->OnAudioBuffer!=nullptr;
  if (kind==REAWEB_NATIVE_OSC_RECEIVER) return static_cast<ReaWeb_NativeOscReceiver*>(object)->receive!=nullptr;
  if (kind==REAWEB_NATIVE_SCREENSET) return static_cast<ReaWeb_NativeScreenset*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_POST_COMMAND) return static_cast<ReaWeb_NativePostCommand*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_POST_COMMAND2) return static_cast<ReaWeb_NativePostCommand2*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_TIMER) return static_cast<ReaWeb_NativeTimer*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_ACTION_HOOK) return static_cast<ReaWeb_NativeActionHook*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_ACTION_HOOK2) return static_cast<ReaWeb_NativeActionHook2*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_TOGGLE_ACTION) return static_cast<ReaWeb_NativeToggleAction*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_CUSTOM_MENU_HOOK) return static_cast<ReaWeb_NativeCustomMenuHook*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_UPDATE_HOOK) return static_cast<ReaWeb_NativeUpdateHook*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_WINDOW_INFO) return static_cast<ReaWeb_NativeWindowInfo*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_TOOLBAR_ICON_MAP) return static_cast<ReaWeb_NativeToolbarIconMap*>(object)->callback!=nullptr;
  if (kind==REAWEB_NATIVE_PROJECT_CONFIG) {
    const auto& config=*static_cast<const project_config_extension_t*>(object);
    return config.ProcessExtensionLine && config.SaveExtensionConfig;
  }
  if (kind==REAWEB_NATIVE_ACCELERATOR) {
    const auto& binding=*static_cast<const gaccel_register_t*>(object);
    return binding.accel.cmd && binding.desc;
  }
  if (kind==REAWEB_NATIVE_ENCODER_CONFIG || kind==REAWEB_NATIVE_ENCODER_PROFILE) {
    const auto* profile=kind==REAWEB_NATIVE_ENCODER_PROFILE ? static_cast<const ReaWeb_NativeEncoderProfile*>(object) : nullptr;
    const auto& config=profile ? profile->config : *static_cast<const ReaWeb_NativeEncoderConfig*>(object);
    return config.data && config.size>=4 && config.size<=65536 &&
      (!profile || (profile->channels>=1 && profile->channels<=512 && profile->sample_rate>=1 && profile->sample_rate<=4000000 &&
        (profile->build_peaks==0 || profile->build_peaks==1) && int64_t(profile->channels)*profile->sample_rate*8<=INT32_MAX));
  }
  if (kind==REAWEB_NATIVE_API) {
    const auto& api=*static_cast<const ReaWeb_NativeApi*>(object);
    return api.address && api.invoke;
  }
  if (kind==REAWEB_NATIVE_DOCK_WINDOW) return can_publish_dock_window(object);
  if (kind==REAWEB_NATIVE_FONT || kind==REAWEB_NATIVE_OWNED_FONT) {
#ifdef _WIN32
    return GetObjectType(static_cast<HGDIOBJ>(object))==OBJ_FONT;
#else
    return is_swell_font(static_cast<HGDIOBJ>(object));
#endif
  }
#ifdef _WIN32
  if (kind==REAWEB_NATIVE_RESOURCE_MODULE) {
    const auto value=reinterpret_cast<uintptr_t>(object);
    constexpr uintptr_t resource_flags=3; // LoadLibraryEx data/image resource handle tags.
    if (value&resource_flags) {
      const auto* base=reinterpret_cast<const void*>(value&~resource_flags);
      MEMORY_BASIC_INFORMATION region{};
      return VirtualQuery(base,&region,sizeof(region)) && region.AllocationBase==base &&
        region.State==MEM_COMMIT && (region.Type==MEM_MAPPED || region.Type==MEM_IMAGE);
    }
    HMODULE module=nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             static_cast<LPCWSTR>(object),&module) && module==object;
  }
#endif
  return false;
}
int publish_native_object(int kind,const char* id,void* object,int publish) noexcept {
  if (!on_plugin_thread || !id || !object || (publish!=0 && publish!=1)) return 0;
  const std::string_view name(id);
  if (name.empty() || name.size()>64 ||
      name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-")!=name.npos)
    return 0;
  try {
    const auto key=std::make_pair(kind,std::string(name));
    const auto found=published_native_objects.find(key);
    if (publish) {
      if (!valid_published_object(kind,object)) return 0;
      if (kind==REAWEB_NATIVE_OWNED_FONT || kind==REAWEB_NATIVE_FONT) {
        for (const auto& [id,value]:published_native_objects)
          if (value.get()==object && (kind==REAWEB_NATIVE_OWNED_FONT || id.first==REAWEB_NATIVE_OWNED_FONT))
            return 0;
        if (kind==REAWEB_NATIVE_OWNED_FONT) {
          if (found!=published_native_objects.end()) return 0;
          auto owner=std::make_shared<PublishedFont>();
          published_native_objects.emplace(key,std::shared_ptr<void>(owner,object));
          owner->font=static_cast<HFONT>(object);
          return 1;
        }
      }
      if (found!=published_native_objects.end()) return found->second.get()==object;
      published_native_objects.emplace(key,std::shared_ptr<void>(object,[](void*){}));
      return 1;
    }
    if (found==published_native_objects.end() || found->second.get()!=object || found->second.use_count()!=1) return 0;
    published_native_objects.erase(found);
    return 1;
  } catch (...) { return 0; }
}
std::atomic<uint64_t> project_generation{0};
ReaProject* (*project_in_load_save)() = nullptr;
std::atomic<uint64_t> marker_revision{0}, fx_revision{0}, save_revision{0};
std::atomic<uint64_t> selection_revision{0};
std::atomic<uint64_t> fx_parameter_info_revision{0};
std::atomic<uint64_t> controls_revision{0}, track_list_revision{0};
std::atomic<uint64_t> transport_revision{0};
int (*register_audio_hook)(bool, audio_hook_register_t*) = nullptr;
audio_hook_register_t audio_hook{
  [](bool post, int frames, double rate, audio_hook_register_t* hook) {
    if (runtime) runtime->producers().capture(post, frames, rate, post ? hook->output_nch : hook->input_nch, hook->GetBuffer);
  }, nullptr, nullptr, 0, 0, nullptr};
class EventSurface final : public IReaperControlSurface {
public:
  const char* GetTypeString() override { return "REAWEBAPI"; }
  const char* GetDescString() override { return "ReaWebAPI event observer"; }
  const char* GetConfigString() override { return ""; }
  void SetSurfaceSelected(MediaTrack*, bool) override { ++selection_revision; }
  void OnTrackSelection(MediaTrack*) override { ++selection_revision; }
  void SetTrackListChange() override { ++selection_revision; ++track_list_revision; }
  void SetSurfaceVolume(MediaTrack*, double) override { ++controls_revision; }
  void SetSurfacePan(MediaTrack*, double) override { ++controls_revision; }
  void SetPlayState(bool, bool, bool) override { ++transport_revision; }
  void SetSurfaceMute(MediaTrack*, bool) override { ++selection_revision; ++controls_revision; }
  void SetSurfaceSolo(MediaTrack*, bool) override { ++selection_revision; ++controls_revision; }
  void SetSurfaceRecArm(MediaTrack*, bool) override { ++selection_revision; }
  int Extended(int call, void*, void*, void*) override {
    if (call == CSURF_EXT_TRACKFX_PARAMINFO_CHANGED) { ++fx_parameter_info_revision; return 1; }
    // A callback may originate outside the UI thread. Only publish counters;
    // Runtime reads host state and dispatches JavaScript on the main thread.
    if (call == CSURF_EXT_SETPROJECTMARKERCHANGE) { ++marker_revision; return 1; }
    if (call == CSURF_EXT_SETFXCHANGE || call == CSURF_EXT_SETFXPARAM || call == CSURF_EXT_SETFXPARAM_RECFX ||
        call == CSURF_EXT_SETFXENABLED || call == CSURF_EXT_TRACKFX_PRESET_CHANGED || call == CSURF_EXT_TAKEFX_PARAMINFO_CHANGED) {
      ++fx_revision; return 1;
    }
    return 0;
  }
} event_surface;
project_config_extension_t project_events{
  [](const char*, ProjectStateContext*, bool, project_config_extension_t*) { return false; },
  [](ProjectStateContext*, bool is_undo, project_config_extension_t*) { if (!is_undo) ++save_revision; },
  [](bool is_undo, project_config_extension_t*) {
    // A file load can reuse the same ReaProject address. Undo is an edit, not a new project lifetime.
    if (!is_undo) {
      if (on_plugin_thread && project_in_load_save)
        invalidate_native_project_file_references(project_in_load_save());
      project_generation.fetch_add(1, std::memory_order_relaxed);
    }
  }, nullptr};

void log_error(const std::string& text) {
  last_error = text;
  if (console) console(("[ReaWebAPI] " + text + "\n").c_str());
}
template<class F> auto guarded(F&& fn, decltype(fn()) fallback) noexcept -> decltype(fn()) {
  try { return fn(); }
  catch (const std::exception& e) { log_error(e.what()); }
  catch (...) { log_error("Unexpected native exception"); }
  return fallback;
}

int ReaWeb_Open(const char* path, const char* instance_key, const char* name, const bool* multiple) {
  return guarded([&] { return runtime->open_instance(path ? path : "", instance_key ? instance_key : "",
    name ? name : "", multiple && *multiple); }, 0);
}
int ReaWeb_OpenEx(const char* path, const char* options_json) {
  return guarded([&] { return runtime->open_ex(path ? path : "", options_json ? options_json : ""); }, 0);
}
bool ReaWeb_GrantNative(const char* path, int access) {
  return guarded([&] { return runtime->grant_native(path ? path : "", access); }, false);
}
bool ReaWeb_SetShortcutRouting(int id, bool enabled) {
  return guarded([&] { return runtime->set_shortcut_routing(id, enabled); }, false);
}
bool ReaWeb_SetMouseMode(int id, const char* mode) {
  return guarded([&] { return runtime->set_mouse_mode(id, mode ? Json(mode) : Json()); }, false);
}
bool ReaWeb_SetMouseRegions(int id, const char* regions) {
  return guarded([&] { return runtime->set_mouse_regions(id, Json::parse(regions ? regions : "", nullptr, false)); }, false);
}
bool ReaWeb_Show(int id) { return guarded([&] { return runtime->show(id); }, false); }
int ReaWeb_OpenDev(const char* url) { return guarded([&] { return runtime->open_dev(url ? url : ""); }, 0); }
bool ReaWeb_Close(int id) { return guarded([&] { return runtime->close(id); }, false); }
bool ReaWeb_IsOpen(int id) { return guarded([&] { return runtime->is_open(id); }, false); }
bool ReaWeb_DevTools(int id) { return guarded([&] { return runtime->devtools(id); }, false); }
bool ReaWeb_SetDocked(int id, bool docked) { return guarded([&] { return runtime->set_docked(id, docked); }, false); }
bool ReaWeb_IsDocked(int id) { return guarded([&] { return runtime->is_docked(id); }, false); }
bool ReaWeb_IsReady(int id) { return guarded([&] { return runtime->is_ready(id); }, false); }
bool ReaWeb_Focus(int id) { return guarded([&] { return runtime->focus(id); }, false); }
bool ReaWeb_Send(int id, const char* message) {
  return guarded([&] {
    if (!message) throw Error("INVALID_ARGUMENT", "Expected a host message string");
    return runtime->send(id, message);
  }, false);
}
const char* ReaWeb_Receive(int id) {
  static std::string value;
  return guarded([&]() -> const char* { value = runtime->receive(id); return value.c_str(); }, "");
}
bool ReaWeb_SetFrame(int id, const char* content) {
  return guarded([&] {
    if (!content) throw Error("INVALID_ARGUMENT", "Expected frame content as text");
    return runtime->set_frame(id, content);
  }, false);
}
const char* ReaWeb_GetDiagnostics(int id) {
  static std::string value;
  return guarded([&]() -> const char* { value = runtime->diagnostics(id).dump(); return value.c_str(); }, "{}");
}
const char* ReaWeb_GetLastError() { return last_error.c_str(); }
int ReaWeb_RegisterService(const char* name, const ReaWeb_ServiceCallbacks* callbacks, uint64_t* handle) {
  try { return runtime ? runtime->services().add(name, callbacks, handle) : REAWEB_EXTENSION_UNLOADED; }
  catch (...) { return REAWEB_SERVICE_ERROR; }
}
int ReaWeb_UnregisterService(uint64_t handle) {
  try { return runtime ? runtime->services().remove(handle) : REAWEB_EXTENSION_UNLOADED; }
  catch (...) { return REAWEB_SERVICE_ERROR; }
}
int ReaWeb_SetServiceInput(uint64_t handle, const char* method) {
  try { return runtime ? runtime->services().set_input(handle, method) : REAWEB_EXTENSION_UNLOADED; }
  catch (...) { return REAWEB_SERVICE_ERROR; }
}
int ReaWeb_SetServiceShutdown(uint64_t handle, ReaWeb_ServiceShutdown callback) {
  try { return runtime ? runtime->services().set_shutdown(handle, callback) : REAWEB_EXTENSION_UNLOADED; }
  catch (...) { return REAWEB_SERVICE_ERROR; }
}
int ReaWeb_CompleteServiceCall(uint64_t handle, uint64_t request, const char* json, int status, const char* message) {
  try { return runtime ? runtime->services().complete(handle, request, json, status, message) : REAWEB_EXTENSION_UNLOADED; }
  catch (...) { return REAWEB_SERVICE_ERROR; }
}
int ReaWeb_EmitServiceEvent(uint64_t handle, int window, const char* name, const char* json) {
  try { return runtime ? runtime->services().emit(handle, window, name, json) : REAWEB_EXTENSION_UNLOADED; }
  catch (...) { return REAWEB_SERVICE_ERROR; }
}
template<int Kind> int create_stream(const char* name, const ReaWeb_StreamDesc* desc, uint64_t* handle) {
  try {
    if (!runtime) return REAWEB_EXTENSION_UNLOADED;
    if (desc && desc->size >= sizeof(*desc) && desc->owner && !runtime->services().contains(desc->owner)) return REAWEB_SERVICE_NOT_FOUND;
    return runtime->streams().create(Kind, name, desc, handle);
  }
  catch (...) { return REAWEB_SERVICE_ERROR; }
}
template<int Kind> int publish_stream(uint64_t handle, const void* data, uint32_t bytes, uint64_t sequence, double timestamp) noexcept {
  return runtime ? runtime->streams().publish(Kind, handle, data, bytes, sequence, timestamp) : REAWEB_EXTENSION_UNLOADED;
}
int ReaWeb_CloseStream(uint64_t handle) {
  try { return runtime ? runtime->streams().close(handle) : REAWEB_EXTENSION_UNLOADED; }
  catch (...) { return REAWEB_SERVICE_ERROR; }
}
int ReaWeb_CreateTimer(uint32_t delay, uint32_t interval, uint64_t owner, ReaWeb_TimerCallback callback, void* context, uint64_t* handle) {
  try {
    if (runtime && owner && !runtime->services().contains(owner)) return REAWEB_SERVICE_NOT_FOUND;
    return runtime ? runtime->tasks().timer(delay, interval, owner, callback, context, handle) : REAWEB_EXTENSION_UNLOADED;
  } catch (...) { return REAWEB_SERVICE_ERROR; }
}
int ReaWeb_CancelTimer(uint64_t handle) { return runtime ? runtime->tasks().cancel(handle) : REAWEB_EXTENSION_UNLOADED; }
void* open_vararg(void** args, int count) {
  return reinterpret_cast<void*>(static_cast<intptr_t>(ReaWeb_Open(
    count >= 1 ? static_cast<const char*>(args[0]) : nullptr,
    count >= 2 ? static_cast<const char*>(args[1]) : nullptr,
    count >= 3 ? static_cast<const char*>(args[2]) : nullptr,
    count >= 4 ? static_cast<const bool*>(args[3]) : nullptr)));
}
void* dev_vararg(void** args, int count) {
  return reinterpret_cast<void*>(static_cast<intptr_t>(ReaWeb_OpenDev(count >= 1 ? static_cast<const char*>(args[0]) : nullptr)));
}
void* open_ex_vararg(void** args, int count) {
  return reinterpret_cast<void*>(static_cast<intptr_t>(ReaWeb_OpenEx(
    count >= 1 ? static_cast<const char*>(args[0]) : nullptr,
    count >= 2 ? static_cast<const char*>(args[1]) : nullptr)));
}
template<bool (*Fn)(int)> void* id_vararg(void** args, int count) {
  const auto id = count >= 1 ? static_cast<int>(reinterpret_cast<intptr_t>(args[0])) : 0;
  return reinterpret_cast<void*>(static_cast<intptr_t>(Fn(id)));
}
template<bool (*Fn)(int, const char*)> void* mouse_vararg(void** args, int count) {
  return reinterpret_cast<void*>(static_cast<intptr_t>(Fn(
    count >= 1 ? static_cast<int>(reinterpret_cast<intptr_t>(args[0])) : 0,
    count >= 2 ? static_cast<const char*>(args[1]) : nullptr)));
}
void* error_vararg(void**, int) { return const_cast<char*>(ReaWeb_GetLastError()); }
void* send_vararg(void** args, int count) {
  return reinterpret_cast<void*>(static_cast<intptr_t>(ReaWeb_Send(
    count >= 1 ? static_cast<int>(reinterpret_cast<intptr_t>(args[0])) : 0,
    count >= 2 ? static_cast<const char*>(args[1]) : nullptr)));
}
void* receive_vararg(void** args, int count) {
  return const_cast<char*>(ReaWeb_Receive(count >= 1 ? static_cast<int>(reinterpret_cast<intptr_t>(args[0])) : 0));
}
void* set_frame_vararg(void** args, int count) {
  return reinterpret_cast<void*>(static_cast<intptr_t>(ReaWeb_SetFrame(
    count >= 1 ? static_cast<int>(reinterpret_cast<intptr_t>(args[0])) : 0,
    count >= 2 ? static_cast<const char*>(args[1]) : nullptr)));
}
void* diagnostics_vararg(void** args, int count) {
  return const_cast<char*>(ReaWeb_GetDiagnostics(count >= 1 ? static_cast<int>(reinterpret_cast<intptr_t>(args[0])) : 0));
}
int window_info(HWND window, INT_PTR type) {
  if (!runtime || (type != 0 && type != 1)) return 0;
  return guarded([&] { return runtime->captures_keyboard(window, [](void* parent, void* child) {
    return IsChild(static_cast<HWND>(parent), static_cast<HWND>(child)) != 0;
  }) ? 1 : 0; }, 0);
}
#if defined(__APPLE__) || defined(_WIN32)
accelerator_register_t webview_keys{[](MSG* message, accelerator_register_t*) -> int {
  if (!message || (message->message != WM_KEYDOWN && message->message != WM_KEYUP
#ifdef _WIN32
      && message->message != WM_SYSKEYDOWN && message->message != WM_SYSKEYUP
#endif
      )) return 0;
  if (runtime && guarded([&] { return runtime->routes_shortcuts(message->hwnd, [](void* parent, void* child) {
    return IsChild(static_cast<HWND>(parent), static_cast<HWND>(child)) != 0;
  }); }, false)) {
#ifdef _WIN32
    return -20;
#else
    return -10;
#endif
  }
#ifdef __APPLE__
  const bool modified = (message->lParam & 0xff & ~FVIRTKEY) != 0;
  if (message->wParam == VK_RETURN && !modified) {
    // SWELL's dialog fallback moves unmodified Return to the parent container.
    return window_info(message->hwnd, 0) == 1 ? -10 : 0;
  }
  if (message->wParam != VK_SPACE || !runtime) return 0;
  static HWND space_window = nullptr;
  const bool eligible = guarded([&] { return runtime->captures_keyboard(message->hwnd, [](void* parent, void* child) {
    return IsChild(static_cast<HWND>(parent), static_cast<HWND>(child)) != 0;
  }, true); }, false);
  const bool continuing = space_window == message->hwnd &&
    (message->message == WM_KEYUP || native_key_repeat());
  const bool raw = eligible && (!modified || continuing);
  space_window = raw && message->message == WM_KEYDOWN ? message->hwnd : nullptr;
  // Let opted-in pages decide whether Space edits text before host accelerators.
  return raw ? -10 : 0;
#else
  return 0;
#endif
}, true, nullptr};
#endif
void* grant_native_vararg(void** args, int count) {
  return reinterpret_cast<void*>(static_cast<intptr_t>(count == 2 && ReaWeb_GrantNative(
    static_cast<const char*>(args[0]), static_cast<int>(reinterpret_cast<intptr_t>(args[1])))));
}
void* shortcut_vararg(void** args, int count) {
  return reinterpret_cast<void*>(static_cast<intptr_t>(count >= 2 && ReaWeb_SetShortcutRouting(
    static_cast<int>(reinterpret_cast<intptr_t>(args[0])), args[1] != nullptr)));
}
void* dock_vararg(void** args, int count) {
  if (count < 2) return nullptr;
  return reinterpret_cast<void*>(static_cast<intptr_t>(ReaWeb_SetDocked(
    static_cast<int>(reinterpret_cast<intptr_t>(args[0])), args[1] != nullptr)));
}
void timer() {
  try { runtime->tick(); }
  catch (const std::exception& e) { log_error(e.what()); }
  catch (...) { log_error("Unexpected native exception in timer"); }
}

void add_registration(const std::string& name, void* value) {
  if (!register_api(name.c_str(), value)) throw std::runtime_error("Failed to register " + name);
  registrations.emplace_back(name, value);
}
void add_api(const char* name, void* native, void* vararg, const char* definition) {
  add_registration(std::string("API_") + name, native);
  add_registration(std::string("APIvararg_") + name, vararg);
  add_registration(std::string("APIdef_") + name, const_cast<char*>(definition));
}
void unload() {
  if (register_audio_hook) { register_audio_hook(false, &audio_hook); register_audio_hook = nullptr; }
  for (auto it = registrations.rbegin(); it != registrations.rend(); ++it)
    register_api(("-" + it->first).c_str(), it->second);
  registrations.clear();
  runtime.reset();
  shutdown_native_post_commands(register_api);
  published_native_objects.clear();
  plugin_main_window=nullptr;
  on_plugin_thread=false;
  register_api = nullptr;
  project_in_load_save = nullptr;
  console = nullptr;
}
template<class T> T load(reaper_plugin_info_t* rec, const char* name) {
  auto pointer = rec->GetFunc(name);
  if (!pointer) throw std::runtime_error(std::string("Required REAPER API is missing: ") + name);
  return reinterpret_cast<T>(pointer);
}
}

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE instance, reaper_plugin_info_t* rec) {
  if (!rec) { unload(); return 0; }
  if (rec->caller_version != REAPER_PLUGIN_VERSION || !rec->GetFunc || !rec->Register) return 0;
  register_api = rec->Register;
  plugin_main_window=rec->hwnd_main;
  on_plugin_thread=true;
  try {
    console = load<void (*)(const char*)>(rec, "ShowConsoleMsg");
    auto resource = load<const char* (*)()>(rec, "GetResourcePath");
    add_registration("prefpage", initialize_preferences(instance, fs::u8path(resource()), [](const ExternalSettings& settings) {
#ifdef REAWEB_EXTERNAL_CLIENTS
      if (runtime) runtime->configure_external(settings);
#endif
    }, [](unsigned count) {
      if (runtime) runtime->configure_webviews(count);
    }, [](const DiagnosticSettings& settings) {
      if (runtime) runtime->configure_diagnostics(settings);
    }, [] { if (runtime) runtime->open_diagnostics_folder(); },
    [] { return runtime ? runtime->diagnostic_choices() : std::vector<DiagnosticChoice>{}; },
    [] { return runtime ? runtime->diagnostic_settings() : DiagnosticSettings{}; }));
    auto enum_projects = load<ReaProject* (*)(int, char*, int)>(rec, "EnumProjects");
    project_in_load_save=reinterpret_cast<decltype(project_in_load_save)>(rec->GetFunc("GetCurrentProjectInLoadSave"));
    auto count_selected = load<int (*)(ReaProject*)>(rec, "CountSelectedTracks");
    auto get_selected = load<MediaTrack* (*)(ReaProject*, int)>(rec, "GetSelectedTrack");
    auto valid = load<bool (*)(ReaProject*, void*, const char*)>(rec, "ValidatePtr2");
    auto guid = load<GUID* (*)(MediaTrack*)>(rec, "GetTrackGUID");
    auto update = load<void (*)()>(rec, "UpdateArrange");
    auto changes = load<int (*)(ReaProject*)>(rec, "GetProjectStateChangeCount");
    auto begin_undo = load<void (*)(ReaProject*)>(rec, "Undo_BeginBlock2");
    auto end_undo = load<void (*)(ReaProject*, const char*, int)>(rec, "Undo_EndBlock2");
    auto prevent_refresh = load<void (*)(int)>(rec, "PreventUIRefresh");
    Host host;
    host.native_function = rec->GetFunc;
    host.find_published_native_object=[](int kind,const std::string& id) -> std::shared_ptr<void> {
      if (!on_plugin_thread) return {};
      const auto found=published_native_objects.find({kind,id});
      if (found==published_native_objects.end() || !valid_published_object(kind,found->second.get())) return {};
      return found->second;
    };
    host.take_published_native_object=[](int kind,const std::string& id) -> std::shared_ptr<void> {
      if (!on_plugin_thread || kind!=REAWEB_NATIVE_OWNED_FONT) return {};
      const auto found=published_native_objects.find({kind,id});
      if (found==published_native_objects.end() || found->second.use_count()!=1) return {};
      auto owned=std::move(found->second);
      published_native_objects.erase(found);
      return owned;
    };
    host.create_popup=[]() -> void* { return CreatePopupMenu(); };
    host.destroy_popup=[](void* menu) { DestroyMenu(static_cast<HMENU>(menu)); };
    host.popup_item_count=[](void* menu) { return GetMenuItemCount(static_cast<HMENU>(menu)); };
    host.popup_item=[](void* menu, int index, unsigned int& command, void*& submenu) {
      MENUITEMINFO item{};
      item.cbSize=sizeof(item);
      item.fMask=MIIM_ID | MIIM_SUBMENU;
      if (!GetMenuItemInfo(static_cast<HMENU>(menu),index,TRUE,&item)) return false;
      command=item.wID;
      submenu=item.hSubMenu;
      return true;
    };
    host.own_encoder_dialog = [](void* ptr,std::function<Json()>& read,std::function<void()>& close) {
      auto window=static_cast<HWND>(ptr);
      auto token=std::make_shared<char>(0);
#ifdef _WIN32
      constexpr auto owner=TEXT("ReaWebAPI.EncoderDialog");
#else
      constexpr auto owner="ReaWebAPI.EncoderDialog";
#endif
      auto live=[token,window,owner]{return IsWindow(window) && GetProp(window,owner)==token.get();};
      if (!SetProp(window,owner,token.get())) { DestroyWindow(window); throw Error("WINDOW_UNAVAILABLE","Cannot bind encoder window"); }
      close=[live,window,owner]{ if (live()) {RemoveProp(window,owner); DestroyWindow(window);} };
      read=[live,window]() -> Json {
        if (!live()) throw Error("INVALID_HANDLE","Encoder window closed");
        int size=0;
        SendMessage(window,WM_USER+1024,reinterpret_cast<WPARAM>(&size),0);
        if (size<=0 || size>8192) throw Error("NATIVE_BUFFER_SIZE","Invalid encoder configuration size");
        std::array<unsigned char,8192> buffer{};
        SendMessage(window,WM_USER+1024,0,reinterpret_cast<LPARAM>(buffer.data()));
        return std::vector<unsigned char>(buffer.begin(),buffer.begin()+size);
      };
      ShowWindow(window,SW_SHOW);
    };
    host.native_font = [](const std::string& family,int height,int weight,bool italic) -> void* {
#ifdef _WIN32
      LOGFONTW font{};
      if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,family.c_str(),-1,font.lfFaceName,LF_FACESIZE)) return nullptr;
#else
      LOGFONT font{};
      if (family.size()>=sizeof(font.lfFaceName)) return nullptr;
      std::memcpy(font.lfFaceName,family.c_str(),family.size()+1);
#endif
      font.lfHeight=-height;
      font.lfWeight=weight;
      font.lfItalic=italic;
#ifdef _WIN32
      return CreateFontIndirectW(&font);
#else
      return CreateFontIndirect(&font);
#endif
    };
    host.current_project = [enum_projects] { return enum_projects(-1, nullptr, 0); };
    host.count_selected_tracks = [count_selected](void* p) { return count_selected(static_cast<ReaProject*>(p)); };
    host.get_selected_track = [get_selected](void* p, int i) { return get_selected(static_cast<ReaProject*>(p), i); };
    host.valid_track = [valid](void* p, void* t) { return valid(static_cast<ReaProject*>(p), t, "MediaTrack*"); };
    host.track_guid = [guid](void* t) {
      Guid result{};
      auto source = guid(static_cast<MediaTrack*>(t));
      if (!source) throw Error("STALE_HANDLE", "Track GUID is unavailable");
      static_assert(sizeof(GUID) == sizeof(Guid));
      std::memcpy(result.data(), source, result.size());
      return result;
    };
    host.change_count = [changes](void* project) { return changes(static_cast<ReaProject*>(project)); };
    host.project_generation = [] { return project_generation.load(std::memory_order_relaxed); };
    host.begin_undo = [begin_undo](void* project) { begin_undo(static_cast<ReaProject*>(project)); };
    host.end_undo = [end_undo](void* project, const std::string& label) { end_undo(static_cast<ReaProject*>(project), label.c_str(), -1); };
    host.prevent_refresh = prevent_refresh;
    host.update_arrange = update;
    const auto get_function = rec->GetFunc;
    auto count_tracks = reinterpret_cast<int (*)(ReaProject*)>(get_function("CountTracks"));
    auto get_track = reinterpret_cast<MediaTrack* (*)(ReaProject*, int)>(get_function("GetTrack"));
    if (count_tracks && get_track) {
      host.track_count = [count_tracks, enum_projects] { return count_tracks(enum_projects(-1, nullptr, 0)); };
      host.track_identity = [get_track, enum_projects, guid](int index) {
        auto track = get_track(enum_projects(-1, nullptr, 0), index);
        auto value = track ? guid(track) : nullptr;
        return guid_text(value);
      };
    }
    auto fx_guid = reinterpret_cast<GUID* (*)(MediaTrack*, int)>(get_function("TrackFX_GetFXGUID"));
    auto take_fx_guid = reinterpret_cast<GUID* (*)(MediaItem_Take*, int)>(get_function("TakeFX_GetFXGUID"));
    if (fx_guid && take_fx_guid) host.fx_identity = [fx_guid, take_fx_guid](void* owner, int index, bool take) {
      return guid_text(take ? take_fx_guid(static_cast<MediaItem_Take*>(owner), index)
                            : fx_guid(static_cast<MediaTrack*>(owner), index));
    };
    auto master_track = reinterpret_cast<MediaTrack* (*)(ReaProject*)>(get_function("GetMasterTrack"));
    if (master_track) host.master_by_guid = [master_track, guid](void* project, const std::string& id) -> void* {
      auto* master = master_track(static_cast<ReaProject*>(project));
      return master && guid_text(guid(master)) == id ? master : nullptr;
    };
    auto parse_guid = reinterpret_cast<void (*)(const char*, GUID*)>(get_function("stringToGuid"));
    auto find_take = reinterpret_cast<MediaItem_Take* (*)(ReaProject*, const GUID*)>(get_function("GetMediaItemTakeByGUID"));
    auto take_track = reinterpret_cast<MediaTrack* (*)(MediaItem_Take*)>(get_function("GetMediaItemTake_Track"));
    if (parse_guid && find_take && take_track) host.take_by_guid = [=](void* project, void* track, const std::string& id) -> void* {
      GUID value{};
      parse_guid(id.c_str(), &value);
      auto* take = find_take(static_cast<ReaProject*>(project), &value);
      return take && take_track(take) == track ? take : nullptr;
    };
    host.event_revision = [](const std::string& name) {
      if (name == "track-controls") return controls_revision.load();
      if (name == "track-list") return track_list_revision.load();
      if (name == "transport") return transport_revision.load();
      if (name == "track-selected") return selection_revision.load();
      if (name == "marker-changed") return marker_revision.load();
      if (name == "fx-parameters") return fx_revision.load() + fx_parameter_info_revision.load();
      if (name == "fx-changed") return fx_revision.load();
      return uint64_t{0};
    };
    auto dirty = reinterpret_cast<int (*)(ReaProject*)>(get_function("IsProjectDirty"));
    if (dirty) host.project_save_state = [enum_projects, dirty] {
      char name[32768]{}; auto project = enum_projects(-1, name, sizeof(name));
      std::error_code error;
      auto stamp = fs::last_write_time(fs::u8path(name), error);
      return Json{{"available", !error && name[0] != 0}, {"path", name}, {"dirty", dirty(project) != 0},
        {"stamp", error ? "" : file_time_ticks(stamp.time_since_epoch().count())}, {"serialization", save_revision.load()}};
    };
    auto count_items = reinterpret_cast<int (*)(ReaProject*)>(get_function("CountSelectedMediaItems"));
    auto selected_item = reinterpret_cast<MediaItem* (*)(ReaProject*, int)>(get_function("GetSelectedMediaItem"));
    auto active_take = reinterpret_cast<MediaItem_Take* (*)(MediaItem*)>(get_function("GetActiveTake"));
    auto item_string = reinterpret_cast<bool (*)(MediaItem*, const char*, char*, bool)>(get_function("GetSetMediaItemInfo_String"));
    auto take_string = reinterpret_cast<bool (*)(MediaItem_Take*, const char*, char*, bool)>(get_function("GetSetMediaItemTakeInfo_String"));
    if (count_items && selected_item && active_take && item_string && take_string) {
      host.count_selected_items = [count_items](void* p) { return count_items(static_cast<ReaProject*>(p)); };
      host.item_identity = [=](void* p, int index) -> std::pair<std::string, std::string> {
        auto item = selected_item(static_cast<ReaProject*>(p), index);
        if (!item || !valid(static_cast<ReaProject*>(p), item, "MediaItem*")) return {};
        char item_guid[128]{}, take_guid[128]{};
        if (!item_string(item, "GUID", item_guid, false)) return {};
        if (auto take = active_take(item)) take_string(take, "GUID", take_guid, false);
        return {item_guid, take_guid};
      };
    }
    host.event_snapshot = [get_function](const std::string& name) -> Json {
      if (name == "transportchange") {
        auto state = reinterpret_cast<int (*)()>(get_function("GetPlayState"));
        auto position = reinterpret_cast<double (*)()>(get_function("GetPlayPosition"));
        auto cursor = reinterpret_cast<double (*)()>(get_function("GetCursorPosition"));
        auto tempo = reinterpret_cast<double (*)()>(get_function("Master_GetTempo"));
        if (!state || !position || !cursor || !tempo) return {{"available", false}};
        return {{"available", true}, {"state", state()}, {"position", position()}, {"cursor", cursor()}, {"tempo", tempo()}};
      }
      auto focused = reinterpret_cast<bool (*)(int,int*,int*,int*,int*,int*)>(get_function("GetTouchedOrFocusedFX"));
      if (!focused) return {{"available", false}, {"focused", nullptr}, {"touched", nullptr}};
      auto snapshot = [&](int mode) -> Json {
        int track = -1, item = -1, take = -1, fx = -1, parameter = -1;
        if (!focused(mode, &track, &item, &take, &fx, &parameter)) return nullptr;
        Json value = nullptr;
        if (mode == 0 && parameter >= 0) {
          auto get_track = reinterpret_cast<MediaTrack* (*)(ReaProject*, int)>(get_function("GetTrack"));
          auto master = reinterpret_cast<MediaTrack* (*)(ReaProject*)>(get_function("GetMasterTrack"));
          auto t = track < 0 ? (master ? master(nullptr) : nullptr) : (get_track ? get_track(nullptr, track) : nullptr);
          if (t && item < 0) {
            auto get = reinterpret_cast<double (*)(MediaTrack*,int,int)>(get_function("TrackFX_GetParamNormalized"));
            if (get) value = get(t, fx, parameter);
          } else if (t) {
            auto get_item = reinterpret_cast<MediaItem* (*)(MediaTrack*,int)>(get_function("GetTrackMediaItem"));
            auto get_take = reinterpret_cast<MediaItem_Take* (*)(MediaItem*,int)>(get_function("GetTake"));
            auto get = reinterpret_cast<double (*)(MediaItem_Take*,int,int)>(get_function("TakeFX_GetParamNormalized"));
            auto media = get_item ? get_item(t, item) : nullptr;
            auto source = media && get_take ? get_take(media, take) : nullptr;
            if (source && get) value = get(source, fx, parameter);
          }
        }
        return {{"trackIndex", track}, {"itemIndex", item}, {"takeIndex", take}, {"fxIndex", fx},
          {"parameter", mode == 0 ? Json(parameter) : Json(nullptr)}, {"focused", mode == 1 ? Json(!(parameter & 1)) : Json(nullptr)}, {"value", value}};
      };
      return {{"available", true}, {"focused", snapshot(1)}, {"touched", snapshot(0)}};
    };
    auto add_dock = load<void (*)(HWND, const char*, const char*, bool)>(rec, "DockWindowAddEx");
    auto remove_dock = load<void (*)(HWND)>(rec, "DockWindowRemove");
    auto dock_index = load<int (*)(HWND, bool*)>(rec, "DockIsChildOfDock");
    auto activate_dock = load<void (*)(HWND)>(rec, "DockWindowActivate");
    auto remember_dock = load<void (*)(const char*, int)>(rec, "Dock_UpdateDockID");
    auto refresh_dock = reinterpret_cast<void (*)(HWND)>(rec->GetFunc("DockWindowRefreshForHWND"));
    DockApi dock{rec->hwnd_main,
      // A nonempty Docker label is fixed. Let REAPER read the current HWND title on refresh.
      [add_dock](void* h, const std::string&, const std::string& ident) { add_dock(static_cast<HWND>(h), nullptr, ident.c_str(), true); },
      [remove_dock](void* h) { remove_dock(static_cast<HWND>(h)); },
      [dock_index](void* h) { bool floating = false; return dock_index(static_cast<HWND>(h), &floating); },
      [activate_dock](void* h) { activate_dock(static_cast<HWND>(h)); },
      [remember_dock](const std::string& ident, int index) { remember_dock(ident.c_str(), index); },
      [refresh_dock, dock_index, activate_dock](void* h) {
        auto hwnd = static_cast<HWND>(h);
        if (refresh_dock) refresh_dock(hwnd);
        // Refresh only the selected, visible tab so REAPER also updates its floating Docker caption.
        bool floating = false;
        if (dock_index(hwnd, &floating) >= 0 && floating && IsWindowVisible(hwnd)) activate_dock(hwnd);
      }};
    const auto translate_key = load<int (*)(HWND, MSG*, KbdSectionInfo*)>(rec, "kbd_translateAccelerator");
    const auto main_section = load<KbdSectionInfo* (*)(int)>(rec, "SectionFromUniqueID");
    dock.daw_space = [translate_key, main_section, main = rec->hwnd_main](bool down, bool repeat) {
      MSG message{};
      message.hwnd = main; message.message = down ? WM_KEYDOWN : WM_KEYUP; message.wParam = VK_SPACE;
#ifdef _WIN32
      message.lParam = 1 | (MapVirtualKeyW(VK_SPACE, MAPVK_VK_TO_VSC) << 16) |
        (repeat || !down ? LPARAM(1) << 30 : 0) | (!down ? LPARAM(1) << 31 : 0);
      // The browser owns this unmodified press. Later modifiers must not remap it.
      struct KeyboardState {
        BYTE saved[256]{};
        bool valid = GetKeyboardState(saved) != FALSE;
        KeyboardState() {
          if (!valid) return;
          BYTE state[256]; std::copy(std::begin(saved), std::end(saved), state);
          for (int key : {VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_CONTROL, VK_LCONTROL, VK_RCONTROL,
                          VK_MENU, VK_LMENU, VK_RMENU, VK_LWIN, VK_RWIN}) state[key] &= 0x7f;
          SetKeyboardState(state);
        }
        ~KeyboardState() { if (valid) SetKeyboardState(saved); }
      } keyboard_state;
#else
      (void)repeat;
      message.lParam = FVIRTKEY;
#endif
      if (auto section = main_section(0)) translate_key(main, &message, section);
    };
    dock.daw_shortcut = [translate_key, main_section, main = rec->hwnd_main](const ShortcutKey& key) {
      MSG message{}; message.hwnd = main;
      message.message = key.down ? WM_KEYDOWN : WM_KEYUP; message.wParam = key.key;
#ifdef _WIN32
      const auto scan = MapVirtualKeyW(key.key, MAPVK_VK_TO_VSC_EX);
      message.lParam = 1 | ((scan & 0xff) << 16) | ((scan & 0xff00) ? LPARAM(1) << 24 : 0) |
        (key.repeat || !key.down ? LPARAM(1) << 30 : 0) | (!key.down ? LPARAM(1) << 31 : 0);
      struct Modifiers {
        BYTE saved[256]{}; bool valid = GetKeyboardState(saved) != FALSE;
        explicit Modifiers(int modifiers) {
          if (!valid) return;
          BYTE value[256]; std::copy(std::begin(saved), std::end(saved), value);
          for (int k : {VK_SHIFT,VK_LSHIFT,VK_RSHIFT,VK_CONTROL,VK_LCONTROL,VK_RCONTROL,VK_MENU,VK_LMENU,VK_RMENU,VK_LWIN,VK_RWIN}) value[k] &= 0x7f;
          if (modifiers & 4) value[VK_SHIFT] |= 0x80;
          if (modifiers & 8) value[VK_CONTROL] |= 0x80;
          if (modifiers & 16) value[VK_MENU] |= 0x80;
          if (modifiers & 32) value[VK_LWIN] |= 0x80;
          SetKeyboardState(value);
        }
        ~Modifiers() { if (valid) SetKeyboardState(saved); }
      } modifiers(key.modifiers);
#else
      int modifiers = key.modifiers;
#ifdef __APPLE__
      modifiers = (modifiers & ~(8 | 32)) | ((modifiers & 32) ? FCONTROL : 0) | ((modifiers & 8) ? FLWIN : 0);
#endif
      message.lParam = FVIRTKEY | modifiers;
      const std::map<int, std::pair<char,char>> punctuation{{186,{';',':'}},{187,{'=','+'}},{188,{',','<'}},{189,{'-','_'}},{190,{'.','>'}},{191,{'/','?'}},{192,{'`','~'}},{219,{'[','{'}},{220,{'\\','|'}},{221,{']','}'}},{222,{'\'','"'}}};
      if (auto it = punctuation.find(key.key); it != punctuation.end()) {
        message.wParam = key.character ? key.character : ((modifiers & FSHIFT) ? it->second.second : it->second.first);
        message.lParam = modifiers & ~FSHIFT;
      } else if (key.key >= '0' && key.key <= '9' && key.character && (key.character < '0' || key.character > '9')) {
        message.wParam = key.character;
        message.lParam = modifiers & ~FSHIFT;
      }
#endif
      if (auto section = main_section(0)) translate_key(main, &message, section);
    };
    runtime = std::make_unique<Runtime>(std::move(host), fs::u8path(resource()), log_error, std::move(dock));
    runtime->producers().initialize_track_mixer();
    runtime->schedule_webview_warmup();
    runtime->configure_webviews(idle_webview_preferences());
    runtime->initialize_jsfx(make_jsfx_editor_discovery());
#ifdef REAWEB_EXTERNAL_CLIENTS
    try { runtime->configure_external(external_preferences()); }
    catch (const std::exception& error) { log_error(std::string("External Client: ") + error.what()); }
#endif
    register_audio_hook = reinterpret_cast<int (*)(bool, audio_hook_register_t*)>(rec->GetFunc("Audio_RegHardwareHook"));
    if (register_audio_hook && !register_audio_hook(true, &audio_hook)) register_audio_hook = nullptr;
    add_registration("API_ReaWeb_RegisterService", reinterpret_cast<void*>(ReaWeb_RegisterService));
    add_registration("API_ReaWeb_SetServiceInput", reinterpret_cast<void*>(ReaWeb_SetServiceInput));
    add_registration("API_ReaWeb_SetServiceShutdown", reinterpret_cast<void*>(ReaWeb_SetServiceShutdown));
    add_registration("API_ReaWeb_UnregisterService", reinterpret_cast<void*>(ReaWeb_UnregisterService));
    add_registration("API_ReaWeb_CompleteServiceCall", reinterpret_cast<void*>(ReaWeb_CompleteServiceCall));
    add_registration("API_ReaWeb_EmitServiceEvent", reinterpret_cast<void*>(ReaWeb_EmitServiceEvent));
    const std::pair<const char*, void*> stream_api[] = {
      {"CreateFrameStream", reinterpret_cast<void*>(create_stream<REAWEB_FRAME>)}, {"PublishFrame", reinterpret_cast<void*>(publish_stream<REAWEB_FRAME>)},
      {"CreateAudioStream", reinterpret_cast<void*>(create_stream<REAWEB_AUDIO>)}, {"PublishAudio", reinterpret_cast<void*>(publish_stream<REAWEB_AUDIO>)},
      {"CreateSpectrumStream", reinterpret_cast<void*>(create_stream<REAWEB_SPECTRUM>)}, {"PublishSpectrum", reinterpret_cast<void*>(publish_stream<REAWEB_SPECTRUM>)},
      {"CreateMeterStream", reinterpret_cast<void*>(create_stream<REAWEB_METER>)}, {"PublishMeter", reinterpret_cast<void*>(publish_stream<REAWEB_METER>)},
      {"CreateWaveformStream", reinterpret_cast<void*>(create_stream<REAWEB_WAVEFORM>)}, {"PublishWaveform", reinterpret_cast<void*>(publish_stream<REAWEB_WAVEFORM>)},
      {"CreateBinaryStream", reinterpret_cast<void*>(create_stream<REAWEB_BINARY>)}, {"PublishBinary", reinterpret_cast<void*>(publish_stream<REAWEB_BINARY>)},
      {"CreateMIDIStream", reinterpret_cast<void*>(create_stream<REAWEB_MIDI>)}, {"PublishMIDI", reinterpret_cast<void*>(publish_stream<REAWEB_MIDI>)},
      {"CloseStream", reinterpret_cast<void*>(ReaWeb_CloseStream)}};
    for (const auto& api : stream_api) add_registration(std::string("API_ReaWeb_") + api.first, api.second);
    add_registration("API_ReaWeb_CreateTimer", reinterpret_cast<void*>(ReaWeb_CreateTimer));
    add_registration("API_ReaWeb_CancelTimer", reinterpret_cast<void*>(ReaWeb_CancelTimer));
    add_registration("API_ReaWeb_DeclareSinkTrackHint", reinterpret_cast<void*>(reaweb::declare_sink_track_hint));
    add_registration("API_ReaWeb_PublishNativeObject", reinterpret_cast<void*>(publish_native_object));
    add_registration("API_ReaWeb_DeclareSourceItemContext", reinterpret_cast<void*>(reaweb::declare_source_item_context));
    reaweb::init_managed_midi_endpoints(reinterpret_cast<bool(*)(int,char*,int)>(rec->GetFunc("GetMIDIOutputNameNoAlias")));
    add_registration("API_ReaWeb_SetManagedMidiEndpoint", reinterpret_cast<void*>(reaweb::set_managed_midi_endpoint));
    add_registration("API_ReaWeb_SetManagedMidiEndpointBatch", reinterpret_cast<void*>(reaweb::set_managed_midi_endpoint_batch));
    add_registration("API_ReaWeb_ReplaceManagedMidiEndpointBatch", reinterpret_cast<void*>(reaweb::replace_managed_midi_endpoint_batch));
    add_registration("API_ReaWeb_ApplyManagedMidiEndpointTopology", reinterpret_cast<void*>(reaweb::apply_managed_midi_endpoint_topology));
    add_registration("API_ReaWeb_PrepareManagedMidiEndpointTopology", reinterpret_cast<void*>(reaweb::prepare_managed_midi_endpoint_topology));
    add_registration("API_ReaWeb_ConfirmManagedMidiEndpointTopology", reinterpret_cast<void*>(reaweb::confirm_managed_midi_endpoint_topology));
    add_registration("API_ReaWeb_FinishManagedMidiEndpointTopology", reinterpret_cast<void*>(reaweb::finish_managed_midi_endpoint_topology));
    add_registration("API_ReaWeb_SetManagedMidiEndpointInstance", reinterpret_cast<void*>(reaweb::set_managed_midi_endpoint_instance));
    add_registration("API_ReaWeb_PrepareManagedMidiEndpointTopologyForInstance", reinterpret_cast<void*>(reaweb::prepare_managed_midi_endpoint_topology_for_instance));
    add_registration("API_ReaWeb_ReplaceManagedMidiEndpointBatchForInstance", reinterpret_cast<void*>(reaweb::replace_managed_midi_endpoint_batch_for_instance));
    add_registration("API_ReaWeb_ApplyManagedMidiEndpointTopologyForInstance", reinterpret_cast<void*>(reaweb::apply_managed_midi_endpoint_topology_for_instance));
    add_registration("API_ReaWeb_DeclareSourceSlices", reinterpret_cast<void*>(reaweb::declare_source_slices));
    add_registration("API_ReaWeb_DeclareSourceMidiPreview", reinterpret_cast<void*>(reaweb::declare_source_midi_preview));
    // ReaScript marshals optional bool* inputs; const bool* is treated as an opaque pointer.
    add_api("ReaWeb_Open", reinterpret_cast<void*>(ReaWeb_Open), reinterpret_cast<void*>(open_vararg),
      "int\0const char*,const char*,const char*,bool*\0path,instanceKeyInOptional,idInOptional,multipleInOptional\0Open local HTML with full Native access by default. Relative paths resolve under resource/Scripts. An instanceKey reuses and focuses its window, optionally scoped by id. Omit the key or set multiple=true to create a new window. Returns a window id, or 0 on failure.\0");
    add_api("ReaWeb_Close", reinterpret_cast<void*>(ReaWeb_Close), reinterpret_cast<void*>(id_vararg<ReaWeb_Close>),
      "bool\0int\0windowId\0Close a ReaWebAPI window.\0");
    add_api("ReaWeb_OpenEx", reinterpret_cast<void*>(ReaWeb_OpenEx), reinterpret_cast<void*>(open_ex_vararg),
      "int\0const char*,const char*\0path,optionsJson\0Open local HTML with JSON options: instanceKey, id, multiple, hidden, frameless, resizable, transparent, layer, mouseMode, mouseRegions, dawKeyboard, videoHighRefreshRate, crossOriginIsolation. Creation options do not reconfigure reused windows. Returns a window id, or 0 on failure.\0");
    add_api("ReaWeb_GrantNative", reinterpret_cast<void*>(ReaWeb_GrantNative), reinterpret_cast<void*>(grant_native_vararg),
      "bool\0const char*,int\0path,access\0Override the default Native access for a local HTML entry until REAPER exits. Access bits: read 1, write 2, run 4, project-state read 8, host UI 16, joystick 32, local media snapshots 64, hardware MIDI notes 128, host actions 256, shared devices and settings 512, project file I/O 1024, shared script and render diagnostics 2048, host file paths and decoders 4096, full MIDI messages 8192, shared extension namespaces and configuration strings 16384. Zero disables Native access. Use 32767 to restore defaults.\0");
    add_api("ReaWeb_SetShortcutRouting", reinterpret_cast<void*>(ReaWeb_SetShortcutRouting), reinterpret_cast<void*>(shortcut_vararg),
      "bool\0int,bool\0windowId,enabled\0Route non-editing keyboard input to REAPER Main shortcuts. Defaults off. Returns the enabled state, false on disable or error.\0");
    add_api("ReaWeb_SetMouseMode", reinterpret_cast<void*>(ReaWeb_SetMouseMode), reinterpret_cast<void*>(mouse_vararg<ReaWeb_SetMouseMode>),
      "bool\0int,const char*\0windowId,mode\0Set normal, passthrough or regions mouse policy. Returns false on error. See ReaWeb_GetLastError.\0");
    add_api("ReaWeb_SetMouseRegions", reinterpret_cast<void*>(ReaWeb_SetMouseRegions), reinterpret_cast<void*>(mouse_vararg<ReaWeb_SetMouseRegions>),
      "bool\0int,const char*\0windowId,regionsJson\0Replace mouse regions with a JSON rectangle array in viewport CSS pixels. Returns false on error.\0");
    add_api("ReaWeb_Show", reinterpret_cast<void*>(ReaWeb_Show), reinterpret_cast<void*>(id_vararg<ReaWeb_Show>),
      "bool\0int\0windowId\0Show a ReaWebAPI window without forcing focus. Returns false for an invalid or closed id.\0");
    add_api("ReaWeb_IsOpen", reinterpret_cast<void*>(ReaWeb_IsOpen), reinterpret_cast<void*>(id_vararg<ReaWeb_IsOpen>),
      "bool\0int\0windowId\0Return whether the window is open or initializing.\0");
    add_api("ReaWeb_DevTools", reinterpret_cast<void*>(ReaWeb_DevTools), reinterpret_cast<void*>(id_vararg<ReaWeb_DevTools>),
      "bool\0int\0windowId\0Request showing DevTools. Returns false when native Inspector controls are unavailable.\0");
    add_api("ReaWeb_GetLastError", reinterpret_cast<void*>(ReaWeb_GetLastError), reinterpret_cast<void*>(error_vararg),
      "const char*\0\0\0Return the last runtime error. Async initialization errors are also printed to the REAPER console.\0");
    add_api("ReaWeb_SetDocked", reinterpret_cast<void*>(ReaWeb_SetDocked), reinterpret_cast<void*>(dock_vararg),
      "bool\0int,bool\0windowId,docked\0Dock or float the window. Returns the resulting docked state.\0");
    add_api("ReaWeb_IsDocked", reinterpret_cast<void*>(ReaWeb_IsDocked), reinterpret_cast<void*>(id_vararg<ReaWeb_IsDocked>),
      "bool\0int\0windowId\0Return whether the window belongs to a REAPER Docker.\0");
    add_api("ReaWeb_IsReady", reinterpret_cast<void*>(ReaWeb_IsReady), reinterpret_cast<void*>(id_vararg<ReaWeb_IsReady>),
      "bool\0int\0windowId\0Return whether the current document completed its bridge handshake.\0");
    add_api("ReaWeb_Focus", reinterpret_cast<void*>(ReaWeb_Focus), reinterpret_cast<void*>(id_vararg<ReaWeb_Focus>),
      "bool\0int\0windowId\0Activate the Docker tab or floating window and focus its WebView.\0");
    add_api("ReaWeb_GetDiagnostics", reinterpret_cast<void*>(ReaWeb_GetDiagnostics), reinterpret_cast<void*>(diagnostics_vararg),
      "const char*\0int\0windowId\0Return JSON diagnostics for the window, or an empty object on error.\0");
    add_api("ReaWeb_Send", reinterpret_cast<void*>(ReaWeb_Send), reinterpret_cast<void*>(send_vararg),
      "bool\0int,const char*\0windowId,message\0Queue UTF-8 text for the ready document's message event. Returns true when accepted. Limit 1 MiB, no NUL.\0");
    add_api("ReaWeb_Receive", reinterpret_cast<void*>(ReaWeb_Receive), reinterpret_cast<void*>(receive_vararg),
      "const char*\0int\0windowId\0Pop the next WebView message without blocking. Empty queue or error returns an empty string.\0");
    add_api("ReaWeb_SetFrame", reinterpret_cast<void*>(ReaWeb_SetFrame), reinterpret_cast<void*>(set_frame_vararg),
      "bool\0int,const char*\0windowId,content\0Replace the JSON content the page shows on the next frame. Overwritten, never queued. Limit 1 MiB, no NUL.\0");
    add_api("ReaWeb_OpenDev", reinterpret_cast<void*>(ReaWeb_OpenDev), reinterpret_cast<void*>(dev_vararg),
      "int\0const char*\0url\0Open an explicitly trusted loopback HTTP development server.\0");
    add_registration("hwnd_info", reinterpret_cast<void*>(window_info));
#if defined(__APPLE__) || defined(_WIN32)
    add_registration("accelerator", &webview_keys);
#endif
    add_registration("projectconfig", &project_events);
    add_registration("hookcommand", reinterpret_cast<void*>(+[](int command,int) -> bool {
      if ((command!=40026 && command!=40022) || !runtime) return false;
      try { return runtime->handle_project_save_action(command); }
      catch (const std::exception& error) { log_error(error.what()); return true; }
    }));
    add_registration("csurf_inst", &event_surface);
    add_registration("timer", reinterpret_cast<void*>(timer));
    return 1;
  } catch (const std::exception& e) { log_error(e.what()); unload(); return 0; }
}
