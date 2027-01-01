#pragma once
#include "core/core.hpp"

namespace reaweb {
enum class VideoPixelFormat { bgra8, i420 };
enum class VideoColorConversion { unknown, reaper_neon, reaper_sse, reaper_directdraw };
// IVideoFrame::get_fmt() before any readback or display conversion.
enum class VideoHostFormat : int { unknown = 0, rgba = 0x52474241, yv12 = 0x59563132, yuy2 = 0x59555932 };
struct VideoSource {
  VideoHostFormat format = VideoHostFormat::unknown;
  int matrix = -1;
  VideoColorConversion conversion = VideoColorConversion::unknown;
  bool directdraw_hd = false;
  bool directdraw_inferred = false;
};
// Borrowed project handles are valid only during this main-thread tick.
struct VideoContext {
  void* project = nullptr;
  void* current = nullptr;
  double fps = 0;
  int misc_flags = 0, fx_mode = 0;
  double playback_cache = 0;
  bool rendering = false;
};
struct VideoSelection {
  int state = -1;
  int64_t requested = 0, selected = 0;
  const char* match = nullptr;
  int misc_flags = 0;
};
struct VideoImage {
  const unsigned char* pixels = nullptr;
  int width = 0, height = 0, stride = 0;
  VideoPixelFormat format = VideoPixelFormat::bgra8;
  VideoSource source;
  VideoSelection selection;
};
enum class VideoRead { ready, unchanged, pending, seeking, empty, rendering, unsupported, format_unsupported };

// All methods and the borrowed image callback run on REAPER's main thread.
class VideoBackend {
public:
  using Capture = std::function<void(const VideoImage&)>;
  using Probe = std::function<void(int, int, const VideoSource&)>;
  virtual ~VideoBackend() = default;
  virtual bool supported() = 0;
  virtual VideoContext context() = 0;
  virtual bool supports_i420() const { return false; }
  virtual VideoRead read(const VideoContext& ctx, bool discontinuity, const Capture&) = 0;
  virtual VideoRead probe(const Probe& report) {
    return read(context(), true, [&](const VideoImage& image) {
      if (image.pixels && image.width > 0 && image.height > 0 &&
          image.stride >= (image.format == VideoPixelFormat::i420 ? int64_t(image.width) : int64_t(image.width) * 4))
        report(image.width, image.height, image.source);
    });
  }
  virtual VideoRead read_i420(const VideoContext&, bool, const Capture&) { return VideoRead::format_unsupported; }
  virtual VideoRead read_native_i420(const VideoContext& ctx, bool changed, const Capture& capture) { return read_i420(ctx, changed, capture); }
  virtual VideoRead read_display_i420(const VideoContext&, bool, const Capture&) { return VideoRead::format_unsupported; }
  virtual void stop() = 0;
};
std::unique_ptr<VideoBackend> make_video_backend(const Host&);
}
