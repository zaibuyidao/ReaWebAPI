#include "runtime/video.hpp"
#include "video/pixels.hpp"
#include "video/position_clock.hpp"
#include "video/selection.hpp"
#include <cstring>
#include <iostream>
#include <limits>
#include <thread>
#include <vector>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::to_string(__LINE__) + ": " + #x); } while (0)
using namespace reaweb;
namespace {
struct Scene {
  int first = 0, second = 0, changes = 0, play = 0, native_window = 0;
  uint64_t generation = 1;
  bool drop_frame = false;
  int delay = 0, setting_size = 4;
  void* project = &first;
  double cursor = 1.25, playback = 9.5, speed = 1, fps = 24;
};
Scene* scene;
int play_state(void* project) { return project == &scene->second ? 1 : scene->play; }
int window_state(int command) { CHECK(command == 50125); return scene->native_window; }
double cursor_position(void*) { return scene->cursor; }
double play_position(void* project) { return project == &scene->second ? 3.5 : scene->playback; }
double write_position(void*) { return scene->playback + 0.025; }
double latency() { return 0.025; }
void* config(const char* key, int* size) {
  CHECK(std::strncmp(key, "proj", 4) != 0);
  if (!std::strcmp(key, "video_delayms")) { *size = scene->setting_size; return &scene->delay; }
  return nullptr;
}
int project_offset(const char* key, int* size) {
  if (std::strcmp(key, "projvidh")) return -1;
  *size = scene->setting_size;
  return 9;
}
void* project_addr(void* project, int index) {
  CHECK((project == scene->project || project == &scene->second) && index == 9);
  return project;
}
double play_rate(void*) { return scene->speed; }
double frame_rate(void*, bool* drop) { if (drop) *drop = scene->drop_frame; return scene->fps; }
void* lookup(const char* name) {
  CHECK(std::strncmp(name, "TrackFX_", 8) != 0);
  CHECK(std::strcmp(name, "EnumInstalledFX") != 0);
  CHECK(std::strcmp(name, "Main_OnCommand") != 0);
#define API(n, f) if (!std::strcmp(name, n)) return reinterpret_cast<void*>(f)
  API("GetPlayStateEx", play_state); API("GetToggleCommandState", window_state);
  API("GetCursorPositionEx", cursor_position); API("GetPlayPositionEx", play_position);
  API("GetPlayPosition2Ex", write_position); API("GetOutputLatency", latency); API("get_config_var", config);
  API("projectconfig_var_getoffs", project_offset); API("projectconfig_var_addr", project_addr);
  API("Master_GetPlayRate", play_rate); API("TimeMap_curFrameRate", frame_rate);
#undef API
  return nullptr;
}
struct BackendState {
  bool supported = true, active = false, malformed = false, throws = false;
  bool i420 = false;
  VideoHostFormat host_format = VideoHostFormat::rgba;
  bool directdraw_hd = false;
  int native_reads = 0;
  int matrix = 1;
  VideoColorConversion conversion = VideoColorConversion::reaper_neon;
  int support_checks = 0, reads = 0, stops = 0, width = 2, height = 1;
  VideoRead next = VideoRead::ready;
  VideoSelection selection;
  bool alternate = false;
  int fx_mode = 1;
  double cache = 0.5;
  std::vector<bool> discontinuities;
};
struct Backend final : VideoBackend {
  std::shared_ptr<BackendState> state;
  explicit Backend(std::shared_ptr<BackendState> s) : state(std::move(s)) {}
  bool supported() override { ++state->support_checks; return state->supported; }
  VideoContext context() override {
    return {state->alternate ? &scene->second : scene->project, scene->project,
            state->alternate ? 50 : scene->fps, 0, state->fx_mode, state->cache};
  }
  bool supports_i420() const override { return state->i420; }
  VideoRead read(const VideoContext& ctx, bool changed, const Capture& capture) override {
    ++state->reads; state->active = true; state->discontinuities.push_back(changed);
    if (state->throws) throw std::runtime_error("Decoder failure");
    if (state->next == VideoRead::ready) {
      std::vector<unsigned char> bgra(size_t(state->width) * state->height * 4, 80);
      capture({bgra.data(), state->width, state->height, state->malformed ? 1 : state->width * 4,
        VideoPixelFormat::bgra8, {state->i420 ? VideoHostFormat::yv12 : state->host_format,
                                  state->matrix, state->conversion, state->directdraw_hd}, state->selection});
    }
    return state->next;
  }
  VideoRead read_i420(const VideoContext& ctx, bool changed, const Capture& capture) override {
    ++state->reads; state->active = true; state->discontinuities.push_back(changed);
    if (!state->i420 || state->malformed || state->matrix != 1) return VideoRead::format_unsupported;
    if (state->next == VideoRead::ready) {
      const int stride = (state->width + 3) & ~1;
      std::vector<unsigned char> planes(size_t(stride) * state->height * 3 / 2, 128);
      capture({planes.data(), state->width, state->height, stride, VideoPixelFormat::i420,
               {VideoHostFormat::yv12, state->matrix, state->conversion, state->directdraw_hd}});
    }
    return state->next;
  }
  VideoRead read_native_i420(const VideoContext& ctx, bool changed, const Capture& capture) override {
    ++state->native_reads; return read_i420(ctx, changed, capture);
  }
  void stop() override { ++state->stops; state->active = false; }
};
struct SchedulerState {
  int starts = 0, stops = 0;
  bool throws = false;
  std::function<void()> callback;
  void fire() { const auto current = callback; if (current) current(); }
};
struct Scheduler final : VideoScheduler {
  std::shared_ptr<SchedulerState> state;
  explicit Scheduler(std::shared_ptr<SchedulerState> value) : state(std::move(value)) {}
  void start(std::function<void()> callback) override {
    ++state->starts; state->callback = std::move(callback);
    if (state->throws) throw Error("VIDEO_UNAVAILABLE", "Timer startup failed");
  }
  void stop() override { ++state->stops; state->callback = {}; }
};
struct Fixture {
  Scene state;
  Host host;
  StreamHub streams;
  std::shared_ptr<BackendState> backend = std::make_shared<BackendState>();
  std::shared_ptr<SchedulerState> scheduler = std::make_shared<SchedulerState>();
  std::unique_ptr<VideoManager> video;
  const Json profile{{"width", 4}, {"height", 4}, {"updateRate", 60}};
  explicit Fixture(bool scheduled = false) {
    scene = &state;
    host.native_function = lookup;
    host.current_project = [&] { return state.project; };
    host.project_generation = [&] { return state.generation; };
    host.change_count = [&](void* p) { CHECK(p == state.project || p == &state.second); return state.changes; };
    video = std::make_unique<VideoManager>(host, streams, std::make_unique<Backend>(backend),
      scheduled ? std::make_unique<Scheduler>(scheduler) : nullptr);
  }
  Json attach(const std::string& name, int window = 1) {
    return streams.attach(name, window, 0, "http://127.0.0.1:1234");
  }
  std::string open() { auto name = video->open(profile, 1); attach(name); return name; }
  void step() { std::this_thread::sleep_for(std::chrono::milliseconds(25)); video->tick(); }
  uint64_t cleared() { return video->diagnostics()["clearedFrames"].get<uint64_t>(); }
  void ready() {
    backend->next = VideoRead::ready; backend->malformed = backend->throws = false; step();
    CHECK(video->state()["status"] == "ready");
    CHECK(video->state()["sourceWidth"] == 2 && video->state()["sourceHeight"] == 1);
  }
  void invalid(const char* error) {
    const auto value = video->state();
    CHECK(value["status"] == "waiting" && value["error"] == error);
    CHECK(value["sourceWidth"] == 0 && value["sourceHeight"] == 0);
    CHECK(value["position"].is_null() && value["frameAgeMs"].is_null());
  }
};
void missing_native_prerequisites() {
  Host host;
  auto backend = make_video_backend(host);
  CHECK(!backend->supported());
  bool captured = false;
  CHECK(backend->read(backend->context(), false, [&](const VideoImage&) { captured = true; }) == VideoRead::unsupported);
  CHECK(!captured);
  backend->stop();
}
void scheduler_lifetime() {
  Fixture f(true);
  CHECK(f.scheduler->starts == 0 && !f.scheduler->callback);
  const auto name = f.video->open(f.profile, 1);
  CHECK(f.scheduler->starts == 1 && f.scheduler->callback);
  f.scheduler->fire();
  CHECK(f.backend->reads == 0);
  f.attach(name);
  CHECK(f.video->open(f.profile, 2) == name && f.scheduler->starts == 1);
  const auto second = f.attach(name, 2);
  f.scheduler->fire();
  CHECK(f.backend->reads == 1);
  f.video->close_window(1); f.scheduler->fire();
  CHECK(f.scheduler->stops == 0 && f.video->state()["subscribers"] == 1);
  f.streams.detach(second["token"], 2); f.scheduler->fire();
  CHECK(f.scheduler->stops == 1 && !f.scheduler->callback && f.video->state()["status"] == "closed");
  const auto reads = f.backend->reads;
  f.scheduler->fire(); CHECK(f.backend->reads == reads);
  f.open(); CHECK(f.scheduler->starts == 2);
  ++f.state.generation; f.scheduler->fire();
  CHECK(f.scheduler->stops == 2 && !f.scheduler->callback);
  CHECK(f.video->state()["error"] == "VIDEO_PROJECT_CHANGED");
  f.scheduler->throws = true;
  bool rejected = false;
  try { f.video->open(f.profile, 1); } catch (const Error& e) { rejected = e.code == "VIDEO_UNAVAILABLE"; }
  CHECK(rejected && f.scheduler->starts == 3 && f.scheduler->stops == 3 && !f.scheduler->callback);
  CHECK(f.streams.info()["streams"].empty() && f.video->state()["status"] == "closed");
  f.scheduler->throws = false;
  f.open(); CHECK(f.scheduler->starts == 4);
  f.video->shutdown();
  CHECK(f.scheduler->stops == 4 && !f.scheduler->callback);
  f.video->shutdown(); CHECK(f.scheduler->stops == 4);
}
void pixel_conversion() {
  for (const int width : {16, 48, 1920, 3840}) {
    // Include a full-size frame for Linux streaming stores, with an
    // unaligned input and padding on each of the three source planes.
    const int stride = width + 6, height = width == 3840 ? 2160 : 18;
    std::vector<unsigned char> input(stride * height * 3 / 2 + 1), ref(width * height * 4), actual(ref.size());
    uint32_t random = 37;
    for (auto& b : input) { random = random * 1664525u + 1013904223u; b = static_cast<unsigned char>(random >> 24); }
    VideoImage image{input.data() + 1, width, height, stride, VideoPixelFormat::i420,
                     {VideoHostFormat::yv12, 1, VideoColorConversion::reaper_sse}};
    for (int y = 0; y < height; ++y) detail::i420_row_to_rgba(image, y, ref.data() + y * width * 4);
    copy_video_pixels(image, width, height, actual);
    CHECK(actual == ref);
  }
  // Padded rows and nonopaque input must produce packed, opaque RGBA.
  const unsigned char bgra[] = {1, 2, 3, 0, 4, 5, 6, 17, 99, 99, 99, 99,
                                7, 8, 9, 48, 10, 11, 12, 255, 99, 99, 99, 99};
  const VideoImage image{bgra, 2, 2, 12};
  std::vector<unsigned char> actual(16, 42);
  copy_video_pixels(image, 2, 2, actual);
  CHECK(actual == std::vector<unsigned char>({3, 2, 1, 255, 6, 5, 4, 255,
                                             9, 8, 7, 255, 12, 11, 10, 255}));
  actual.assign(4 * 2 * 4, 42);
  copy_video_pixels(image, 4, 2, actual);
  CHECK(actual == std::vector<unsigned char>({0, 0, 0, 255, 3, 2, 1, 255, 6, 5, 4, 255, 0, 0, 0, 255,
                                             0, 0, 0, 255, 9, 8, 7, 255, 12, 11, 10, 255, 0, 0, 0, 255}));
  // Compare fractional scales against independent area and bilinear references.
  for (int w : {1, 2, 3, 7, 13}) for (int h : {1, 2, 5, 11}) {
    const int stride = w * 4 + 8;
    std::vector<unsigned char> source(size_t(stride) * h);
    for (size_t i = 0; i < source.size(); ++i) source[i] = static_cast<unsigned char>(i * 37);
    actual.resize(size_t(w) * h * 4);
    copy_video_pixels({source.data(), w, h, stride}, w, h, actual);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
      const auto offset = (size_t(y) * w + x) * 4;
      for (int c = 0; c < 3; ++c) CHECK(actual[offset + c] == source[size_t(y) * stride + x * 4 + 2 - c]);
      CHECK(actual[offset + 3] == 255);
    }
    for (int width : {1, 2, 4, 9, 16}) for (int height : {1, 3, 8, 17}) {
      actual.assign(size_t(width) * height * 4, 42);
      copy_video_pixels({source.data(), w, h, stride}, width, height, actual);
      const double scale = std::min(double(width) / w, double(height) / h);
      const int dw = std::max(1, int(w * scale)), dh = std::max(1, int(h * scale));
      const int left = (width - dw) / 2, top = (height - dh) / 2;
      for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const auto offset = (size_t(y) * width + x) * 4;
        CHECK(actual[offset + 3] == 255);
        if (x < left || x >= left + dw || y < top || y >= top + dh) {
          CHECK(actual[offset] == 0 && actual[offset + 1] == 0 && actual[offset + 2] == 0);
        } else {
          const double sx = std::clamp((x - left + 0.5) * w / dw - 0.5, 0.0, double(w - 1));
          const double sy = std::clamp((y - top + 0.5) * h / dh - 0.5, 0.0, double(h - 1));
          const int x0 = int(sx), x1 = std::min(x0 + 1, w - 1), y0 = int(sy), y1 = std::min(y0 + 1, h - 1);
          for (int c = 0; c < 3; ++c) {
            const auto value = [&](int px, int py) { return source[py * stride + px * 4 + 2 - c]; };
            const double upper = value(x0, y0) * (1 - sx + x0) + value(x1, y0) * (sx - x0);
            const double lower = value(x0, y1) * (1 - sx + x0) + value(x1, y1) * (sx - x0);
            double expected = upper * (1 - sy + y0) + lower * (sy - y0);
            if (dw < w || dh < h) {
              const double lo_x = double(x - left) * w / dw, hi_x = double(x - left + 1) * w / dw;
              const double lo_y = double(y - top) * h / dh, hi_y = double(y - top + 1) * h / dh;
              expected = 0;
              for (int py = 0; py < h; ++py) for (int px = 0; px < w; ++px) {
                const double wx = std::max(0.0, std::min(hi_x, double(px + 1)) - std::max(lo_x, double(px)));
                const double wy = std::max(0.0, std::min(hi_y, double(py + 1)) - std::max(lo_y, double(py)));
                expected += value(px, py) * wx * wy / ((hi_x - lo_x) * (hi_y - lo_y));
              }
            }
            CHECK(std::abs(actual[offset + c] - expected) <= 1.5);
          }
        }
      }
    }
  }
}
void downscale_filter() {
  // A 3:1 reduction must integrate thin stripes instead of choosing their centers.
  std::vector<unsigned char> source(12 * 12 * 4), actual(4 * 4 * 4);
  for (int y = 0; y < 12; ++y) for (int x = 0; x < 12; ++x) {
    auto* p = source.data() + (y * 12 + x) * 4;
    p[0] = p[1] = p[2] = ((x + y) & 1) ? 255 : 0; p[3] = 0;
  }
  copy_video_pixels({source.data(), 12, 12, 48}, 4, 4, actual);
  for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
    const int expected = ((x + y) & 1) ? 142 : 113;
    for (int c = 0; c < 3; ++c) CHECK(actual[(y * 4 + x) * 4 + c] == expected);
    CHECK(actual[(y * 4 + x) * 4 + 3] == 255);
  }
  // Mixed-axis scaling keeps linear enlargement while averaging the reduced axis.
  const unsigned char stripes[] = {0,0,0,0, 255,255,255,0, 0,0,0,0, 255,255,255,0};
  actual.resize(2 * 3 * 4);
  copy_video_pixels({stripes, 4, 1, 16}, 2, 3, actual, false);
  for (size_t i = 0; i < actual.size(); ++i) CHECK(actual[i] == (i % 4 == 3 ? 255 : 128));
  // Native YUV rounding occurs before filtering, identically to a converted source.
  for (auto conversion : {VideoColorConversion::reaper_sse, VideoColorConversion::reaper_neon}) {
    std::vector<unsigned char> planes(16 * 8 * 3 / 2), bgra(16 * 8 * 4), expected(5 * 3 * 4);
    for (size_t i = 0; i < planes.size(); ++i) planes[i] = static_cast<unsigned char>(i * 37);
    const VideoImage image{planes.data(), 16, 8, 16, VideoPixelFormat::i420, {VideoHostFormat::yv12, 1, conversion}};
    for (int y = 0; y < 8; ++y) detail::i420_row_to_bgra(image, y, bgra.data() + y * 16 * 4);
    actual.resize(expected.size());
    copy_video_pixels(image, 5, 3, actual, false);
    copy_video_pixels({bgra.data(), 16, 8, 64}, 5, 3, expected, false);
    CHECK(actual == expected);
  }
}
void source_metadata() {
  Fixture f;
  f.state.fps = 30000.0 / 1001; f.state.drop_frame = true;
  auto info = f.video->source_info();
  CHECK(info["hostFormat"] == "RGBA" && info["nativeFormat"].is_null() && info["colorMatrix"].is_null());
  CHECK(info["projectFrameRate"] == f.state.fps && info["dropFrame"] == true);
  f.backend->host_format = VideoHostFormat::yuy2;
  f.backend->matrix = 2;
  info = f.video->source_info();
  CHECK(info["hostFormat"] == "YUY2" && info["nativeFormat"].is_null() && info["colorMatrix"] == "bt2020");
  CHECK(info["colorConversion"].is_null() && info["colorRange"].is_null());
  f.state.fps = 120; f.state.drop_frame = false;
  f.backend->width = 1920; f.backend->height = 1080;
  auto name = f.video->open({{"resolution", "fit"}, {"width", 1280}, {"height", 624}}, 1);
  auto ticket = f.attach(name);
  CHECK(ticket["width"] == 1109 && ticket["height"] == 624);
  f.video->tick(); info = f.video->source_info();
  CHECK(info["hostFormat"] == "YUY2" && info["projectFrameRate"] == 120 && info["dropFrame"] == false);
  CHECK(f.video->state()["targetUpdateRate"] == 75 && f.video->state()["height"] == 624);
  f.backend->i420 = true; f.backend->width = 1280; f.backend->matrix = 0; f.step();
  info = f.video->source_info();
  CHECK(info["hostFormat"] == "YV12" && info["nativeFormat"] == "i420" && info["colorMatrix"] == "bt601");
  CHECK(f.video->state()["width"] == 739 && f.video->state()["height"] == 624);
  f.backend->next = VideoRead::empty; f.state.fps = 0; f.step();
  info = f.video->source_info();
  CHECK(info["hostFormat"].is_null() && info["colorMatrix"].is_null() && info["nativeFormat"].is_null());
  CHECK(info["projectFrameRate"].is_null() && info["dropFrame"].is_null());
}
void resolution_profiles() {
  Fixture f;
  const auto caps = f.video->capabilities();
  CHECK(caps["maxWidth"] == 8192 && caps["maxFrameBytes"] == 40 * 1024 * 1024);
  auto info = f.video->source_info();
  CHECK(info["available"] == true && info["width"] == 2 && info["height"] == 1 && info["originalSupported"] == true);
  CHECK(!f.backend->active && f.streams.info()["streams"].empty());
  f.backend->next = VideoRead::pending;
  info = f.video->source_info();
  CHECK(info["available"] == false && info["width"] == 0 && info["height"] == 0);
  bool pending = false;
  try { f.video->open({{"resolution", "source"}}, 1); } catch (const Error& e) { pending = e.code == "VIDEO_FRAME_PENDING"; }
  CHECK(pending && f.streams.info()["streams"].empty());
  f.backend->next = VideoRead::ready;
  const auto name = f.video->open({{"resolution", "source"}}, 1); f.attach(name); f.ready();
  CHECK(f.video->state()["width"] == 2 && f.video->state()["height"] == 1);
  CHECK(f.video->open({{"resolution", "source"}}, 2) == name);
  bool conflict = false;
  try { f.video->open({{"width", 2}, {"height", 1}}, 2); } catch (const Error& e) { conflict = e.code == "VIDEO_PROFILE_CONFLICT"; }
  CHECK(conflict && f.video->state()["subscribers"] == 1);
  f.backend->width = 3; f.step();
  CHECK(f.video->state()["status"] == "ready" && f.video->state()["stream"] == name);
  CHECK(f.video->state()["width"] == 3 && f.video->state()["subscribers"] == 1);
  CHECK(f.video->open({{"resolution", "source"}}, 2) == name);
  CHECK(f.video->source_info()["width"] == 3);
  f.backend->width = 2;
  f.video->close_window(1); f.video->tick();
  const auto fitted = f.video->open({{"resolution", "fit"}, {"width", 1}, {"height", 8}}, 1);
  f.attach(fitted); f.ready(); CHECK(f.video->state()["width"] == 1 && f.video->state()["height"] == 1);
  f.video->close_window(1); f.video->tick();
  const auto large = f.video->open({{"resolution", "fit"}, {"width", 4000}, {"height", 3000}}, 1);
  f.attach(large); f.ready(); CHECK(f.video->state()["width"] == 2 && f.video->state()["height"] == 1);
  f.video->close_window(1); f.video->tick();
  bool limit = false;
  try { f.video->open({{"width", 8192}, {"height", 8192}}, 1); } catch (const Error& e) { limit = e.code == "VIDEO_RESOLUTION_LIMIT"; }
  CHECK(limit && f.streams.info()["streams"].empty());
  for (const auto& options : std::vector<Json>{{{"resolution", "bad"}}, {{"resolution", "fit"}},
      {{"resolution", "source"}, {"width", 100}}, {{"preserveAspect", 1}}}) {
    bool invalid = false;
    try { f.video->open(options, 1); } catch (const Error& e) { invalid = e.code == "INVALID_ARGUMENT"; }
    CHECK(invalid);
  }
}
void unused_and_rejection() {
  Fixture f;
  f.video->tick();
  CHECK(f.video->state()["status"] == "closed");
  CHECK(f.backend->reads == 0 && f.backend->support_checks == 0 && !f.backend->active);
  CHECK(f.streams.info()["streams"].empty());
  const std::vector<Json> invalid = {nullptr, Json::array(), {{"width", 0}}, {{"width", 8193}},
    {{"height", -1}}, {{"height", 8193}}, {{"updateRate", 0}}, {{"updateRate", 75.001}},
    {{"width", 1.5}}, {{"width", true}}, {{"updateRate", "AUTO"}}, {{"updateRate", 0.999}},
    {{"updateRate", std::numeric_limits<double>::quiet_NaN()}}, {{"updateRate", std::numeric_limits<double>::infinity()}},
    {{"updateRate", true}}, {{"updateRate", nullptr}}, {{"source", "file"}}, {{"extra", true}}};
  for (const auto& options : invalid) {
    bool rejected = false;
    try { f.video->open(options, 1); } catch (const Error& e) { rejected = e.code == "INVALID_ARGUMENT"; }
    CHECK(rejected);
  }
  bool window_rejected = false;
  try { f.video->open(f.profile, 0); } catch (const Error& e) { window_rejected = e.code == "INVALID_ARGUMENT"; }
  CHECK(window_rejected && f.backend->reads == 0 && f.backend->support_checks == 0);
  f.backend->supported = false;
  const auto caps = f.video->capabilities();
  CHECK(caps["available"] == false && caps["error"] == "VIDEO_HOST_UNSUPPORTED");
  CHECK(!caps.contains("supportedHosts"));
  CHECK(caps["requiresVideoWindow"] == false && caps["requiresCompanion"] == false);
  bool unsupported = false;
  try { f.video->open(f.profile, 1); } catch (const Error& e) { unsupported = e.code == "VIDEO_HOST_UNSUPPORTED"; }
  CHECK(unsupported && f.backend->reads == 0 && !f.backend->active);
  CHECK(f.streams.info()["streams"].empty());
}
void sharing_and_lifetime() {
  Fixture f;
  CHECK(f.video->capabilities()["available"] == true);
  CHECK(!f.video->capabilities().contains("supportedHosts"));
  const auto name = f.video->open(f.profile, 1);
  CHECK(f.cleared() == 1 && f.video->diagnostics()["capturedFrames"] == 0);
  f.video->tick();
  CHECK(f.backend->reads == 0 && !f.backend->active);
  const auto a = f.attach(name);
  CHECK(f.video->open(f.profile, 2) == name);
  const auto b = f.attach(name, 2);
  f.ready();
  CHECK(f.backend->reads == 1 && f.backend->discontinuities.back());
  CHECK(f.video->state()["subscribers"] == 2 && f.video->state()["position"] == 1.25);
  CHECK(f.video->state()["sourceFrameRate"] == 24);
  CHECK(f.video->diagnostics()["capturedFrames"] == 1);
  CHECK(f.streams.info()["streams"].size() == 1);
  bool conflict = false;
  try { f.video->open(Json{{"width", 8}}, 2); } catch (const Error& e) { conflict = e.code == "VIDEO_PROFILE_CONFLICT"; }
  CHECK(conflict && f.streams.info()["streams"].size() == 1);
  f.state.native_window = 1;
  f.ready();
  CHECK(f.video->state()["videoWindowOpen"] == true);
  f.state.native_window = 0;
  f.ready();
  CHECK(f.video->state()["videoWindowOpen"] == false);
  f.video->close_window(1); f.step();
  CHECK(f.video->state()["subscribers"] == 1 && f.backend->active);
  const auto reads = f.backend->reads;
  f.streams.detach(b["token"], 2); f.video->tick();
  CHECK(f.video->state()["status"] == "closed" && !f.backend->active && f.backend->reads == reads);
  CHECK(f.streams.info()["streams"].empty());
  const auto next = f.open(); CHECK(next != name); f.ready();
  f.video->shutdown();
  CHECK(!f.backend->active && f.video->state()["status"] == "closed");
  const auto stops = f.backend->stops;
  f.video->shutdown(); f.video->tick();
  CHECK(f.backend->stops == stops);
}
void clocks_and_invalidations() {
  Fixture f; f.open(); f.ready();
  auto before = f.cleared();
  f.state.cursor = 7; f.backend->next = VideoRead::pending; f.step();
  f.invalid("VIDEO_FRAME_PENDING");
  CHECK(f.cleared() == before + 1 && f.backend->discontinuities.back());
  f.ready(); CHECK(f.video->state()["position"] == 7);
  before = f.cleared();
  ++f.state.changes; f.backend->next = VideoRead::pending; f.step();
  f.invalid("VIDEO_FRAME_PENDING");
  CHECK(f.cleared() == before + 1 && f.backend->discontinuities.back());
  f.ready();
  for (const auto& failure : std::vector<std::pair<VideoRead, const char*>>{
      {VideoRead::empty, "VIDEO_SOURCE_UNAVAILABLE"},
      {VideoRead::rendering, "VIDEO_RENDER_BUSY"}}) {
    before = f.cleared();
    f.backend->next = failure.first; f.step(); f.invalid(failure.second);
    CHECK(f.cleared() == before + 1);
    f.step(); CHECK(f.cleared() == before + 1);
    f.ready();
  }
  before = f.cleared();
  f.state.play = 1; f.ready(); before = f.cleared();
  const auto captured = f.video->diagnostics()["capturedFrames"];
  const auto capture_ms = f.video->diagnostics()["captureMs"];
  f.backend->next = VideoRead::unchanged; f.step();
  CHECK(f.video->state()["status"] == "ready" && f.cleared() == before);
  CHECK(f.video->diagnostics()["capturedFrames"] == captured);
  CHECK(f.video->diagnostics()["captureMs"] == capture_ms);
  auto reads = f.backend->reads;
  f.video->tick(); CHECK(f.backend->reads == reads + 1);
  f.backend->next = VideoRead::pending; f.video->tick();
  CHECK(f.video->state()["status"] == "ready" && f.cleared() == before);
  CHECK(f.video->diagnostics()["captureMs"] == capture_ms);
  reads = f.backend->reads;
  f.backend->next = VideoRead::ready; f.video->tick();
  CHECK(f.backend->reads == reads + 1 && f.video->diagnostics()["capturedFrames"] == captured.get<int>() + 1);
  // The mock playback position is static, so test decode delays with playback stopped.
  f.state.play = 0; f.ready(); before = f.cleared();
  f.backend->next = VideoRead::pending;
  std::this_thread::sleep_for(std::chrono::milliseconds(50)); f.video->tick();
  CHECK(f.video->state()["status"] == "ready" && f.cleared() == before);
  std::this_thread::sleep_for(std::chrono::milliseconds(120)); f.video->tick();
  f.invalid("VIDEO_FRAME_PENDING"); CHECK(f.cleared() == before + 1);
  f.ready(); CHECK(f.backend->discontinuities.back());
  f.state.play = 0; f.ready();
  const auto failed = f.video->diagnostics()["captureFailures"].get<uint64_t>();
  f.backend->malformed = true; f.step(); f.invalid("VIDEO_SOURCE_UNAVAILABLE");
  CHECK(f.video->diagnostics()["captureFailures"] == failed + 1);
  f.ready(); f.backend->throws = true; f.step(); f.invalid("VIDEO_SOURCE_UNAVAILABLE");
  CHECK(!f.backend->active && f.video->diagnostics()["captureFailures"] == failed + 2);
  f.ready(); CHECK(f.backend->discontinuities.back());
  f.state.play = 1; f.state.playback = 9.5; f.ready();
  CHECK(f.video->state()["position"] == 9.5 && f.backend->discontinuities.back());
  f.state.play = 2; f.state.cursor = 4; f.ready();
  CHECK(f.video->state()["position"] == 9.5);
  f.state.play = 0; f.ready(); CHECK(f.video->state()["position"] == 4);
}
void source_and_host_changes() {
  Fixture f; f.open(); f.ready();
  const auto epoch = f.video->state()["epoch"].get<uint64_t>();
  f.state.project = &f.state.second; f.video->tick();
  CHECK(f.video->state()["status"] == "closed" && f.video->state()["error"] == "VIDEO_PROJECT_CHANGED");
  CHECK(f.video->state()["epoch"] == epoch + 1 && !f.backend->active);
  f.open(); f.ready(); ++f.state.generation; f.video->tick();
  CHECK(f.video->state()["status"] == "closed" && f.video->state()["error"] == "VIDEO_PROJECT_CHANGED");
  CHECK(!f.backend->active && f.streams.info()["streams"].empty());
  f.open(); f.ready(); f.backend->next = VideoRead::unsupported; f.step();
  CHECK(f.video->state()["status"] == "closed" && f.video->state()["error"] == "VIDEO_HOST_UNSUPPORTED");
  CHECK(!f.backend->active && f.streams.info()["streams"].empty());
}
void automatic_rate() {
  Fixture f;
  const Json options{{"width", 4}, {"height", 4}, {"updateRate", "auto"}};
  CHECK(f.video->capabilities()["autoUpdateRate"] == true);
  CHECK(f.video->capabilities()["defaultUpdateRate"] == "auto");
  CHECK(f.video->capabilities()["maxUpdateRate"] == 75);
  f.state.fps = 24000.0 / 1001;
  const auto name = f.video->open({{"width", 4}, {"height", 4}}, 1);
  const auto ticket = f.attach(name);
  CHECK(ticket["updateRate"] == f.state.fps);
  f.video->tick();
  CHECK(f.video->state()["updateRate"] == "auto");
  CHECK(f.video->state()["targetUpdateRate"] == f.state.fps);
  for (double fps : {23.976, 24.0, 25.0, 29.97, 30000.0 / 1001, 30.0, 48.0, 50.0, 60.0, 75.0, 2.0, 120.0, 0.5, 0.0,
                     std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
    f.state.fps = fps;
    f.video->tick();
    const double expected = !std::isfinite(fps) || fps <= 0 ? 30 : std::clamp(fps, 1.0, 75.0);
    CHECK(f.video->state()["targetUpdateRate"] == expected);
    CHECK(f.video->open(options, 2) == name);
    CHECK(f.video->state()["stream"] == name);
  }
  f.state.fps = 2; f.video->tick();
  const int before = f.backend->reads;
  f.step(); CHECK(f.backend->reads == before);
  f.state.fps = 50; f.video->tick(); CHECK(f.backend->reads == before + 1);
  bool conflict = false;
  try { f.video->open({{"width", 4}, {"height", 4}, {"updateRate", 50}}, 2); }
  catch (const Error& error) { conflict = error.code == "VIDEO_PROFILE_CONFLICT"; }
  CHECK(conflict);
  f.streams.detach(ticket["token"], 1); f.video->tick();
  f.open(); f.state.fps = 24; f.ready();
  CHECK(f.video->state()["updateRate"] == 60 && f.video->state()["targetUpdateRate"] == 60);
  f.video->shutdown();
}
void dynamic_resolution() {
  for (const auto* mode : {"source", "fit", "custom"}) {
    Fixture f;
    Json options{{"resolution", mode}, {"updateRate", 60}};
    if (std::string(mode) != "source") options.update({{"width", 8}, {"height", 6}});
    const auto name = f.video->open(options, 1);
    const auto ticket = f.attach(name);
    CHECK(ticket.value("dynamicResolution", false) == (std::string(mode) != "custom"));
    f.video->tick();
    const auto clears = f.cleared();
    for (const auto size : {std::pair{16, 8}, {32, 16}, {8, 16}, {16, 8}, {2, 1}}) {
      f.backend->width = size.first; f.backend->height = size.second; f.step();
      const auto state = f.video->state();
      CHECK(state["status"] == "ready" && state["stream"] == name && state["subscribers"] == 1);
      CHECK(f.cleared() == clears && f.video->open(options, 2) == name);
      int w = size.first, h = size.second;
      if (std::string(mode) == "custom") { w = 8; h = 6; }
      else if (std::string(mode) == "fit") {
        const double scale = std::min({1.0, 8.0 / w, 6.0 / h});
        w = std::max(1, int(std::floor(w * scale))); h = std::max(1, int(std::floor(h * scale)));
      }
      CHECK(state["width"] == w && state["height"] == h);
      const auto late = f.attach(name, 3);
      CHECK(late["width"] == w && late["height"] == h);
      f.streams.detach(late["token"], 3);
    }
  }
  {
    Fixture f;
    const auto name = f.video->open({{"resolution", "source"}, {"updateRate", 60}}, 1);
    f.attach(name); f.video->tick();
    f.backend->width = 8193; f.step();
    CHECK(f.video->state()["stream"] == name && f.video->state()["error"] == "VIDEO_RESOLUTION_LIMIT");
    f.backend->width = 16; f.step();
    CHECK(f.video->state()["stream"] == name && f.video->state()["status"] == "ready" && f.video->state()["width"] == 16);
  }
  Fixture f; f.backend->i420 = true; f.backend->width = 16; f.backend->height = 2;
  const auto name = f.video->open({{"resolution", "source"}, {"format", "i420"}, {"updateRate", 60}}, 1);
  f.attach(name); f.video->tick(); const auto clears = f.cleared();
  for (const auto size : {std::pair{32, 8}, {16, 16}, {64, 4}, {16, 2}}) {
    f.backend->width = size.first; f.backend->height = size.second; f.step();
    CHECK(f.video->state()["stream"] == name && f.video->state()["status"] == "ready");
    CHECK(f.video->state()["width"] == size.first && f.video->state()["height"] == size.second && f.cleared() == clears);
  }
}
void cache_and_sync() {
  VideoCacheWindow window;
  CHECK(!window.allow(1, 10, 1, false));
  CHECK(window.allow(1, 11, 1.2, false));
  CHECK(!window.allow(2, 11, 1.75, false));
  CHECK(!window.allow(0, 12, 2, true));
  CHECK(window.allow(0, 13, 2, false) && window.allow(3, 13, 2, false));
  CHECK(!window.allow(4, 13, 2, false));
  CHECK(!window.allow(0, 13, 2, false, 1) && !window.allow(0, 13, 2, false, 3));
  CHECK(window.allow(0, 13, 2, false, 2) && window.allow(3, 13, 2, false, 1));
  CHECK(!window.allow(2, 14, 2.01, false) && window.allow(2, 15, 2.02, false));
  CHECK(!window.allow(2, 16, 2.03, true) && !window.allow(2, 16, 2.04, false));
  CHECK(!video_cache_candidate_ok(0, 30, 42, 40, true, 41));
  CHECK(video_cache_candidate_ok(0, 30, 42, 40, false, 41));
  CHECK(video_cache_candidate_ok(0, 30, 42, 42, true, 43));
  CHECK(video_cache_distance_ok(0, 30, 0, 90));
  CHECK(!video_cache_distance_ok(0, 30, 0, 91));
  CHECK(video_cache_distance_ok(0, 5, 0, 91));
  CHECK(!video_cache_distance_ok(0, 60, INT64_MIN, INT64_MAX));
  int calls = 0, exact = 1, near = 2; int64_t matched = 0;
  const auto lookup = [&](int64_t* scratch) {
    ++calls;
    if (scratch) *scratch = 41;
    return exact ? &exact : scratch ? &near : nullptr;
  };
  CHECK(video_cache_lookup(lookup, 42, true, matched) == &exact && calls == 1 && matched == 42);
  exact = 0;
  CHECK(!video_cache_lookup(lookup, 42, false, matched) && calls == 2);
  CHECK(video_cache_lookup(lookup, 42, true, matched) == &near && calls == 4 && matched == 41);
  Fixture f;
  f.state.play = 1; f.state.fps = 25; f.state.delay = -80;
  f.backend->selection = {0, 240, 239, "displayed"};
  f.open(); f.ready();
  auto d = f.video->diagnostics();
  CHECK(d["hostConfig"]["projvidh"] == f.state.first);
  CHECK(d["hostConfig"]["video_delayms"] == -80 && d["hostConfig"]["projvidw"].is_null());
  CHECK(d["position"] == f.state.playback && d["frameSelection"]["writePosition"] == f.state.playback + 0.025);
  CHECK(d["frameSelection"]["outputLatencyMs"] == 25 && d["frameSelection"]["cacheOffsetMs"] == -40);
  CHECK(d["fallbackFrames"] == 1 && d["frameSelection"]["timelineId"] == d["timelineId"]);
  f.state.delay = 100; f.video->tick();
  CHECK(f.backend->discontinuities.back() && d["timelineId"] != f.video->diagnostics()["timelineId"]);
  f.state.setting_size = 1;
  CHECK(f.video->diagnostics()["hostConfig"]["video_delayms"].is_null());
  CHECK(f.video->diagnostics()["hostConfig"]["projvidh"].is_null());
  f.state.play = 0; f.backend->next = VideoRead::seeking; f.step();
  d = f.video->diagnostics();
  CHECK(d["frameSelection"]["timelineId"] != d["timelineId"] && d["position"] == f.state.playback);
  CHECK(d["clearedFrames"] == 1);
  f.backend->next = VideoRead::empty; f.step();
  CHECK(f.video->diagnostics()["frameSelection"].is_null());
}
void dynamic_pending_seek() {
  Fixture f;
  const auto name = f.video->open({{"resolution", "source"}, {"updateRate", 60}}, 1);
  f.attach(name); f.ready(); const auto clears = f.cleared();
  const auto before = f.video->diagnostics()["timelineId"];
  f.state.cursor = 7; f.backend->next = VideoRead::pending; f.step();
  CHECK(f.video->diagnostics()["timelineId"] != before && f.video->diagnostics()["pendingReads"] == 1);
  CHECK(f.video->state()["status"] == "ready" && f.video->state()["position"] == 1.25 && f.cleared() == clears);
  std::this_thread::sleep_for(std::chrono::milliseconds(120)); f.video->tick();
  CHECK(f.video->state()["status"] == "ready" && f.cleared() == clears);
  f.backend->width = 3; f.backend->next = VideoRead::ready; f.step();
  CHECK(f.video->state()["width"] == 3 && f.video->state()["position"] == 7 && f.cleared() == clears);
  f.state.cursor = 9; f.backend->next = VideoRead::pending; f.step();
  std::this_thread::sleep_for(std::chrono::milliseconds(510)); f.video->tick();
  CHECK(f.video->state()["stream"] == name && f.video->state()["status"] == "waiting" && f.cleared() == clears + 1);
  f.backend->next = VideoRead::ready; f.step();
  CHECK(f.video->state()["status"] == "ready" && f.video->state()["position"] == 9);
}
void fixed_fractional_rates() {
  for (double rate : {1.0, 23.976, 24000.0 / 1001, 24.0, 25.0, 29.97, 30000.0 / 1001,
                      30.0, 48.0, 50.0, 60.0, 75.0}) {
    Fixture f;
    const Json options{{"width", 4}, {"height", 4}, {"updateRate", rate}};
    const auto name = f.video->open(options, 1);
    const auto ticket = f.attach(name);
    CHECK(ticket["updateRate"] == rate);
    f.video->tick();
    CHECK(f.video->state()["updateRate"] == rate && f.video->state()["targetUpdateRate"] == rate);
    f.state.fps = 12; f.video->tick();
    CHECK(f.video->state()["targetUpdateRate"] == rate);
    CHECK(f.video->open(options, 2) == name);
    bool conflict = false;
    try { f.video->open({{"width", 4}, {"height", 4}, {"updateRate", rate + 0.001}}, 2); }
    catch (const Error& error) { conflict = error.code == (rate == 75 ? "INVALID_ARGUMENT" : "VIDEO_PROFILE_CONFLICT"); }
    CHECK(conflict);
  }
}
void automatic_frame_clock() {
  Fixture f;
  f.state.play = 1; f.state.fps = 60;
  f.attach(f.video->open({{"width", 4}, {"height", 4}, {"updateRate", "auto"}}, 1));
  f.video->tick();
  const auto captured = f.video->diagnostics()["capturedFrames"].get<uint64_t>();
  const auto reads = f.backend->reads;
  f.backend->next = VideoRead::unchanged; f.video->tick();
  CHECK(f.backend->reads == reads + 1 && f.video->diagnostics()["capturedFrames"] == captured);
  f.backend->next = VideoRead::ready; f.state.playback += 1.0 / 60; f.video->tick();
  CHECK(f.video->diagnostics()["capturedFrames"] == captured + 1);
  f.state.speed = 2; const auto throttled = f.backend->reads; f.video->tick();
  CHECK(f.backend->reads == throttled + 1 && f.backend->discontinuities.back());
  f.video->tick(); CHECK(f.backend->reads == throttled + 1);
  f.state.fps = 24; f.video->tick(); f.video->tick();
  CHECK(f.backend->reads == throttled + 3);
  CHECK(f.video->diagnostics()["unchangedReads"] == 1);
}
void nonaligned_native_i420() {
  const Json options{{"resolution", "source"}, {"format", "i420"}, {"updateRate", 60}};
  for (const auto conversion : {VideoColorConversion::reaper_sse, VideoColorConversion::reaper_neon}) {
    Fixture f; f.backend->i420 = true; f.backend->width = 808; f.backend->height = 1272;
    f.backend->conversion = conversion;
    try { f.video->open(options, 1); CHECK(false); }
    catch (const Error& error) { CHECK(error.code == "VIDEO_FORMAT_UNSUPPORTED"); }
    const auto name = f.video->open(options, 1, nullptr, true); f.attach(name); f.video->tick();
    const auto cleared = f.cleared();
    for (const auto size : {std::pair{1576, 1272}, {744, 1288}, {808, 1272}, {18, 6}, {2, 2}, {32, 8}}) {
      f.backend->width = size.first; f.backend->height = size.second; f.step();
      CHECK(f.video->state()["stream"] == name && f.video->state()["status"] == "ready");
      CHECK(f.video->state()["width"] == size.first && f.video->state()["height"] == size.second);
      CHECK(f.cleared() == cleared && f.video->diagnostics()["captureFailures"] == 0);
      CHECK(f.video->open(options, 2, nullptr, true) == name);
    }
    CHECK(f.backend->native_reads > 0);
    f.backend->width = 809; f.step();
    CHECK(f.video->state()["status"] == "closed" && f.video->state()["error"] == "VIDEO_FORMAT_CHANGED");
    try { f.video->open(options, 1, nullptr, true); CHECK(false); }
    catch (const Error& error) { CHECK(error.code == "VIDEO_FORMAT_UNSUPPORTED"); }
  }
}
void native_i420_profiles() {
  const Json options{{"format", "i420"}, {"resolution", "source"}, {"updateRate", "auto"}};
  const auto rejected = [&](Fixture& f, const Json& request, const char* code) {
    try { f.video->open(request, 1); CHECK(false); }
    catch (const Error& error) { CHECK(error.code == code); }
  };
  {
    Fixture f;
    CHECK(f.video->capabilities()["formats"] == Json::array({"rgba8"}));
    rejected(f, options, "VIDEO_FORMAT_UNSUPPORTED");
    rejected(f, {{"format", "i420"}}, "INVALID_ARGUMENT");
    rejected(f, {{"format", "yuv"}}, "INVALID_ARGUMENT");
  }
  for (int invalid : {0, 2, 3}) {
    Fixture f; f.backend->i420 = true; f.backend->height = 2; f.backend->matrix = invalid;
    rejected(f, options, "VIDEO_FORMAT_UNSUPPORTED");
  }
  for (int width : {3, 18}) {
    Fixture f; f.backend->i420 = true; f.backend->width = width; f.backend->height = 2;
    rejected(f, options, "VIDEO_FORMAT_UNSUPPORTED");
  }
  {
    Fixture f; f.backend->i420 = true; f.backend->width = 16; f.backend->height = 3;
    rejected(f, options, "VIDEO_FORMAT_UNSUPPORTED");
  }
  {
    Fixture f; f.backend->i420 = true; f.backend->width = 16; f.backend->height = 2;
    f.backend->conversion = VideoColorConversion::unknown;
    rejected(f, options, "VIDEO_FORMAT_UNSUPPORTED");
  }
  for (const auto conversion : {VideoColorConversion::reaper_neon, VideoColorConversion::reaper_sse})
  for (int change = 0; change < 4; ++change) {
    Fixture f; f.backend->i420 = true; f.backend->width = 16; f.backend->height = 2;
    CHECK(f.video->capabilities()["formats"] == Json::array({"rgba8", "i420"}));
    f.backend->conversion = conversion;
    const auto expected = conversion == VideoColorConversion::reaper_neon ? "reaper-neon" : "reaper-sse";
    const auto source = f.video->source_info();
    CHECK(source["colorConversion"] == expected);
    CHECK(source["nativeFormat"] == "i420" && source["colorMatrix"] == "bt709" && source["colorRange"] == "limited");
    const auto name = f.video->open(options, 1); const auto ticket = f.attach(name);
    CHECK(ticket["format"] == "i420" && ticket["maxBytes"] == video_max_frame_bytes && ticket["layoutVersion"] == 3 && ticket["stride"] == 16);
    CHECK(ticket["colorMatrix"] == "bt709" && ticket["colorRange"] == "limited");
    CHECK(ticket["colorConversion"] == expected);
    f.video->tick(); CHECK(f.video->state()["status"] == "ready");
    CHECK(f.video->state()["colorConversion"] == expected);
    CHECK(f.video->diagnostics()["captureFailures"] == 0);
    CHECK(f.video->diagnostics()["producedFrames"].get<int>() >= 2 && f.video->diagnostics()["droppedFrames"] == 0);
    CHECK(f.video->open(options, 2) == name);
    rejected(f, {{"resolution", "source"}}, "VIDEO_PROFILE_CONFLICT");
    if (change == 0) f.backend->i420 = false;
    else if (change == 1) f.backend->matrix = 0;
    else if (change == 2) f.backend->width = 4;
    else f.backend->conversion = conversion == VideoColorConversion::reaper_neon ? VideoColorConversion::reaper_sse : VideoColorConversion::reaper_neon;
    f.step(); CHECK(f.video->state()["status"] == "closed" && f.video->state()["error"] == "VIDEO_FORMAT_CHANGED");
    CHECK(f.streams.info()["streams"].empty());
    const auto fallback = f.video->open({{"resolution", "source"}}, 1);
    CHECK(f.attach(fallback)["format"] == "rgba8");
  }
  {
    StreamHub streams; ReaWeb_StreamDesc desc{}; uint64_t handle = 0;
    desc.size = sizeof(desc); desc.abi_version = REAWEB_STREAM_ABI; desc.format = REAWEB_PIXEL_I420;
    desc.width = desc.height = desc.stride = 2; desc.max_bytes = 6; desc.capacity = 3;
    const Json color{{"colorMatrix", "bt709"}, {"colorRange", "limited"}, {"colorConversion", "reaper-neon"}};
    CHECK(streams.create(REAWEB_FRAME, "i420.external", &desc, &handle) == REAWEB_UNSUPPORTED_FORMAT);
    CHECK(streams.create(REAWEB_FRAME, "i420.unknown", &desc, &handle, true) == REAWEB_UNSUPPORTED_FORMAT);
    auto unknown = color; unknown["colorConversion"] = "unknown";
    CHECK(streams.create(REAWEB_FRAME, "i420.converter", &desc, &handle, true, unknown) == REAWEB_UNSUPPORTED_FORMAT);
    ++desc.max_bytes;
    CHECK(streams.create(REAWEB_FRAME, "i420.invalid", &desc, &handle, true, color) == REAWEB_INVALID_ARGUMENT);
    --desc.max_bytes;
    CHECK(streams.create(REAWEB_FRAME, "i420.valid", &desc, &handle, true, color) == REAWEB_OK);
    CHECK(streams.attach("i420.valid", 1, 0, "http://localhost")["colorMatrix"] == "bt709");
    const std::vector<unsigned char> planes{16, 32, 48, 64, 127, 129};
    StreamBuffer buffer(REAWEB_FRAME, desc, true); StreamBuffer::Packet packet;
    CHECK(buffer.publish(planes.data(), 4, 1, 0) == REAWEB_INVALID_ARGUMENT);
    CHECK(buffer.publish(planes.data(), uint32_t(planes.size()), 2, 0) == REAWEB_OK);
    CHECK(buffer.consume(packet) && packet.sequence == 2 && packet.data == planes);
    buffer.video_timeline = 5;
    CHECK(buffer.publish(planes.data(), 6, 3, 0) == REAWEB_OK);
    buffer.video_timeline = 6;
    CHECK(buffer.publish(planes.data(), 6, 4, 0) == REAWEB_OK);
    CHECK(buffer.consume(packet) && packet.sequence == 4 && packet.layout.timeline == 6 && !packet.discontinuity);
    CHECK(!buffer.consume(packet));
  }
  {
    Fixture f; f.backend->i420 = f.backend->directdraw_hd = true;
    f.backend->width = 1280; f.backend->height = 720; f.backend->matrix = 0;
    f.backend->conversion = VideoColorConversion::reaper_sse;
    const Json source{{"resolution", "source"}};
    CHECK(f.video->source_info()["colorMatrix"] == "bt601");
    rejected(f, options, "VIDEO_FORMAT_UNSUPPORTED");
    const auto native = f.video->open(source, 1, nullptr, true);
    CHECK(f.video->state()["colorConversion"] == "reaper-directdraw");
    try { f.attach(native); CHECK(false); }
    catch (const Error& error) { CHECK(error.code == "UNSUPPORTED_FORMAT"); }
    f.video->discard_unattached(native);
    auto rgba = source; rgba["format"] = "rgba8";
    CHECK(f.attach(f.video->open(rgba, 1, nullptr, true))["format"] == "rgba8");
  }
}
}
int main() {
  try {
    {
      Fixture f;
      bool created = false;
      const auto name = f.video->open(f.profile, 1, &created); CHECK(created);
      CHECK(f.video->open(f.profile, 2, &created) == name && !created);
      f.video->discard_unattached("unrelated"); CHECK(f.video->state()["status"] != "closed");
      f.video->discard_unattached(name); CHECK(f.video->state()["status"] == "closed");
      auto changed = f.profile; changed["width"] = 8;
      const auto fallback = f.video->open(changed, 1, &created); CHECK(created && fallback != name);
      f.attach(fallback);
      f.video->discard_unattached(fallback); CHECK(f.video->state()["status"] != "closed");
      CHECK(f.video->open(changed, 2, &created) == fallback && !created);
    }
    VideoPositionClock clock;
    CHECK(clock.update(10, 1, 1, 1, 0));
    CHECK(!clock.update(10, 1.1, 1, 1, 0));
    CHECK(!clock.update(10, 1.3, 1, 1, 0));
    CHECK(!clock.update(10.32, 1.32, 1, 1, 0));
    CHECK(clock.update(12, 1.34, 1, 1, 0));
    CHECK(clock.update(11, 1.35, 1, 1, 0));
    CHECK(clock.update(11, 1.36, 2, 1, 0));
    CHECK(!clock.update(11, 2, 2, 1, 0));
    CHECK(clock.update(11.01, 2.01, 2, 1, 0));
    CHECK(clock.update(11.01, 2.02, 2, 1, 1));
    CHECK(clock.update(10, 3, 1, 1, 1));
    CHECK(clock.update(9.99, 3.01, 1, 1, 1));
    // Half an hour of stepped audio at each fractional frame rate and speed.
    for (double speed : {0.25, 1., 2., 4.}) for (double fps : {24000./1001, 30000./1001, 60000./1001}) {
      VideoPositionClock playback;
      for (int i = 0; i < 1800 * fps; ++i) {
        const double t = i / fps, head = std::floor(t * 48000 / 512) * 512 / 48000;
        CHECK(playback.update(head * speed, t, 1, speed, 0, .025) == (i == 0));
      }
      CHECK(playback.update(1800 * speed, 1800, 1, speed, 0, .05));
      CHECK(playback.update(1800 * speed, 1800.01, 1, speed * 2, 0, .05));
    }
    CHECK(clock.update(10.1, 3.02, 1, 1, 1));
    {
      Fixture f;
      f.backend->selection = {0, 10, 10, "exact"};
      f.open(); f.ready();
      auto d = f.video->diagnostics();
      CHECK(d["frameSelection"]["alternateProject"] == false);
      auto timeline = d["timelineId"];
      f.backend->alternate = true;
      f.video->tick();
      d = f.video->diagnostics();
      CHECK(d["frameSelection"]["alternateProject"] == true && d["position"] == 3.5);
      CHECK(d["sourceFrameRate"] == 50 && d["timelineId"] != timeline);
      timeline = d["timelineId"];
      f.backend->fx_mode = 2; f.video->tick();
      d = f.video->diagnostics();
      CHECK(d["timelineId"] != timeline && d["frameSelection"]["fxMode"] == 2);
      timeline = d["timelineId"];
      f.backend->cache = 1.5; f.video->tick();
      d = f.video->diagnostics();
      CHECK(d["timelineId"] != timeline && d["frameSelection"]["playbackCacheSeconds"] == 1.5);
      f.backend->alternate = false; f.video->tick();
      CHECK(f.video->state()["position"] == f.state.cursor);
    }
    cache_and_sync();
    pixel_conversion(); downscale_filter(); native_i420_profiles(); nonaligned_native_i420(); source_metadata();
    resolution_profiles(); dynamic_resolution(); dynamic_pending_seek(); scheduler_lifetime(); missing_native_prerequisites(); unused_and_rejection(); sharing_and_lifetime(); clocks_and_invalidations(); source_and_host_changes(); automatic_rate(); fixed_fractional_rates(); automatic_frame_clock();
    std::cout << "Video host rejection, consumer ownership, invalidation, clocks and cleanup passed\n";
  } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
