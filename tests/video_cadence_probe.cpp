// Opt-in observation of REAPER's final-frame cache, not compositor presentation.
#include "core/core.hpp"
#include "video_reference/fingerprint.hpp"
#include "video_reference_builds.hpp"
#include "video/scheduler.hpp"
#define WDL_ALLOW_UNSIGNED_DEFAULT_CHAR
#include <reaper_plugin.h>
#include <wdltypes.h>
#include <video_frame.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <link.h>
#endif

namespace {
namespace fs = std::filesystem;
const reaweb::VideoBuild* build = nullptr;
struct Module { unsigned char* base = nullptr; fs::path path; };
Module find_module() {
  Module found;
#ifdef _WIN32
  const auto handle = GetModuleHandleW(L"reaper_video.dll");
  wchar_t path[32768]{};
  if (handle && GetModuleFileNameW(handle, path, 32768)) {
    found.base = reinterpret_cast<unsigned char*>(handle); found.path = path;
  }
#elif defined(__APPLE__)
  for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
    const char* path = _dyld_get_image_name(i);
    if (path && fs::path(path).filename() == "reaper_video.dylib") {
      found.base = reinterpret_cast<unsigned char*>(const_cast<mach_header*>(_dyld_get_image_header(i)));
      found.path = fs::u8path(path); break;
    }
  }
#else
  dl_iterate_phdr([](dl_phdr_info* image, size_t, void* context) {
    if (image->dlpi_name && fs::path(image->dlpi_name).filename() == "reaper_video.so") {
      auto& found = *static_cast<Module*>(context);
      found.base = reinterpret_cast<unsigned char*>(image->dlpi_addr); found.path = fs::u8path(image->dlpi_name); return 1;
    }
    return 0;
  }, &found);
#endif
  return found;
}
std::unique_ptr<reaweb::VideoScheduler> scheduler;
const char* (*get_state)(const char*, const char*);
void (*set_state)(const char*, const char*, const char*, bool);
double (*clock_seconds)();
double (*write_position)(void*);
double (*output_latency)();
Module module;
bool active = false, has_frame = false, prepared = false;
double begin = 0, last_time = 0;
double previous_tick = 0, max_tick_gap = 0;
reaweb::Json gaps = reaweb::Json::array();
reaweb::Json timing = reaweb::Json::array();
uint64_t samples = 0, changes = 0;
std::set<int> ids;
std::string error;

bool verify_module() {
  build = nullptr;
  module = find_module();
  if (!module.base) return false;
  std::ifstream input(module.path, std::ios::binary | std::ios::ate);
  if (!input) return false;
  const auto length = input.tellg();
  if (length <= 0 || length > 64 * 1024 * 1024) return false;
  std::vector<unsigned char> bytes(static_cast<size_t>(length));
  input.seekg(0); input.read(reinterpret_cast<char*>(bytes.data()), bytes.size());
  if (input) build = reaweb::find_video_build(reaweb::video_module_fingerprint(std::move(bytes)));
  return build != nullptr;
}
reaweb::Json snapshot() {
  const auto loaded = find_module();
  if (!prepared || loaded.base != module.base || loaded.path != module.path) return {{"error", "VIDEO_HOST_UNSUPPORTED"}};
  IVideoFrame* frame = nullptr;
  std::memcpy(&frame, module.base + build->processed, sizeof(frame));
  if (!frame) std::memcpy(&frame, module.base + build->frame, sizeof(frame));
  if (!frame) return {{"error", "NO_FRAME"}};
  const int host_format = frame->get_fmt();
  frame->AddRef();
  frame = reinterpret_cast<IVideoFrame*(*)(IVideoFrame*, bool, int, void**, const char*)>(module.base + build->transform)
    (frame, false, 0x52474241, nullptr, nullptr);
  if (!frame) return {{"error", "NO_RGBA_FRAME"}};
  const int width = frame->get_w(), height = frame->get_h(), stride = frame->get_rowspan();
  const auto* pixels = reinterpret_cast<const unsigned char*>(frame->get_bits());
  reaweb::Json result{{"error", "INVALID_FRAME"}};
  if (pixels && frame->get_fmt() == 0x52474241 && width > 0 && height > 0 && width <= 8192 && height <= 8192 && stride >= width * 4) {
    uint32_t hash = 2166136261u;
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
      const auto* pixel = pixels + size_t(y) * stride + x * 4;
      for (int channel : {2, 1, 0}) hash = (hash ^ pixel[channel]) * 16777619u;
    }
    result = {{"width", width}, {"height", height}, {"position", frame->time_start}, {"rgbHash", hash},
              {"hostFourCC", host_format}};
  }
  frame->Release();
  return result;
}
void tick() {
  const auto value = get_state("CadenceProbe", "request");
  const std::string command = value ? value : "";
  if (command == "prepare") {
    active = false;
    prepared = verify_module();
    set_state("CadenceProbe", "prepared", prepared ? "1" : "0", false);
    set_state("CadenceProbe", "request", "", false);
  } else if (command == "snapshot") {
    const auto result = snapshot();
    set_state("CadenceProbe", "snapshot", result.dump().c_str(), false);
    set_state("CadenceProbe", "request", "", false);
  } else if (command == "start") {
    set_state("CadenceProbe", "request", "", false);
    set_state("CadenceProbe", "result", "", false);
    begin = clock_seconds(); samples = changes = 0; has_frame = false; ids.clear(); error.clear();
    previous_tick = max_tick_gap = 0; gaps = timing = reaweb::Json::array();
    const auto loaded = find_module();
    active = prepared && loaded.base == module.base && loaded.path == module.path;
    if (!active) error = "VIDEO_HOST_UNSUPPORTED";
  } else if (command == "stop") {
    active = false;
    const double elapsed = std::max(0.0, clock_seconds() - begin);
    reaweb::Json result{{"seconds", elapsed}, {"samples", samples}, {"changedFrames", changes},
      {"uniqueIds", ids.size()}, {"frameIds", ids}, {"frameFPS", elapsed > 0 ? changes / elapsed : 0},
      {"maxTickGapMs", max_tick_gap * 1000}, {"tickGaps", gaps}, {"timing", timing}};
    if (!error.empty()) result["error"] = error;
    set_state("CadenceProbe", "result", result.dump().c_str(), false);
    set_state("CadenceProbe", "request", "", false);
  }
  if (!active) return;
  const double now = clock_seconds();
  if (previous_tick) {
    const double gap = now - previous_tick;
    max_tick_gap = std::max(max_tick_gap, gap);
    if (gap > 0.025 && gaps.size() < 1024) gaps.push_back({now - begin, gap * 1000});
  }
  previous_tick = now;
  const auto loaded = find_module();
  if (loaded.base != module.base || loaded.path != module.path) {
    active = false; error = "VIDEO_MODULE_CHANGED"; return;
  }
  ++samples;
  IVideoFrame* frame = nullptr;
  std::memcpy(&frame, module.base + build->processed, sizeof(frame));
  if (!frame) std::memcpy(&frame, module.base + build->frame, sizeof(frame));
  if (!frame || !std::isfinite(frame->time_start) || (has_frame && frame->time_start == last_time)) return;
  last_time = frame->time_start; has_frame = true; ++changes;
  if (write_position && output_latency && timing.size() < 128) {
    int64_t index = 0;
    std::memcpy(&index, module.base + build->frame_index, sizeof(index));
    timing.push_back({write_position(nullptr), output_latency(), last_time, index});
  }
  if (frame->get_w() < 1280 || frame->get_h() < 720) return;
  const int format = frame->get_fmt(), stride = frame->get_rowspan();
  const int bytes_per_pixel = format == 0x52474241 ? 4 : format == 0x59563132 ? 1 : format == 0x59555932 ? 2 : 0;
  const auto* bits = reinterpret_cast<const unsigned char*>(frame->get_bits());
  if (!bits || !bytes_per_pixel || stride < 1280 * bytes_per_pixel || stride > 262144) return;
  int id = 0;
  for (int i = 0; i < 12; ++i)
    if (bits[24 * stride + (24 + i * 20) * bytes_per_pixel] > 128) id |= 1 << i;
  ids.insert(id);
}
}

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE, reaper_plugin_info_t* rec) {
  if (!rec) {
    if (scheduler) { scheduler->stop(); scheduler.reset(); }
    active = false;
    if (set_state) set_state("CadenceProbe", "available", "", false);
    return 0;
  }
  const char* opt_in = std::getenv("REAWEB_CADENCE_PROBE");
  if (!opt_in || std::strcmp(opt_in, "1") || rec->caller_version != REAPER_PLUGIN_VERSION) return 0;
  get_state = reinterpret_cast<decltype(get_state)>(rec->GetFunc("GetExtState"));
  set_state = reinterpret_cast<decltype(set_state)>(rec->GetFunc("SetExtState"));
  clock_seconds = reinterpret_cast<decltype(clock_seconds)>(rec->GetFunc("time_precise"));
  write_position = reinterpret_cast<decltype(write_position)>(rec->GetFunc("GetPlayPosition2Ex"));
  output_latency = reinterpret_cast<decltype(output_latency)>(rec->GetFunc("GetOutputLatency"));
  if (!get_state || !set_state || !clock_seconds) return 0;
  try {
    scheduler = reaweb::make_video_scheduler(); scheduler->start(tick);
    set_state("CadenceProbe", "available", "1", false);
    return 1;
  } catch (...) { scheduler.reset(); return 0; }
}
