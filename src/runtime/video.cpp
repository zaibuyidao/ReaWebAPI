#include "runtime/video.hpp"
#include "video/pixels.hpp"
#include "video/position_clock.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <tuple>

namespace reaweb {
namespace {
using Clock = std::chrono::steady_clock;
template<class F> F function(const Host& host, const char* name) {
  return reinterpret_cast<F>(host.native_function ? host.native_function(name) : nullptr);
}
double seconds() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
int option(const Json& options, const char* name, int fallback, int maximum) {
  const auto v = options.value(name, Json(fallback));
  if (!v.is_number_integer() || v.get<double>() < 1 || v.get<double>() > maximum)
    throw Error("INVALID_ARGUMENT", std::string(name) + " is outside the supported video range");
  return v.get<int>();
}
Json color_conversion(VideoColorConversion value) {
  return value == VideoColorConversion::reaper_neon ? Json("reaper-neon") :
    value == VideoColorConversion::reaper_sse ? Json("reaper-sse") :
    value == VideoColorConversion::reaper_directdraw ? Json("reaper-directdraw") : Json();
}
Json color_matrix(int matrix) {
  return matrix == 0 ? Json("bt601") : matrix == 1 ? Json("bt709") : matrix == 2 ? Json("bt2020") : Json();
}
Json host_format(VideoHostFormat format) {
  switch (format) {
    case VideoHostFormat::rgba: return "RGBA";
    case VideoHostFormat::yv12: return "YV12";
    case VideoHostFormat::yuy2: return "YUY2";
    default: return nullptr;
  }
}
std::optional<int32_t> video_setting(const Host& host, const char* key, void* project = nullptr) {
  int size = 0;
  const void* ptr = nullptr;
  if (project) {
    // REAPER warns when get_config_var is used for project-local settings.
    const auto offset = function<int(*)(const char*, int*)>(host, "projectconfig_var_getoffs");
    const auto addr = function<void*(*)(void*, int)>(host, "projectconfig_var_addr");
    const int index = offset ? offset(key, &size) : -1;
    if (!addr || index < 0 || size != sizeof(int32_t)) return {};
    ptr = addr(project, index);
  } else {
    const auto get = function<void*(*)(const char*, int*)>(host, "get_config_var");
    if (get) ptr = get(key, &size);
  }
  if (!ptr || size != sizeof(int32_t)) return {};
  int32_t value;
  std::memcpy(&value, ptr, sizeof(value));
  return value;
}
Json video_settings(const Host& host, void* project) {
  Json settings = Json::object();
  for (const auto key : {"projvidw", "projvidh", "projvidflags", "projfrbase", "projfrdrop",
                         "video_colorspace", "video_delayms", "video_defimglen"}) {
    const bool local = key[0] == 'p';
    const auto value = local && !project ? std::nullopt : video_setting(host, key, local ? project : nullptr);
    settings[key] = value ? Json(*value) : Json();
  }
  settings["video_decprio"] = nullptr;
  const auto get = function<void*(*)(const char*, int*)>(host, "get_config_var");
  int size = 0;
  const auto text = get ? static_cast<const char*>(get("video_decprio", &size)) : nullptr;
  if (text && size == 256) {
    const auto end = std::find(text, text + size, '\0');
    if (end != text + size && std::all_of(text, end, [](unsigned char c) { return c >= 32 && c < 127; }))
      settings["video_decprio"] = std::string(text, end);
  }
  return settings;
}
std::pair<int, int> fit_source(int w, int h, int viewport_w, int viewport_h, bool preserve_aspect) {
  const int width = std::min(w, viewport_w), height = std::min(h, viewport_h);
  return preserve_aspect ? detail::fit_video(w, h, width, height) : std::pair{width, height};
}
}
struct VideoManager::Impl {
  const Host& host;
  StreamHub& streams;
  std::unique_ptr<VideoBackend> backend;
  std::unique_ptr<VideoScheduler> scheduler;
  std::function<void()> wake;
  bool stopped = false, had_consumers = false, valid = false, discontinuity = true;
  void* project = nullptr;
  // Compare identities only. Never dereference a project from a previous tick.
  uintptr_t video_project = 0;
  int misc_flags = 0, fx_mode = 0;
  double playback_cache = 0;
  int captured_fx_mode = 0;
  double captured_cache = 0;
  bool captured_alternate = false;
  uint64_t generation = 0, epoch = 1, serial = 0, handle = 0, sequence = 0;
  uint64_t produced = 0, dropped = 0, failed = 0, captured = 0, cleared = 0;
  std::string name, error, resolution = "custom";
  std::string format = "rgba8";
  VideoSource captured_source;
  VideoSelection selection;
  uint16_t timeline = 1, captured_timeline = 0;
  uint64_t pending_reads = 0, fallback_frames = 0, unchanged_reads = 0;
  std::optional<int32_t> delay, captured_delay;
  std::optional<double> write_head, output_latency;
  double captured_rate = 1;
  void advance_timeline() {
    if (!++timeline) ++timeline;
    streams.set_video_timeline(handle, timeline);
  }
  bool gpu_i420 = false;
  VideoColorConversion conversion = VideoColorConversion::unknown;
  bool preserve_aspect = true, probing = false;
  double probe_started = 0;
  int viewport_width = 0, viewport_height = 0;
  int width = 1280, height = 720, source_width = 0, source_height = 0;
  double rate = 0, target_rate = 30;
  std::vector<unsigned char> pixels;
  double idle_at = 0, next_capture = 0, first_capture = 0, last_capture = 0, pending_since = 0;
  double position = 0, source_rate = 0, capture_ms = 0;
  VideoPositionClock position_clock;
  Impl(const Host& h, StreamHub& s, std::unique_ptr<VideoBackend> b)
    : host(h), streams(s), backend(b ? std::move(b) : make_video_backend(h)) {}

  Json requested_rate() const { return rate ? Json(rate) : Json("auto"); }
  double project_frame_rate(bool* drop_frame = nullptr) const {
    const auto fps = function<double(*)(void*, bool*)>(host, "TimeMap_curFrameRate");
    const auto ctx = backend->context();
    const double nominal = fps ? fps(ctx.project ? ctx.project : project, drop_frame) : 0;
    const double value = ctx.fps > 0 ? ctx.fps : nominal;
    return std::isfinite(value) && value > 0 ? value : 0;
  }
  double resolve_rate(double fps) const { return rate ? rate : fps > 0 ? std::clamp(fps, 1.0, 75.0) : 30.0; }

  void size_pixels(int w, int h) {
    const auto bytes = size_t(w) * h * (format == "i420" ? 3 : 8) / 2;
    if (bytes > pixels.capacity()) std::vector<unsigned char>(bytes).swap(pixels);
    else pixels.resize(bytes);
  }
  void publish(double time, bool reset = false) {
    const VideoFrameLayout layout{uint32_t(width), uint32_t(height), uint32_t(width * (format == "i420" ? 1 : 4))};
    if (streams.publish(REAWEB_FRAME, handle, pixels.data(), uint32_t(pixels.size()), ++sequence, time, nullptr, reset, &pixels, resolution == "custom" ? nullptr : &layout)) ++dropped;
    else ++produced;
  }
  void clear(double time, const char* reason) {
    if (valid || !sequence) {
      try {
        size_pixels(width, height);
        std::fill(pixels.begin(), pixels.end(), 0);
        if (format == "i420") {
          std::fill(pixels.begin(), pixels.begin() + size_t(width) * height, 16);
          std::fill(pixels.begin() + size_t(width) * height, pixels.end(), 128);
        } else for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
        publish(time, true); ++cleared;
      } catch (const std::bad_alloc&) { ++dropped; }
    }
    valid = false; source_width = source_height = 0; last_capture = pending_since = 0; error = reason;
  }
  void close() {
    if (scheduler) scheduler->stop();
    probing = false;
    backend->stop();
    if (handle) streams.close(handle);
    handle = 0; name.clear(); std::vector<unsigned char>().swap(pixels);
    project = nullptr; video_project = 0; valid = false; source_width = source_height = 0; last_capture = pending_since = 0;
  }
  bool capture(const VideoImage& image, double time, double fps) {
    const double capture_started = seconds();
    const int w = image.width, h = image.height;
    if (!image.pixels || w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
    size_pixels(width, height);
    if (format == "i420") {
      if (image.format != VideoPixelFormat::i420 || w != width || h != height ||
          (w & 1) || (h & 1) || (image.stride & 1) || image.stride < w || image.stride > 262144) return false;
      if (image.stride == w) std::memcpy(pixels.data(), image.pixels, pixels.size());
      else {
        const auto* source = image.pixels; auto* target = pixels.data();
        for (int plane = 0; plane < 3; ++plane) {
          const int rows = plane ? h / 2 : h, columns = plane ? w / 2 : w, stride = plane ? image.stride / 2 : image.stride;
          for (int row = 0; row < rows; ++row) std::memcpy(target + size_t(row) * columns, source + size_t(row) * stride, columns);
          source += size_t(rows) * stride; target += size_t(rows) * columns;
        }
      }
    } else {
      if (image.format == VideoPixelFormat::i420) {
        if (image.source.matrix != 1 || image.source.conversion == VideoColorConversion::unknown ||
            (w & 15) || (h & 1) || (image.stride & 1) || image.stride < w || image.stride > 262144) return false;
      } else if (image.format != VideoPixelFormat::bgra8 || image.stride < int64_t(w) * 4) return false;
      copy_video_pixels(image, width, height, pixels, resolution == "custom" && preserve_aspect);
    }
    publish(time); ++captured;
    if (!first_capture) first_capture = seconds();
    source_width = w; source_height = h; position = time; source_rate = fps;
    captured_source = image.source; selection = image.selection; captured_timeline = timeline;
    if (selection.match && selection.selected != selection.requested) ++fallback_frames;
    last_capture = seconds(); capture_ms = (last_capture - capture_started) * 1000; valid = true; error.clear(); return true;
  }
};
VideoManager::VideoManager(const Host& h, StreamHub& s, std::unique_ptr<VideoBackend> backend,
    std::unique_ptr<VideoScheduler> scheduler, std::function<void()> wake)
  : impl_(new Impl(h, s, std::move(backend))) {
  impl_->scheduler = std::move(scheduler);
  impl_->wake = wake ? std::move(wake) : std::function<void()>([this] { tick(); });
}
VideoManager::~VideoManager() { shutdown(); }
Json VideoManager::capabilities() const {
  const auto& s = *impl_;
  const bool available = !s.stopped && s.backend->supported();
#ifdef _WIN32
  const char* platform = "windows";
#elif defined(__APPLE__)
  const char* platform = "macos";
#else
  const char* platform = "linux";
#endif
  return {{"available", available}, {"backendAvailable", available}, {"companionInstalled", false}, {"platform", platform},
    {"backend", "reaper-internal"}, {"source", "project"},
    {"requiresVideoWindow", false}, {"requiresCompanion", false}, {"companion", nullptr},
    {"hiddenVideoWindow", true}, {"maxWidth", 8192}, {"maxHeight", 8192}, {"maxFrameBytes", video_max_frame_bytes},
    {"maxPixels", video_max_frame_bytes / 4}, {"resolutionModes", Json::array({"custom", "fit", "source"})}, {"maxUpdateRate", 75},
    {"defaultWidth", 1280}, {"defaultHeight", 720}, {"defaultUpdateRate", "auto"}, {"autoUpdateRate", true},
    {"profiles", 1}, {"profilePolicy", "first-consumer"}, {"format", "rgba8"},
    {"formats", s.backend->supports_i420() ? Json::array({"rgba8", "i420"}) : Json::array({"rgba8"})},
    {"error", available ? Json(nullptr) : Json("VIDEO_HOST_UNSUPPORTED")}};
}
Json VideoManager::source_info(bool native_display) {
  auto& s = *impl_;
  int width = 0, height = 0;
  VideoSource source;
  std::string error;
  if (s.handle) {
    tick();
    if (s.valid) { width = s.source_width; height = s.source_height; source = s.captured_source; }
    else error = s.error.empty() ? "VIDEO_FRAME_PENDING" : s.error;
  } else if (s.stopped || !s.backend->supported()) error = "VIDEO_HOST_UNSUPPORTED";
  else {
    try {
      const auto result = s.backend->probe([&](int w, int h, const VideoSource& info) {
        width = w; height = h; source = info;
      });
      if (!width) error = result == VideoRead::rendering ? "VIDEO_RENDER_BUSY" :
        result == VideoRead::empty ? "VIDEO_SOURCE_UNAVAILABLE" : "VIDEO_FRAME_PENDING";
    } catch (...) { error = "VIDEO_SOURCE_UNAVAILABLE"; }
    if (!width && error == "VIDEO_FRAME_PENDING") {
      if (!s.probing) {
        s.probing = true; s.probe_started = seconds();
        if (s.scheduler) s.scheduler->start(s.wake);
      }
    } else {
      if (s.probing && s.scheduler) s.scheduler->stop();
      s.probing = false; s.backend->stop();
    }
  }
  if (native_display && source.directdraw_hd && !(width & 1) && !(height & 1)) {
    source.matrix = 1;
    source.conversion = VideoColorConversion::reaper_directdraw;
  }
  const bool native_i420 = source.format == VideoHostFormat::yv12;
  const bool yuv = native_i420 || source.format == VideoHostFormat::yuy2;
  bool drop_frame = false;
  const double fps = s.stopped ? 0 : s.project_frame_rate(&drop_frame);
  const bool supported = width > 0 && width <= 8192 && height <= 8192 && uint64_t(width) * height * 4 <= video_max_frame_bytes;
  return {{"available", width > 0}, {"width", width}, {"height", height}, {"originalSupported", supported},
    {"projectFrameRate", fps > 0 ? Json(fps) : Json()}, {"dropFrame", fps > 0 ? Json(drop_frame) : Json()},
    {"hostFormat", host_format(source.format)}, {"nativeFormat", native_i420 ? Json("i420") : Json()},
    {"directDrawHD", source.directdraw_hd ? Json(source.directdraw_inferred ? "configured" : "active") : Json()},
    {"colorMatrix", yuv ? color_matrix(source.matrix) : Json()},
    {"colorRange", native_i420 && source.matrix >= 0 && source.matrix <= 2 ? Json("limited") : Json()},
    {"colorConversion", native_i420 ? color_conversion(source.conversion) : Json()},
    {"error", error.empty() ? Json(nullptr) : Json(error)}};
}
std::string VideoManager::open(const Json& options, int window, bool* created, bool native_display) {
  if (created) *created = false;
  auto& s = *impl_;
  if (!options.is_object() || window <= 0) throw Error("INVALID_ARGUMENT", "Expected video stream options and an App window");
  for (const auto& item : options.items()) if (item.key() != "source" && item.key() != "width" && item.key() != "height" && item.key() != "updateRate" && item.key() != "resolution" && item.key() != "preserveAspect" && item.key() != "format")
    throw Error("INVALID_ARGUMENT", "Unknown video option: " + item.key());
  if (options.value("source", Json("project")) != "project") throw Error("INVALID_ARGUMENT", "Only the current project video source is supported");
  int w = option(options, "width", 1280, 8192), h = option(options, "height", 720, 8192);
  const int viewport_w = w, viewport_h = h;
  const auto mode = options.value("resolution", Json("custom"));
  auto format = options.value("format", Json("rgba8"));
  if (format != "rgba8" && format != "i420") throw Error("INVALID_ARGUMENT", "Unknown video pixel format");
  if (format == "i420" && mode != "source") throw Error("INVALID_ARGUMENT", "I420 requires source resolution");
  if (mode != "custom" && mode != "fit" && mode != "source") throw Error("INVALID_ARGUMENT", "Unknown video resolution mode");
  const auto aspect = options.value("preserveAspect", Json(true));
  if (!aspect.is_boolean()) throw Error("INVALID_ARGUMENT", "preserveAspect must be boolean");
  if (mode == "source" && (options.contains("width") || options.contains("height")))
    throw Error("INVALID_ARGUMENT", "Source resolution does not accept output dimensions");
  if (mode == "fit" && (!options.contains("width") || !options.contains("height")))
    throw Error("INVALID_ARGUMENT", "Fit resolution requires physical viewport width and height");
  const auto requested_rate = options.value("updateRate", Json("auto"));
  double rate = 0;
  if (requested_rate != "auto") {
    if (!requested_rate.is_number()) throw Error("INVALID_ARGUMENT", "updateRate must be auto or a number from 1 to 75");
    rate = requested_rate.get<double>();
    if (!std::isfinite(rate) || rate < 1 || rate > 75)
      throw Error("INVALID_ARGUMENT", "updateRate is outside the supported video range");
  }
  if (s.stopped || !s.backend->supported()) throw Error("VIDEO_HOST_UNSUPPORTED", "The REAPER video backend is unavailable on this host");
  if (format == "i420" && !s.backend->supports_i420()) throw Error("VIDEO_FORMAT_UNSUPPORTED", "Native I420 video is unavailable on this host");
  if (s.handle && s.had_consumers && !s.streams.consumers(s.handle)) s.close();
  int source_w = 0, source_h = 0;
  auto conversion = VideoColorConversion::unknown;
  if (mode != "custom") {
    const auto source = source_info(native_display && mode == "source" && (!options.contains("format") || format == "i420"));
    if (!source["available"].get<bool>()) throw Error(source["error"].get<std::string>(), "A valid final video frame is required to resolve output dimensions");
    source_w = source["width"]; source_h = source["height"];
    const bool directdraw = source["colorConversion"] == "reaper-directdraw" && native_display &&
      mode == "source" && (!options.contains("format") || format == "i420");
    if (directdraw) format = "i420";
    if (format == "i420") {
      if (source["nativeFormat"] != "i420" || source["colorMatrix"] != "bt709" || source["colorRange"] != "limited" ||
          (!directdraw && source["colorConversion"] != "reaper-neon" && source["colorConversion"] != "reaper-sse") ||
          (source_w & (native_display ? 1 : 15)) || (source_h & 1)) throw Error("VIDEO_FORMAT_UNSUPPORTED", "The final video frame has no verified native I420 conversion");
      conversion = directdraw ? VideoColorConversion::reaper_directdraw :
        source["colorConversion"] == "reaper-neon" ? VideoColorConversion::reaper_neon : VideoColorConversion::reaper_sse;
    }
    if (mode == "source") { w = source_w; h = source_h; }
    else std::tie(w, h) = fit_source(source_w, source_h, viewport_w, viewport_h, aspect.get<bool>());
  }
  if (w > 8192 || h > 8192 || uint64_t(w) * h * 4 > video_max_frame_bytes)
    throw Error("VIDEO_RESOLUTION_LIMIT", "Video output exceeds the frame pixel budget", {{"width", w}, {"height", h}, {"maxFrameBytes", video_max_frame_bytes}});
  if (s.handle) {
    if (format != s.format || (format == "i420" && conversion != s.conversion) || mode != s.resolution || aspect != s.preserve_aspect || w != s.width || h != s.height || (mode == "fit" && (viewport_w != s.viewport_width || viewport_h != s.viewport_height)) || rate != s.rate) throw Error("VIDEO_PROFILE_CONFLICT", "Active project video consumers share one format, resolution and update rate", {{"format", s.format}, {"width", s.width}, {"height", s.height}, {"updateRate", s.requested_rate()}});
    s.idle_at = seconds(); return s.name;
  }
  s.probing = false;
  s.width = w; s.height = h; s.rate = rate; s.resolution = mode.get<std::string>(); s.preserve_aspect = aspect.get<bool>();
  s.format = format.get<std::string>(); s.conversion = conversion;
  s.gpu_i420 = native_display && format == "i420";
  s.viewport_width = viewport_w; s.viewport_height = viewport_h;
  s.project = s.host.current_project ? s.host.current_project() : nullptr;
  s.generation = s.host.project_generation ? s.host.project_generation() : 0;
  s.target_rate = s.resolve_rate(s.project_frame_rate());
  try {
    s.pixels.resize(format == "i420" ? size_t(w) * h * 3 / 2 : size_t(w) * h * 4);
    s.name = "reaweb.video.project." + std::to_string(++s.serial);
    ReaWeb_StreamDesc desc{};
    desc.size = sizeof(desc); desc.abi_version = REAWEB_STREAM_ABI; desc.format = format == "i420" ? REAWEB_PIXEL_I420 : REAWEB_PIXEL_RGBA8;
    desc.max_bytes = uint32_t(s.pixels.size()); desc.capacity = 3; desc.width = w; desc.height = h; desc.stride = format == "i420" ? w : w * 4;
    desc.update_rate = s.target_rate; desc.source = "project";
    Json metadata = {{"dynamicResolution", mode != "custom"}};
    if (format == "i420") metadata.update({{"colorMatrix", "bt709"}, {"colorRange", "limited"}, {"colorConversion", color_conversion(s.conversion)}});
    const int result = s.streams.create(REAWEB_FRAME, s.name.c_str(), &desc, &s.handle, true,
      metadata);
    if (result) throw Error(StreamHub::code(result), "Cannot create project video stream");
    s.next_capture = s.first_capture = s.last_capture = 0;
    s.position_clock = {};
    s.timeline = 1; s.captured_timeline = 0; s.streams.set_video_timeline(s.handle, s.timeline);
    s.pending_reads = s.fallback_frames = s.unchanged_reads = 0; s.delay.reset();
    s.produced = s.dropped = s.failed = s.captured = s.sequence = s.cleared = 0;
    s.source_rate = s.capture_ms = 0;
    s.valid = false; s.discontinuity = true; s.idle_at = seconds(); s.had_consumers = false;
    s.clear(0, "VIDEO_FRAME_PENDING");
    if (s.scheduler) s.scheduler->start(s.wake);
    if (created) *created = true;
    return s.name;
  } catch (...) { s.close(); throw; }
}
void VideoManager::discard_unattached(const std::string& name) {
  auto& s = *impl_;
  if (s.handle && s.name == name && !s.streams.consumers(s.handle)) s.close();
}
void VideoManager::tick() {
  auto& s = *impl_;
  if (!s.handle) {
    if (s.probing && seconds() - s.probe_started >= 5) {
      s.probing = false; s.backend->stop(); if (s.scheduler) s.scheduler->stop();
    }
    return;
  }
  const auto tab = s.host.current_project ? s.host.current_project() : nullptr;
  const auto generation = s.host.project_generation ? s.host.project_generation() : 0;
  if (tab != s.project || generation != s.generation) { ++s.epoch; s.error = "VIDEO_PROJECT_CHANGED"; s.close(); return; }
  if (!s.streams.consumers(s.handle)) {
    s.backend->stop();
    if (s.had_consumers || seconds() - s.idle_at > 10) s.close();
    return;
  }
  const double now = seconds(); s.idle_at = now; s.had_consumers = true;
  const auto ctx = s.backend->context();
  auto project = ctx.project ? ctx.project : tab;
  const auto play = function<int(*)(void*)>(s.host, "GetPlayStateEx");
  const int playing = play ? play(project) : 0;
  const auto clock = function<double(*)(void*)>(s.host, (playing & 3) ? "GetPlayPositionEx" : "GetCursorPositionEx");
  const double position = clock ? clock(project) : 0;
  // Track the same write clock as the host while leaving the public packet
  // timestamp on its original transport clock.
  const auto head = function<double(*)(void*)>(s.host, "GetPlayPosition2Ex");
  const auto rate_at = function<double(*)(double, void*)>(s.host, "Master_GetPlayRateAtTime");
  const auto rate = function<double(*)(void*)>(s.host, "Master_GetPlayRate");
  const bool running = (playing & 1) != 0;
  const double write_position = running && head ? head(project) : position;
  const double reference = std::isfinite(write_position) ? write_position : position;
  const double play_rate = running && rate_at ? rate_at(reference, project) : rate ? rate(project) : 1;
  const auto delay = video_setting(s.host, "video_delayms");
  const int changes = s.host.change_count ? s.host.change_count(project) : 0;
  const auto latency = function<double(*)()>(s.host, "GetOutputLatency");
  const double output_seconds = latency ? latency() : 0;
  const bool have_latency = latency && std::isfinite(output_seconds) && output_seconds >= 0;
  const bool changed = s.position_clock.update(reference, now, playing, play_rate, changes,
                                                have_latency ? output_seconds : 0);
  const auto id = reinterpret_cast<uintptr_t>(project);
  const bool context_changed = id != s.video_project || s.misc_flags != ctx.misc_flags ||
    s.fx_mode != ctx.fx_mode || s.playback_cache != ctx.playback_cache;
  s.video_project = id; s.misc_flags = ctx.misc_flags;
  s.fx_mode = ctx.fx_mode; s.playback_cache = ctx.playback_cache;
  const double source_rate = std::isfinite(ctx.fps) && ctx.fps > 0 ? ctx.fps : 0;
  const double target_rate = s.resolve_rate(source_rate);
  if (changed || context_changed || (running && s.delay != delay) || target_rate != s.target_rate ||
      (s.valid && source_rate != s.source_rate)) {
    if (s.valid && !s.discontinuity) s.advance_timeline();
    s.discontinuity = true; s.next_capture = now;
  }
  s.delay = delay; s.target_rate = target_rate;
  // Auto follows distinct host frames instead of a second, unsynchronised clock.
  const double cadence = running && source_rate > 0 && std::isfinite(play_rate) && play_rate > 0
    ? source_rate * play_rate : 0;
  const bool follow_frames = !s.rate && cadence > 0 && cadence <= 75;
  const double interval = 1.0 / (!s.rate && cadence > 75 ? 75 : s.target_rate);
  if (!follow_frames && !s.discontinuity && now + 0.5 * interval < s.next_capture) return;
  bool copied = false, resolution_limited = false, format_changed = false;
  try {
    const auto capture = [&](const VideoImage& image) {
      if (s.format == "i420") {
        const bool compatible = s.conversion == VideoColorConversion::reaper_directdraw
          ? image.source.directdraw_hd : image.source.matrix == 1 && image.source.conversion == s.conversion;
        if (!compatible || image.format != VideoPixelFormat::i420 || image.source.format != VideoHostFormat::yv12 ||
            (image.width & (s.gpu_i420 ? 1 : 15)) || (image.height & 1)) {
          format_changed = true; return;
        }
      }
      if (s.resolution != "custom" && image.width > 0 && image.height > 0) {
        int width = image.width, height = image.height;
        if (s.resolution == "fit")
          std::tie(width, height) = fit_source(width, height, s.viewport_width, s.viewport_height, s.preserve_aspect);
        if (width > 8192 || height > 8192 || uint64_t(width) * height * 4 > video_max_frame_bytes) {
          resolution_limited = true; return;
        }
        if (width != s.width || height != s.height) {
          s.size_pixels(width, height);
          s.width = width; s.height = height;
        }
      }
      if (std::isfinite(position)) copied = s.capture(image, position, source_rate);
      if (copied) {
        s.captured_fx_mode = ctx.fx_mode; s.captured_cache = ctx.playback_cache;
        s.captured_alternate = ctx.project && ctx.project != ctx.current;
        s.captured_delay = delay; s.captured_rate = play_rate;
        s.write_head = running && head && std::isfinite(write_position) ? std::optional<double>(write_position) : std::nullopt;
        s.output_latency = have_latency ? std::optional<double>(output_seconds * 1000) : std::nullopt;
      }
    };
    const auto result = s.conversion == VideoColorConversion::reaper_directdraw
      ? s.backend->read_display_i420(ctx, s.discontinuity, capture)
      : s.gpu_i420 ? s.backend->read_native_i420(ctx, s.discontinuity, capture)
      : s.format == "i420" ? s.backend->read_i420(ctx, s.discontinuity, capture) : s.backend->read(ctx, s.discontinuity, capture);
    if (format_changed || result == VideoRead::format_unsupported) { s.error = "VIDEO_FORMAT_CHANGED"; s.close(); return; }
    if (resolution_limited) { s.clear(position, "VIDEO_RESOLUTION_LIMIT"); return; }
    const bool pending = result == VideoRead::pending || result == VideoRead::seeking;
    if (!pending) { s.discontinuity = false; s.pending_since = 0; }
    if (result == VideoRead::unsupported) { s.error = "VIDEO_HOST_UNSUPPORTED"; s.close(); return; }
    if (result == VideoRead::unchanged || pending) {
      if (result == VideoRead::unchanged) {
        ++s.unchanged_reads;
        if (!running) s.next_capture = now + interval;
      }
      if (pending) {
        ++s.pending_reads;
        if (!s.pending_since) s.pending_since = now;
        const bool hold = s.resolution != "custom" || result == VideoRead::seeking;
        if (!s.valid || (s.discontinuity && !hold) || now - s.pending_since > (running || hold ? 0.5 : 0.1)) {
          s.clear(position, "VIDEO_FRAME_PENDING"); if (!(playing & 1)) s.discontinuity = true;
        }
      }
      return;
    }
    s.next_capture = follow_frames ? now + interval : std::max(s.next_capture + interval, now);
    if (!copied) {
      s.discontinuity = true;
      if (result == VideoRead::ready) ++s.failed;
      s.clear(position, result == VideoRead::rendering ? "VIDEO_RENDER_BUSY" :
        result == VideoRead::empty || result == VideoRead::ready ? "VIDEO_SOURCE_UNAVAILABLE" : "VIDEO_FRAME_PENDING");
    }
  } catch (...) { ++s.failed; s.backend->stop(); s.clear(position, "VIDEO_SOURCE_UNAVAILABLE"); s.discontinuity = true; }
}
void VideoManager::close_window(int window) { impl_->streams.detach_stream_window(impl_->handle, window); }
Json VideoManager::state() const {
  const auto& s = *impl_;
  const auto toggle = function<int(*)(int)>(s.host, "GetToggleCommandState");
  const bool visible = toggle && toggle(50125) > 0;
  return {{"source", "project"}, {"backend", "reaper-internal"},
    {"status", !s.handle ? "closed" : !s.had_consumers ? "idle" : s.valid ? "ready" : "waiting"}, {"epoch", s.epoch},
    {"width", s.width}, {"height", s.height}, {"resolution", s.resolution}, {"preserveAspect", s.preserve_aspect}, {"sourceWidth", s.source_width}, {"sourceHeight", s.source_height},
    {"format", s.format}, {"colorMatrix", s.format == "i420" ? Json("bt709") : Json()},
    {"colorRange", s.format == "i420" ? Json("limited") : Json()},
    {"colorConversion", s.format == "i420" ? color_conversion(s.conversion) : Json()},
    {"updateRate", s.requested_rate()}, {"targetUpdateRate", s.target_rate},
    {"position", s.valid ? Json(s.position) : Json(nullptr)}, {"sourceFrameRate", s.source_rate},
    {"frameAgeMs", s.last_capture ? Json((seconds() - s.last_capture) * 1000) : Json(nullptr)}, {"videoWindowOpen", visible},
    {"subscribers", s.handle ? s.streams.consumers(s.handle) : 0}, {"stream", s.name},
    {"error", s.error.empty() ? Json(nullptr) : Json(s.error)}};
}
Json VideoManager::diagnostics() const {
  auto result = state(); const auto& s = *impl_;
  const double elapsed = s.first_capture ? seconds() - s.first_capture : 0;
  const double latency = s.streams.frame_ack_ms(s.handle);
  auto project = s.stopped ? nullptr : s.backend->context().project;
  if (!project && s.host.current_project) project = s.host.current_project();
  result["hostConfig"] = video_settings(s.host, project);
  result["timelineId"] = s.handle ? Json(s.timeline) : Json();
  result["unchangedReads"] = s.unchanged_reads;
  result["pendingReads"] = s.pending_reads;
  result["pendingMs"] = s.pending_since ? (seconds() - s.pending_since) * 1000 : 0;
  result["fallbackFrames"] = s.fallback_frames;
  result["frameSelection"] = nullptr;
  if (s.valid && s.selection.match && s.source_rate > 0) {
    const auto& selected = s.selection;
    result["frameSelection"] = {
      {"timelineId", s.captured_timeline}, {"queryState", selected.state}, {"miscFlags", selected.misc_flags}, {"match", selected.match},
      {"alternateProject", s.captured_alternate}, {"fxMode", s.captured_fx_mode}, {"playbackCacheSeconds", s.captured_cache},
      {"requestedIndex", selected.requested}, {"selectedIndex", selected.selected},
      {"cacheOffsetMs", (double(selected.selected) - double(selected.requested)) * 1000 / s.source_rate},
      {"playRate", s.captured_rate}, {"writePosition", s.write_head ? Json(*s.write_head) : Json()},
      {"outputLatencyMs", s.output_latency ? Json(*s.output_latency) : Json()},
      {"videoDelayMs", s.captured_delay ? Json(*s.captured_delay) : Json()}};
  }
  result.update({{"producedFrames", s.produced}, {"capturedFrames", s.captured}, {"clearedFrames", s.cleared},
    {"droppedFrames", s.dropped}, {"captureFailures", s.failed},
    {"actualFPS", elapsed > 0 && s.captured ? (s.captured - 1) / elapsed : 0}, {"captureMs", s.capture_ms},
    {"transportLatencyMs", latency >= 0 ? Json(latency) : Json(nullptr)}, {"transportDiagnostics", "reaper.stream.getDiagnostics"}});
  return result;
}
void VideoManager::shutdown() {
  auto& s = *impl_; if (s.stopped) return;
  s.close(); s.stopped = true;
}
}
