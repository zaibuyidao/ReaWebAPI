#pragma once
#include <nlohmann/json.hpp>
#include <array>
#include <filesystem>
#include <functional>
#include <deque>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>

namespace reaweb {
using Json = nlohmann::json;
using Guid = std::array<unsigned char, 16>;
namespace fs = std::filesystem;
inline constexpr size_t message_limit = 64 * 1024 * 1024;
inline constexpr size_t value_limit = 16 * 1024 * 1024;
inline constexpr size_t host_message_limit = 1024 * 1024;
inline constexpr size_t host_queue_limit = 256;
inline constexpr size_t host_queue_bytes = value_limit;

struct Error : std::runtime_error {
  std::string code;
  Json details = nullptr;
  Error(std::string code, const std::string& message, Json details = nullptr)
    : std::runtime_error(message), code(std::move(code)), details(std::move(details)) {}
};

struct Host {
  std::function<void*(const char*)> native_function;
  std::function<void*(const std::string&,int,int,bool)> native_font;
  std::function<void(void*,std::function<Json()>&,std::function<void()>&)> own_encoder_dialog;
  std::function<void*()> create_popup;
  std::function<void(void*)> destroy_popup;
  std::function<int(void*)> popup_item_count;
  std::function<bool(void*, int, unsigned int&, void*&)> popup_item;
  std::function<std::shared_ptr<void>(int,const std::string&)> find_published_native_object;
  std::function<std::shared_ptr<void>(int,const std::string&)> take_published_native_object;
  std::function<void*()> current_project;
  std::function<int(void*)> count_selected_tracks;
  std::function<void*(void*, int)> get_selected_track;
  std::function<bool(void*, void*)> valid_track;
  std::function<Guid(void*)> track_guid;
  std::function<int(void*)> change_count;
  std::function<uint64_t()> project_generation;
  std::function<void(void*)> begin_undo;
  std::function<void(void*, const std::string&)> end_undo;
  std::function<void(int)> prevent_refresh;
  std::function<void()> update_arrange;
  std::function<int(void*)> count_selected_items;
  std::function<std::pair<std::string, std::string>(void*, int)> item_identity;
  std::function<Json(const std::string&)> event_snapshot;
  std::function<int()> track_count;
  std::function<std::string(int)> track_identity;
  std::function<std::string(void*, int, bool)> fx_identity;
  std::function<void*(void*, const std::string&)> master_by_guid;
  std::function<void*(void*, void*, const std::string&)> take_by_guid;
  std::function<uint64_t(const std::string&)> event_revision;
  std::function<Json()> project_save_state;
};

bool has_html_extension(const fs::path& path);
fs::path resolve_html(const fs::path& base, const std::string& input);
std::string host_version(const Host& host);
Json project_summary(const Host& host);
std::string file_uri(const fs::path& path);
bool same_document(const std::string& uri, const std::string& entry);
std::string validate_dev_url(const std::string& url);
void validate_external_url(const std::string& url);
Json encode_binary(const char* data, size_t size);
std::string decode_binary(const Json& value);
Json parse_request(const std::string& message);
Json error_response(const Json& request, const std::string& code, const std::string& message, Json details = nullptr);

class Bridge {
public:
  struct Controls {
    std::function<int(const std::string&)> open;
    std::function<void()> close;
    std::function<void()> devtools;
    std::function<bool(bool)> set_docked;
    std::function<bool()> is_docked;
    std::function<Json(const std::string&, const Json&)> host_call;
    std::function<uint64_t()> project_epoch;
  };
  Bridge(Host& host, Controls controls);
  ~Bridge();
  void validate_managed_call(const std::string& method);
  Json dispatch(const std::string& message);
  Json dispatch_request(const Json& request);
private:
  struct Method { size_t min_args, max_args; std::function<Json(const Json&)> invoke; };
  Controls controls_;
  Host& host_;
  void* project_ = nullptr;
  std::map<std::string, Method> methods_;
  void add_runtime_calls();
  void* audio_track(const Json& reference);
  void add(const std::string& name, size_t min, size_t max, std::function<Json(const Json&)> fn);
};
}
