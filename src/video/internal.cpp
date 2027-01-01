#include "video/internal.hpp"
#include "video/layout.hpp"
#include "video/selection.hpp"
#define WDL_ALLOW_UNSIGNED_DEFAULT_CHAR
#include <wdltypes.h>
#include <video_frame.h>
#include <cmath>
#include <chrono>
#include <cstring>
#include <thread>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <link.h>
#endif

namespace reaweb {
namespace {
constexpr int rgba = static_cast<int>(VideoHostFormat::rgba);
struct Module { unsigned char* base = nullptr; fs::path path; };
Module find_module() {
  Module module;
#ifdef _WIN32
  const auto handle = GetModuleHandleW(L"reaper_video.dll");
  wchar_t path[32768]{};
  if (handle && GetModuleFileNameW(handle, path, 32768)) {
    module.base = reinterpret_cast<unsigned char*>(handle); module.path = path;
  }
#elif defined(__APPLE__)
  for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
    const char* path = _dyld_get_image_name(i);
    if (path && fs::path(path).filename() == "reaper_video.dylib") {
      module.base = reinterpret_cast<unsigned char*>(const_cast<mach_header*>(_dyld_get_image_header(i)));
      module.path = fs::u8path(path); break;
    }
  }
#else
  dl_iterate_phdr([](dl_phdr_info* image, size_t, void* context) {
    if (image->dlpi_name && fs::path(image->dlpi_name).filename() == "reaper_video.so") {
      auto& module = *static_cast<Module*>(context);
      module.base = reinterpret_cast<unsigned char*>(image->dlpi_addr); module.path = fs::u8path(image->dlpi_name); return 1;
    }
    return 0;
  }, &module);
#endif
  return module;
}
template<class T> T read_at(const unsigned char* base, size_t offset) {
  T value{}; std::memcpy(&value, base + offset, sizeof(value)); return value;
}
struct Sources {
  void* buffer = nullptr;
  int allocated = 0, used = 0, granularity = 4096, padding = 0;
  bool owned = false, extra = false;
  unsigned char tail[6]{};
};
static_assert(sizeof(Sources) == 32);
struct FrameRef {
  IVideoFrame* frame;
  ~FrameRef() { if (frame) frame->Release(); }
};
class InternalVideo final : public VideoBackend {
  enum class ReadMode { probe, pixels, planar, native_planar, directdraw };
  const Host& host;
  std::thread::id main = std::this_thread::get_id();
  Module module;
  VideoBuild layout{};
  const VideoBuild* build = nullptr;
  bool leased = false;
  bool has_frame = false;
  int64_t last_index = 0;
  uintptr_t last_frame = 0;
  uint64_t last_source = 0, last_monitor = 0;
  double last_start = 0, last_end = 0, last_copy = 0;
  int last_width = 0, last_height = 0, last_flags = 0;
  VideoSource last_format;
  VideoCacheWindow cache_window;
  template<class T> T api(const char* name) const {
    return reinterpret_cast<T>(host.native_function ? host.native_function(name) : nullptr);
  }
  template<class T> T internal(size_t offset) const { return reinterpret_cast<T>(module.base + offset); }
public:
  explicit InternalVideo(const Host& h) : host(h) { supported(); }
  ~InternalVideo() override { stop(); }
  bool supports_i420() const override {
#if (defined(_WIN64) && (defined(_M_X64) || defined(__x86_64__))) || (defined(__APPLE__) && defined(__aarch64__)) || (defined(__linux__) && defined(__x86_64__))
    return true;
#else
    return false;
#endif
  }
  bool supported() override {
    if (std::this_thread::get_id() != main) return false;
    if (!api<void*>("EnumProjects") || !api<void*>("TimeMap_curFrameRate")) return false;
    const auto loaded = find_module();
    if (loaded.base == module.base && loaded.path == module.path) return build != nullptr;
    leased = false;
    has_frame = false;
    cache_window = {};
    module = loaded;
    build = module.base && resolve_video_layout(module.base, module.path, layout) ? &layout : nullptr;
    return build != nullptr;
  }
  VideoContext context() override {
    VideoContext ctx;
    if (!supported()) return ctx;
    const auto projects = api<void*(*)(int, char*, int)>("EnumProjects");
    ctx.rendering = projects(0x40000000, nullptr, 0) != nullptr;
    if (ctx.rendering) return ctx;
    // The official display can follow another playing tab. GetDisplayState
    // needs both that project and the foreground tab, in that order.
    ctx.project = internal<void*(*)(void**)>(build->active_project)(&ctx.current);
    if (!ctx.project || !ctx.current) return ctx;
    ctx.fps = internal<double(*)(void*)>(build->output_rate)(ctx.project);
    ctx.misc_flags = read_at<int>(module.base, build->misc_flags);
    ctx.fx_mode = read_at<int>(module.base, build->fx_mode);
    ctx.playback_cache = read_at<double>(module.base, build->playback_cache);
    if (!std::isfinite(ctx.playback_cache)) ctx.playback_cache = 0;
    return ctx;
  }
  void stop() override {
    has_frame = false;
    cache_window = {};
    if (!leased) return;
    if (std::this_thread::get_id() == main && find_module().base == module.base) {
      auto window = read_at<void*>(module.base, build->window);
#ifdef _WIN32
      auto visible = read_at<BOOL(WINAPI*)(HWND)>(module.base, build->is_visible);
      module.base[build->visible] = window && visible && visible(static_cast<HWND>(window));
#else
      auto visible = read_at<bool(*)(void*)>(module.base, build->is_visible);
      module.base[build->visible] = window && visible && visible(window);
#endif
    }
    leased = false;
  }
  VideoRead read(const VideoContext& ctx, bool discontinuity, const Capture& capture) override {
    return read_frame(ctx, discontinuity, capture, ReadMode::pixels);
  }
  VideoRead probe(const Probe& report) override {
    return read_frame(context(), true, {}, ReadMode::probe, report);
  }
  VideoRead read_i420(const VideoContext& ctx, bool discontinuity, const Capture& capture) override {
    if (!supports_i420()) return VideoRead::format_unsupported;
    return read_frame(ctx, discontinuity, capture, ReadMode::planar);
  }
  VideoRead read_native_i420(const VideoContext& ctx, bool discontinuity, const Capture& capture) override {
    return read_frame(ctx, discontinuity, capture, ReadMode::native_planar);
  }
  VideoRead read_display_i420(const VideoContext& ctx, bool discontinuity, const Capture& capture) override {
    return read_frame(ctx, discontinuity, capture, ReadMode::directdraw);
  }
  VideoRead read_frame(const VideoContext& ctx, bool discontinuity, const Capture& capture, ReadMode mode, const Probe& report = {}) {
    const bool display = mode == ReadMode::directdraw;
    const bool native_display = display || mode == ReadMode::native_planar;
    const bool planar = native_display || mode == ReadMode::planar;
    if (discontinuity) { has_frame = false; cache_window = {}; }
    if (!build) { stop(); return VideoRead::unsupported; }
    if (ctx.rendering) { stop(); return VideoRead::rendering; }
    auto project = ctx.project;
    const double fps = ctx.fps;
    if (!project || !ctx.current || !std::isfinite(fps) || fps <= 0) { stop(); return VideoRead::empty; }
    module.base[build->visible] = 1; leased = true;
    const auto play = api<int(*)(void*)>("GetPlayStateEx");
    const bool running = play && (play(project) & 1);
    const auto selected = [&]() -> VideoRead {
    Sources sources, monitor;
    const auto destroy = internal<void(*)(void*)>(build->destroy_sources);
    struct Cleanup { Sources& a; Sources& b; void (*destroy)(void*); ~Cleanup() { destroy(&a); destroy(&b); } } cleanup{sources, monitor, destroy};
    int64_t index = -1;
    // The host query already applies output latency, video_delayms, the
    // instantaneous play rate and loop corrections. Do not shift it again.
    const auto query_state = internal<int(*)(void*, int64_t*, double, void*, void*, void*, int, void*)>(build->query)
      (&sources, &index, fps, &monitor, project, ctx.current, 3, nullptr);
    const int misc_flags = ctx.misc_flags;
    VideoSelection selection{query_state, index, index, "monitor", misc_flags};
    const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (sources.used < 0 || monitor.used < 0) return VideoRead::pending;
    if (!sources.used && !monitor.used) return VideoRead::empty;
    // A target exists but its frame may still be decoding. Keep the current
    // picture until the target is verified, without publishing it again.
    const auto waiting = discontinuity && mode != ReadMode::probe ? VideoRead::seeking : VideoRead::pending;
    auto hash = internal<uint64_t(*)(void*, void*)>(build->source_hash);
    auto source_key = sources.used ? hash(&sources, project) : 0;
    auto monitor_key = monitor.used ? hash(&monitor, project) : 0;
    bool has_monitor = monitor.used != 0;
    auto base = read_at<IVideoFrame*>(module.base, build->frame);
    FrameRef cached{nullptr};
    if (sources.used) {
      if (!base) return waiting;
      const auto lookup = internal<IVideoFrame*(*)(uint64_t, int64_t, bool, int64_t*, void*)>(build->cached);
      const bool approximate = cache_window.allow(query_state, index, now, discontinuity, misc_flags);
      int64_t matched_index;
      cached.frame = video_cache_lookup([&](int64_t* match) {
        return lookup(source_key, index, true, match, project);
      }, index, approximate, matched_index);
      if (cached.frame && !video_cache_candidate_ok(query_state, fps, index, matched_index, has_frame, last_index)) {
        cached.frame->Release(); cached.frame = nullptr;
      }
      if (cached.frame == base && matched_index != index) {
        // A decoder can fill the requested index between the exact and
        // approximate calls. In that case the nearest scratch index may
        // belong to an earlier entry. Confirm it before labelling the frame.
        FrameRef check{lookup(source_key, matched_index, true, nullptr, project)};
        if (check.frame != base) {
          cached.frame->Release();
          cached.frame = lookup(source_key, index, true, nullptr, project);
          matched_index = index;
        }
      }
      if (cached.frame == base) {
        selection.match = matched_index == index ? "exact" : "nearest";
        index = matched_index;
      } else if (approximate && index >= 0) {
        const auto match_candidate = [&](int64_t candidate_index, bool require_same_source, const char* path) -> bool {
          if (candidate_index < 0 || candidate_index >= index ||
              !video_cache_distance_ok(query_state, fps, index, candidate_index) ||
              (has_frame && candidate_index < last_index)) return false;
          Sources previous_sources, previous_monitor;
          Cleanup previous_cleanup{previous_sources, previous_monitor, destroy};
          internal<void(*)(void*, void*, int64_t, void*, double, void*, int, void*)>(build->sources_at)
            (project, nullptr, candidate_index, &previous_sources, fps, &previous_monitor, 3, nullptr);
          if (previous_sources.used <= 0 || previous_monitor.used < 0) return false;
          const auto previous_key = hash(&previous_sources, project);
          if (require_same_source && previous_key != source_key) return false;
          const auto previous_monitor_key = previous_monitor.used ? hash(&previous_monitor, project) : 0;
          // A second nearest search here could leave the permitted window
          // and associate a frame with the wrong source/monitor chain.
          FrameRef previous{lookup(previous_key, candidate_index, true, nullptr, project)};
          const auto processed = read_at<IVideoFrame*>(module.base, build->processed);
          const bool monitor_matches = previous_monitor.used
            ? processed && previous_monitor_key == read_at<uint64_t>(module.base, build->monitor_hash)
            : !monitor.used && (!processed || processed == base);
          if (previous.frame == base && monitor_matches &&
              (!has_frame || candidate_index > last_index || previous_key == source_key)) {
            if (cached.frame) cached.frame->Release();
            cached.frame = previous.frame; previous.frame = nullptr;
            selection.match = path;
            index = candidate_index; source_key = previous_key; monitor_key = previous_monitor_key;
            has_monitor = previous_monitor.used != 0;
            return true;
          }
          return false;
        };
        const auto displayed_index = read_at<int64_t>(module.base, build->frame_index);
        if (!match_candidate(displayed_index, !running, "displayed") && running && query_state == 0) {
          for (int64_t lag = 1; lag <= 8 && index >= lag; ++lag) {
            if (index - lag != displayed_index && match_candidate(index - lag, false, "history")) break;
          }
        }
      }
      if (cached.frame != base) return waiting;
    } else if (base || index != read_at<int64_t>(module.base, build->frame_index)) return waiting;
    selection.selected = index;
    auto processed = read_at<IVideoFrame*>(module.base, build->processed);
    if (has_monitor && (!processed || monitor_key != read_at<uint64_t>(module.base, build->monitor_hash))) return waiting;
    auto frame = processed ? processed : base;
    if (!frame) return waiting;
    const auto host_format = static_cast<VideoHostFormat>(frame->get_fmt());
    const bool native_i420 = host_format == VideoHostFormat::yv12;
    bool directdraw_hd = false, directdraw_inferred = false;
    int matrix = -1;
    auto conversion = VideoColorConversion::unknown;
#if (defined(__APPLE__) && defined(__aarch64__)) || (defined(_WIN64) && (defined(_M_X64) || defined(__x86_64__))) || (defined(__linux__) && defined(__x86_64__))
    // The verified module's conversion uses the current project gamut.
    matrix = internal<int(*)(void*)>(build->yuv_gamut)(nullptr);
#if defined(__linux__)
    matrix = (matrix >> 16) & 3;
    if (matrix == 3) matrix = 1;
    if (read_at<int>(module.base, build->converter) == 1 &&
        read_at<unsigned char>(module.base, build->codec_version) == 60) conversion = VideoColorConversion::reaper_sse;
#elif defined(_WIN64)
    const auto codec_version = read_at<unsigned char>(module.base, build->codec_version);
    if (read_at<int>(module.base, build->converter) == 1 &&
        (codec_version == 54 || codec_version == 62)) conversion = VideoColorConversion::reaper_sse;
    if (native_i420 && frame->get_w() >= 1280 && frame->get_h() >= 720 && build->renderer) {
      const auto renderer = read_at<const unsigned char*>(module.base, build->renderer);
      if (renderer) directdraw_hd = read_at<const unsigned char*>(renderer, 0) == module.base + build->directdraw_vtable;
      else {
        // REAPER only creates the renderer when its Video Window is shown.
        const auto settings = read_at<const unsigned char*>(module.base, build->video_colorspace);
        const int flags = settings ? read_at<int>(settings, 0) : 0;
        constexpr int alternate_renderer = 0x50000, yv12_output = 1;
        directdraw_hd = !(flags & alternate_renderer) && (flags & yv12_output);
        directdraw_inferred = directdraw_hd;
      }
    }
#else
    conversion = VideoColorConversion::reaper_neon;
#endif
#endif
    const VideoSource source{host_format, matrix, conversion, directdraw_hd, directdraw_inferred};
    // Inspect the selected frame in place. No pixel consumer exists yet, and a
    // YUY2 or non-BT.709 probe need not allocate a full RGBA conversion.
    if (mode == ReadMode::probe) {
      const int w = frame->get_w(), h = frame->get_h(), stride = frame->get_rowspan();
      if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || stride > 262144 || !frame->get_bits()) return VideoRead::empty;
      const int bytes = native_i420 ? 1 : host_format == VideoHostFormat::yuy2 ? 2 : host_format == VideoHostFormat::rgba ? 4 : 0;
      if (!bytes || stride < w * bytes) return VideoRead::pending;
      report(w, h, source);
      return VideoRead::ready;
    }
    // CPU conversion keeps its verified vector width. Native GPU planes only require even dimensions.
    const bool compatible = display ? directdraw_hd : matrix == 1 && conversion != VideoColorConversion::unknown;
    const bool verified_i420 = native_i420 && compatible &&
      frame->get_w() > 0 && frame->get_h() > 0 && !(frame->get_w() & (native_display ? 1 : 15)) && !(frame->get_h() & 1) &&
      !(frame->get_rowspan() & 1) && frame->get_w() <= 16384 && frame->get_h() <= 16384 &&
      frame->get_rowspan() >= frame->get_w() && frame->get_rowspan() <= 262144 && frame->get_bits();
    if (planar && !verified_i420) return VideoRead::format_unsupported;
#if defined(_WIN64) || (defined(__linux__) && defined(__x86_64__))
    // Convert verified BT.709 planes directly into the output buffer. Avoid
    // a temporary full-size BGRA frame and a second channel swap on Linux.
    const bool use_i420 = planar || (verified_i420 && conversion == VideoColorConversion::reaper_sse);
#else
    const bool use_i420 = planar;
#endif
    const double start = frame->time_start, end = frame->time_end;
    // The query index can advance while REAPER still returns the same cached frame.
    // Its unchanged identity and timestamps must not trigger another capture.
    const bool same_frame = reinterpret_cast<uintptr_t>(frame) == last_frame;
    const int width = frame->get_w(), height = frame->get_h();
    // Idle frames can be edited in place. Refresh periodically even when the
    // host identity is stable. Never coalesce a scrub or a changed project.
    const bool repeat = running ? (index == last_index || same_frame) :
      (query_state == 1 && index == last_index && same_frame && now - last_copy < 0.2);
    if (has_frame && repeat && width == last_width && height == last_height && misc_flags == last_flags &&
        source_key == last_source && monitor_key == last_monitor &&
        start == last_start && end == last_end && host_format == last_format.format &&
        matrix == last_format.matrix && conversion == last_format.conversion &&
        directdraw_hd == last_format.directdraw_hd && directdraw_inferred == last_format.directdraw_inferred)
      return VideoRead::unchanged;
    if (use_i420) {
      capture({reinterpret_cast<const unsigned char*>(frame->get_bits()), frame->get_w(), frame->get_h(), frame->get_rowspan(),
        VideoPixelFormat::i420, source, selection});
    } else {
    // transformFrame consumes this additional reference, including on failure.
    frame->AddRef();
    frame = internal<IVideoFrame*(*)(IVideoFrame*, bool, int, void**, const char*)>(build->transform)
      (frame, false, rgba, nullptr, nullptr);
    FrameRef reference{frame};
    if (!frame) return VideoRead::pending;
    const int w = frame->get_w(), h = frame->get_h(), stride = frame->get_rowspan();
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || stride <= 0 || stride > 262144 || !frame->get_bits()) return VideoRead::empty;
    if (frame->get_fmt() != rgba || stride < int64_t(w) * 4) return VideoRead::pending;
    capture({reinterpret_cast<const unsigned char*>(frame->get_bits()), w, h, stride, VideoPixelFormat::bgra8, source, selection});
    }
    has_frame = true; last_index = index; last_source = source_key; last_monitor = monitor_key;
    last_frame = reinterpret_cast<uintptr_t>(processed ? processed : base);
    last_copy = now; last_width = width; last_height = height; last_flags = misc_flags;
    last_start = start; last_end = end; last_format = source;
    return VideoRead::ready;
    };
    // Read an unseen official frame before display() can replace it with the next one.
    auto displayed = read_at<IVideoFrame*>(module.base, build->processed);
    if (!displayed) displayed = read_at<IVideoFrame*>(module.base, build->frame);
    if (!discontinuity && has_frame && running && displayed &&
        (read_at<int64_t>(module.base, build->frame_index) != last_index ||
         displayed->time_start != last_start || displayed->time_end != last_end) && selected() == VideoRead::ready)
      return VideoRead::ready;
    internal<void(*)()>(build->display)();
    return selected();
  }
};
}
std::unique_ptr<VideoBackend> make_video_backend(const Host& host) { return std::make_unique<InternalVideo>(host); }
}
