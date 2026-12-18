#pragma once
#include "core/core.hpp"
#include "public/reaweb_pcm_sink.h"
#include "public/reaweb_pcm_source.h"
#include "public/reaweb_midi_endpoint.h"
#include <chrono>
#include <optional>
#include <tuple>

class PCM_source;

namespace reaweb {
constexpr int native_host_files = 4096;
constexpr int native_midi_messages = 8192;
constexpr int native_shared_state = 16384;
constexpr int native_buffer_capacity = 65536;
constexpr int native_bulk_buffer_capacity = 1024*1024;
constexpr size_t native_document_buffer_budget = 16*1024*1024;
constexpr unsigned native_task_call_limit = 2048;
constexpr size_t native_video_section_limit = 16;
constexpr int native_bitmap_extent = 1024;

struct NativeTask;
void check_document_buffer_budget(const NativeTask&, const std::vector<char>* replacement, size_t bytes);
bool matching_rex_decoder(PCM_source&,PCM_source&);
std::optional<bool> query_video_audio_only(PCM_source&);
struct NativeRegistration {
  std::string type, name;
  void* address = nullptr;
  std::shared_ptr<std::vector<char>> buffer;
  std::shared_ptr<void> native_export;
  uint64_t needbig_order=0;
  bool needbig_native_storage=false;
  std::function<void*()> drawing_surface;
  std::function<void*()> bitmap_storage;
  std::function<Json()> read;
  std::function<Json(const Json&)> update_preview;
  std::function<Json(const Json&)> retime_preview;
  std::function<Json(const Json&)> append_preview_tempo;
  std::function<Json(const Json&)> seek_preview_project;
  std::function<Json(NativeTask&,const std::string&,const Json&)> update_midi_release;
  std::function<Json(NativeTask&)> retry_media_move;
  std::function<Json(NativeTask&,const std::string&,const Json&)> midi_write;
  std::function<Json(NativeTask&)> step_peak_scan;
  std::string peak_scan_source,peak_scan_bitmap;
  std::function<void()> close;
  ~NativeRegistration() { if (close) close(); }
};
struct NativeMidiAttachment {
  void* project;
  std::function<bool()> release;
  std::function<bool()> release_for_save;
  std::function<bool()> attached;
};
struct NativeHandles {
  NativeHandles() = default;
  NativeHandles(const NativeHandles&) = delete;
  NativeHandles& operator=(const NativeHandles&) = delete;
  void (*ui_refresh)(int) = nullptr;
  int64_t ui_refresh_depth = 0;
  inline static size_t ui_refresh_documents = 0;
  void finish_edits() {
    deferred_sorts.clear();
    borrowed_peak_builds.clear();
    if (ui_refresh_depth) {
      ui_refresh_depth=0;
      if (!--ui_refresh_documents) ui_refresh(-1);
    }
  }
  ~NativeHandles() { finish_edits(); }
  struct Object { void* address; std::string type, identity; std::string parent; int revision = 0; unsigned depth = 0; int fx_index = 0; std::string fx_guid; std::string project_token; int channels=0, prepared_frames=-1, requested_frames=0; double* prepared=nullptr; double resample_ratio=1; bool resample_feed_input=false, resample_managed=false; std::function<bool()> window_alive; uint64_t bitmap_reserved_pixels=0; bool system_bitmap=false; std::string pitch_input_buffer; };
  std::vector<std::vector<char>> encoder_configs;
  fs::path app_root;
  std::string state_namespace;
  std::map<std::string, std::shared_ptr<void>> resources;
  std::map<std::string, std::shared_ptr<void>> deferred_sorts;
  std::map<std::string, std::shared_ptr<void>> borrowed_peak_builds;
  std::map<std::string, std::shared_ptr<NativeRegistration>> registrations;
  uint64_t needbig_sequence=0;
  std::map<std::string, std::shared_ptr<NativeMidiAttachment>> midi_attachments;
  void release_midi_for_save(void* project);
  std::map<std::string, Object> objects;
  std::map<std::tuple<void*, std::string, std::string>, std::string> tokens;
};

struct NativeTask {
  Host& host;
  NativeHandles& handles;
  void* project;
  int access;
  std::function<bool()> cancelled;
  unsigned calls = 0;
  std::string api;
  double init_ms = 0;
  std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max();
  std::chrono::steady_clock::duration dsp_read_allowance = std::chrono::milliseconds(50);
  std::function<void()> notify_interaction;
  std::function<void(bool, const std::string&, int)> undo_block;
  std::function<void(const std::string&, void*)> check_undo_scope;
  std::function<void(bool,const std::function<void(void*)>&,bool)> dock_window;
  std::function<void*()> own_window;
  std::function<bool(void*,const std::function<void()>&)> select_project;
  std::function<void(std::shared_ptr<NativeMidiAttachment>)> defer_midi_cleanup;
  std::function<void()> prepare_midi_save;
  std::function<bool(std::function<void()>)> submit_file_job;
  bool project_switched = false;
  bool load_save_query_only = false;
  unsigned project_selections = 0;
  using SortComparator = std::function<int(const unsigned char*, const unsigned char*, size_t)>;
  const SortComparator* sort_comparator = nullptr;
  uint64_t bitmap_allocation_host_pixels = 0;
  uint64_t bitmap_clear_host_pixels = 0;
  uint64_t thick_line_host_pixels = 0;
  uint64_t thick_line_copy_pixels = 0;
  template<class F> decltype(auto) interact(F&& operation) {
    if (auto notify=std::move(notify_interaction)) notify();
    using Clock=std::chrono::steady_clock;
    struct Budget {
      Clock::time_point& deadline;
      Clock::time_point start=Clock::now();
      ~Budget() {
        auto excess=Clock::now()-start-std::chrono::milliseconds(1);
        if (excess>Clock::duration::zero() && deadline!=Clock::time_point::max()) deadline+=excess;
      }
    } budget{deadline};
    return operation();
  }
  void check() const;
  bool validate_encoder_config(const std::vector<char>& data, bool published = false, bool extension_query = false) const;
  Json describe(const std::string& name, bool run = false);
  Json call(const std::string& name, const Json& args, bool run);
  Json handle(void* address, const std::string& type);
  void* resolve(const Json& value, const std::string& type);
};

Json native_run(NativeTask& task, const std::string& source, const Json& input);
Json save_project_media(NativeTask&,const fs::path&,const Json&,void*);
const std::vector<const char*>& native_script_names();
bool is_native_script_name(const std::string& name);
Json native_registration(NativeTask&, const Json&, const Json&, void*);
double native_preview_tempo(const Json& value);
void* published_native_object(NativeTask&,const Json&,int,const char*);
std::shared_ptr<void> retain_published_native_object(NativeTask&,const Json&,int,const char*);
Json native_theme_font(const void*);
void set_native_font_dependency(NativeTask&,const Json&,std::shared_ptr<void>);
std::string native_shared_identifier(NativeTask&,const Json&);
void tick_native_registrations(Host& host);
void invalidate_native_project_file_references(void* project);
void shutdown_native_post_commands(int (*registration)(const char*,void*));
void tick_native_source_auditions();
void init_managed_midi_endpoints(bool (*output_name)(int,char*,int));
int set_managed_midi_endpoint(const char* id,std::uint32_t generation,int output,int channel,const char* name) noexcept;
int set_managed_midi_endpoint_batch(const char* id,const ReaWeb_MidiEndpointChange* changes,int count) noexcept;
int replace_managed_midi_endpoint_batch(const char* id,const ReaWeb_MidiEndpointReplacement* replacements,int count) noexcept;
int apply_managed_midi_endpoint_topology(const char* id,const ReaWeb_MidiEndpointReplacement* changes,int count) noexcept;
int prepare_managed_midi_endpoint_topology(const char*,const ReaWeb_MidiEndpointReplacement*,int,int,std::uint64_t*) noexcept;
int confirm_managed_midi_endpoint_topology(std::uint64_t,int,const std::uint8_t*,int) noexcept;
int finish_managed_midi_endpoint_topology(std::uint64_t,int,ReaWeb_MidiEndpointTopologyResult*) noexcept;
int set_managed_midi_endpoint_instance(const char*,int,std::uint64_t,std::uint64_t) noexcept;
int prepare_managed_midi_endpoint_topology_for_instance(const char*,const ReaWeb_MidiEndpointReplacement*,int,
    std::uint64_t,int,std::uint64_t*) noexcept;
int replace_managed_midi_endpoint_batch_for_instance(const char*,const ReaWeb_MidiEndpointReplacement*,int,std::uint64_t) noexcept;
int apply_managed_midi_endpoint_topology_for_instance(const char*,const ReaWeb_MidiEndpointReplacement*,int,std::uint64_t) noexcept;
Json manage_midi_note_release(NativeTask&,const Json&);
Json reconnect_midi_group(NativeTask&,const Json&);
Json native_peak_adapter(NativeTask&, const Json&, const Json&, void*);
Json native_menu_adapter(NativeTask&, const Json&, const Json&, void*);
Json native_menu_snapshot(NativeTask&, const Json&);
int declare_sink_track_hint(void*, int);
int declare_source_item_context(void*, int);
int declare_source_slices(void*, int);
int declare_source_midi_preview(void*, int);
}
