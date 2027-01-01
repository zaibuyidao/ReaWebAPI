#include "platform/windows/win_video_presenter.hpp"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <wrl.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cmath>
#include <emmintrin.h>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace reaweb {
namespace {
using Microsoft::WRL::ComPtr;
void require(HRESULT hr, const char* message) {
  if (FAILED(hr)) throw Error("VIDEO_RENDERER_UNAVAILABLE", std::string(message) + " (" + std::to_string(static_cast<unsigned long>(hr)) + ")");
}
#ifdef REAWEB_PRECOMPILED_VIDEO
#include "videoVertex.h"
#include "presentRGB.h"
#include "presentI420.h"
#else
#include "video_shader_source.h"
#endif

class CompositionHost final : public WinVideoHost {
public:
  ComPtr<IDCompositionDevice> composition;
  ComPtr<IDCompositionTarget> target;
  const HWND window;
  uint64_t generation = 0;
  const DWORD thread = GetCurrentThreadId();
  explicit CompositionHost(HWND handle) : window(handle) {
    require(DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&composition)), "Cannot create video composition device");
    require(composition->CreateTargetForHwnd(window, FALSE, &target), "Cannot create video composition target");
  }
  ~CompositionHost() override { target->SetRoot(nullptr); composition->Commit(); }
  uint64_t attach(IDCompositionVisual* visual) {
    require(target->SetRoot(visual), "Cannot attach video visual");
    require(composition->Commit(), "Cannot commit video visual");
    return ++generation;
  }
  void detach(uint64_t value) noexcept {
    if (value != generation) return;
    ++generation; target->SetRoot(nullptr); composition->Commit();
  }
};
struct Layout {
  int width = 0, height = 0;
  float x = 0, y = 0;
  std::array<float, 4> uv{0, 0, 1, 1};
  double content_width = 0, content_height = 0;
  bool aspect = true, visible = false;
};
// Hit testing is only a diagnostic hint. A transparent overlay may receive
// mouse input without hiding pixels. Never use this to discard a video frame.
int exposed_points(HWND window, const Layout& layout) {
  if (!layout.visible || !window || !IsWindow(window)) return -1;
  const auto root = GetAncestor(window, GA_ROOT);
  if (!root || !IsWindowVisible(window) || IsIconic(root)) return 0;
  POINT origin{};
  if (!ClientToScreen(window, &origin)) return -1;
  int count = 0;
  for (int j : {1, 3, 5}) for (int i : {1, 3, 5}) {
    const POINT p{origin.x + LONG(layout.x) + i * layout.width / 6,
                  origin.y + LONG(layout.y) + j * layout.height / 6};
    const auto hit = WindowFromPoint(p);
    if (hit && GetAncestor(hit, GA_ROOT) == root) ++count;
  }
  return count;
}
using PresentationClock = std::chrono::steady_clock;
// Per swapchain. DXGI supplies two distinct counters: SyncRefreshCount
// dates the QPC sample and PresentRefreshCount dates a submitted flip.
struct DxgiSampling {
  UINT sync = 0, last_id = 0, last_refresh = 0;
  LONGLONG sync_time = 0;
  double period_ms = 0;
  unsigned intervals = 0;
  bool have_flip = false;
  UINT agreed_id = 0, agreed_sync = 0;
  PresentationClock::time_point agreement{};

  void sample(UINT count, LONGLONG time, double frequency) {
    if (time <= sync_time || frequency <= 0) return;
    const UINT elapsed = count - sync;
    const double ms = sync_time && elapsed && elapsed <= 8
      ? (time - sync_time) * 1000.0 / frequency / elapsed : 0;
    if (ms < 1 || ms > 100) {
      period_ms = 0;
      intervals = 0;
    } else if (!period_ms || std::abs(ms - period_ms) > period_ms * 0.06) {
      period_ms = ms;
      intervals = 1;
    } else {
      period_ms += (ms - period_ms) * 0.15;
      if (intervals < 3) ++intervals;
    }
    sync = count;
    sync_time = time;
  }

  // Avoid immediately asking both APIs for an unchanged, already
  // corroborated sample. Always cross-check jumps and disagreements.
  bool confirm(UINT first, const DXGI_FRAME_STATISTICS_MEDIA& media,
               PresentationClock::time_point now) const {
    if (first == media.PresentCount) return false;
    if (media.PresentCount + 1 != first || media.PresentCount != agreed_id ||
        media.SyncRefreshCount != agreed_sync || intervals < 3) return true;
    const double age = std::chrono::duration<double, std::milli>(now - agreement).count();
    return age >= (std::min)(4.0, period_ms / 4);
  }

  // A skipped ID need not be a dropped frame. Separately identify
  // contiguous submissions bracketed by consecutive DXGI refreshes.
  bool consecutive(UINT id, UINT refresh, size_t skipped) {
    const bool result = have_flip && skipped && id - last_id == skipped + 1 &&
                        refresh - last_refresh == 1;
    last_id = id;
    last_refresh = refresh;
    have_flip = true;
    return result;
  }
};

struct Surface {
  std::atomic<bool> invalidated{false}, failed{false}, redraw{true};
  std::mutex mutex;
  Layout layout;
  ComPtr<IDCompositionDevice> composition;
  ComPtr<IDCompositionVisual> visual;
  bool has_frame = false, statistics_available = false;
  uint64_t submitted = 0, presented = 0, dropped = 0, sequence = 0;
  uint64_t retries = 0, statistics_failures = 0, unobserved = 0;
  double max_observation_gap_ms = 0, refresh_period_ms = 0;
  uint64_t single_refresh_skips = 0;
  PresentationClock::time_point oldest_pending{};
  size_t pending_count = 0;
  double first_presented = 0, last_presented = 0, max_present_ms = 0;
  std::string error;
  // The following resources are owned exclusively by the source worker.
  DxgiSampling sampling;
  ComPtr<IDXGISwapChain1> chain;
  // Reuse views while the actual buffer and processor enumerator match.
  // A resize replaces the chain, and source size changes can replace just
  // the enumerator. Neither invalidation requires flushing the device.
  ComPtr<ID3D11Texture2D> back_buffer;
  ComPtr<ID3D11RenderTargetView> render_target;
  ComPtr<ID3D11VideoProcessorOutputView> video_output;
  void set_back_buffer(ID3D11Texture2D* back) {
    if (back_buffer.Get() == back) return;
    render_target.Reset();
    video_output.Reset();
    back_buffer = back;
  }
  ComPtr<IDXGISwapChainMedia> media;
  ComPtr<IDXGISwapChain2> paced;
  PresentationClock::time_point last_arrival{};
  double interval_ms = 0;
  // Start with room for the second flip. The first arrival gap can
  // include the delay between opening a paused surface and pressing Play.
  std::atomic<UINT> frame_latency{2};
  unsigned cadence_samples = 0;
  HANDLE frame_ready = nullptr;
  bool frame_permitted = false;
  bool content_attached = false;
  bool content_changed = false;
  float visual_x = 0, visual_y = 0;
  int width = 0, height = 0;
  std::chrono::steady_clock::time_point last_sample{};
  uint64_t submitted_sequence = 0, observed_sequence = 0, epoch = 0;
  uint64_t retry_sequence = 0, retry_epoch = 0;
  PresentationClock::time_point retry_started{};
  struct Pending {
    UINT id; uint64_t sequence, epoch; bool clear;
    PresentationClock::time_point submitted = PresentationClock::now();
  };
  std::deque<Pending> pending;
  // The queue is worker-owned. Publish its diagnostic snapshot under mutex.
  void snapshot_pending() {
    pending_count = pending.size();
    oldest_pending = pending.empty() ? PresentationClock::time_point{} : pending.front().submitted;
  }
  void reset_pending() {
    pending.clear();
    retry_sequence = 0;
    sampling = {};
    std::lock_guard<std::mutex> guard(mutex);
    refresh_period_ms = 0;
    snapshot_pending();
  }
  ComPtr<ID3D11VideoProcessorEnumerator> video_enumerator;
  ComPtr<ID3D11VideoProcessor> video_processor;
  uint32_t video_width = 0, video_height = 0;
  int video_output_width = 0, video_output_height = 0;
  bool video_unavailable = false;
};
struct Slot {
  // CPU ownership: free, being copied, queued, retained for redraw.
  // UpdateSubresource has consumed the CPU bytes by the time we retire
  // the frame. Only reuse of its GPU textures has to wait for the query.
  std::atomic<unsigned> status{0};
  std::atomic<bool> gpu_pending{false};
  void retire() {
    gpu_pending = true;
    status = 0;
  }
  std::vector<unsigned char> bytes;
  std::shared_ptr<const std::vector<unsigned char>> storage;
  void stage(const VideoPresentationFrame& frame, bool rgba) {
    if (rgba && frame.storage && frame.storage->data() == frame.data && frame.storage->size() == frame.bytes) {
      storage = frame.storage;
      return;
    }
    storage.reset();
    // Borrowed packets include mixed Web/native delivery and pool pressure.
    if (frame.bytes > bytes.capacity())
      std::vector<unsigned char>(frame.data, frame.data + frame.bytes).swap(bytes);
    else
      bytes.assign(frame.data, frame.data + frame.bytes);
  }
  void discard_queued() {
    storage.reset();
    status = 0;
  }
  uint32_t width = 0, height = 0, texture_width = 0, texture_height = 0;
  uint64_t sequence = 0, epoch = 0;
  uint16_t timeline = 0;
  bool clear = false;
  bool conversion_counted = false;
  std::array<ComPtr<ID3D11Texture2D>, 3> textures;
  std::array<ComPtr<ID3D11ShaderResourceView>, 3> views;
  ComPtr<ID3D11Query> completion;
  ComPtr<ID3D11Texture2D> video_texture;
  ComPtr<ID3D11VideoProcessorEnumerator> input_enumerator;
  ComPtr<ID3D11VideoProcessorInputView> video_input;
  uint32_t video_width = 0, video_height = 0;
  bool video_uploaded = false, shader_uploaded = false;
};
struct Worker {
  const int width, height;
  const bool i420;
  std::atomic<uint64_t> dimensions;
  std::array<Slot, 3> slots;
  std::atomic<bool> stopping{false}, failed{false}, initializing{true};
  std::atomic<uint64_t> epoch{1}, dropped{0}, uploaded{0}, converted{0};
  std::atomic<uint16_t> timeline{0};
  std::mutex surfaces_mutex, wake_mutex;
  HANDLE wake = nullptr, timer = nullptr;
  std::vector<std::shared_ptr<Surface>> surfaces;
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  ComPtr<ID3D11VideoDevice> video_device;
  ComPtr<ID3D11VideoContext> video_context;
  ComPtr<IDXGIFactory2> factory;
  ComPtr<ID3D11SamplerState> sampler;
  ComPtr<ID3D11VertexShader> vertex;
  ComPtr<ID3D11PixelShader> pixel;
  ComPtr<ID3D11Buffer> constants;
  std::vector<unsigned char> video_bytes;
  Slot* current = nullptr;
  uint64_t current_epoch = 1;
  double qpc_frequency = 1;
  Worker(int w, int h, bool yuv) : width(w), height(h), i420(yuv), dimensions((uint64_t(w) << 32) | uint32_t(h)) {
    wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!wake) throw Error("VIDEO_RENDERER_UNAVAILABLE", "Cannot wake video worker");
    timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
  }
  ~Worker() {
    if (timer) CloseHandle(timer);
    CloseHandle(wake);
  }
  void notify() noexcept { SetEvent(wake); }
  void wait_for_work(const std::vector<std::shared_ptr<Surface>>& states, bool retiring) {
    // The auto-reset event retains notifications that arrive just before the
    // wait. A DXGI permit consumed here must be passed on to draw().
    HANDLE handles[MAXIMUM_WAIT_OBJECTS]{wake};
    Surface* waiting[MAXIMUM_WAIT_OBJECTS]{};
    DWORD count = 1;
    bool pending = false, retry = false, multi_frame = false;
    for (const auto& state : states) {
      if (state->invalidated || !state->chain) continue;
      // Arm the permit immediately after Present. It may arrive before
      // the next video frame or before the next statistics poll.
      if (!state->pending.empty() &&
          PresentationClock::now() - state->pending.back().submitted < std::chrono::milliseconds(100))
        pending = true;
      multi_frame |= state->pending.size() > 1 && state->frame_latency == 2;
      if (!state->retry_sequence && state->pending.empty()) continue;
      retry |= state->retry_sequence != 0;
      if (!state->frame_permitted && state->frame_ready && count < MAXIMUM_WAIT_OBJECTS - 1) {
        waiting[count] = state.get();
        handles[count++] = state->frame_ready;
      }
    }
    // No incoming frames and no recent submissions: a stale statistic
    // on an obscured or paused window need not wake us every 4 ms.
    // More than one outstanding flip can invalidate an intermediate
    // statistics sample. Use a shorter interval only during such bursts.
    DWORD timeout = retiring || retry ? 1 : pending ? (multi_frame ? 2 : 4) : 32;
    if (timer && (pending || retry || retiring)) {
      LARGE_INTEGER due{};
      due.QuadPart = -10000LL * timeout;
      if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
        handles[count++] = timer;
        timeout = INFINITE;
      }
    }
    const auto result = WaitForMultipleObjects(count, handles, FALSE, timeout);
    if (result == WAIT_FAILED) throw Error("VIDEO_RENDERER_UNAVAILABLE", "Cannot wait for video viewport");
    if (result < count && waiting[result]) waiting[result]->frame_permitted = true;
  }
  std::vector<std::shared_ptr<Surface>> attached() {
    std::lock_guard<std::mutex> guard(surfaces_mutex);
    return surfaces;
  }
  void fail(const std::string& message) {
    failed = true;
    for (auto& state : attached()) {
      { std::lock_guard<std::mutex> guard(state->mutex); state->error = message; state->has_frame = false; }
      state->failed = true;
    }
  }
#ifndef REAWEB_PRECOMPILED_VIDEO
  ComPtr<ID3DBlob> compile(const char* entry, const char* profile) {
    static std::mutex cache_mutex;
    static std::map<std::string, ComPtr<ID3DBlob>> cache;
    const std::string key = std::string(entry) + ":" + profile;
    {
      std::lock_guard<std::mutex> guard(cache_mutex);
      const auto found = cache.find(key);
      if (found != cache.end()) return found->second;
    }
    ComPtr<ID3DBlob> code, error;
    const HRESULT result = D3DCompile(shaders, std::strlen(shaders), nullptr, nullptr, nullptr, entry, profile,
      D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &error);
    if (FAILED(result)) throw Error("VIDEO_RENDERER_UNAVAILABLE", error ?
      std::string(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize()) : "Cannot compile video shader");
    std::lock_guard<std::mutex> guard(cache_mutex);
    cache[key] = code;
    return code;
  }
#endif
  void initialize() {
    require(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
      nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "Cannot create video D3D device");
    if (i420 && SUCCEEDED(device.As(&video_device))) context.As(&video_context);
    ComPtr<IDXGIDevice> dxgi; require(device.As(&dxgi), "Cannot query video DXGI device");
    ComPtr<IDXGIAdapter> adapter; require(dxgi->GetAdapter(&adapter), "Cannot query video adapter");
    require(adapter->GetParent(IID_PPV_ARGS(&factory)), "Cannot query video factory");
#ifdef REAWEB_PRECOMPILED_VIDEO
    require(device->CreateVertexShader(videoVertex, sizeof(videoVertex), nullptr, &vertex), "Cannot create video vertex shader");
    require(device->CreatePixelShader(i420 ? presentI420 : presentRGB, i420 ? sizeof(presentI420) : sizeof(presentRGB),
      nullptr, &pixel), "Cannot create video pixel shader");
#else
    auto vs = compile("videoVertex", "vs_5_0"), ps = compile(i420 ? "presentI420" : "presentRGB", "ps_5_0");
    require(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex), "Cannot create video vertex shader");
    require(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel), "Cannot create video pixel shader");
#endif
    D3D11_SAMPLER_DESC desc{};
    desc.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    require(device->CreateSamplerState(&desc, &sampler), "Cannot create video sampler");
    D3D11_BUFFER_DESC cb{}; cb.ByteWidth = 32; cb.Usage = D3D11_USAGE_DEFAULT; cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    require(device->CreateBuffer(&cb, nullptr, &constants), "Cannot create video constants");
    for (auto& slot : slots) {
      D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0}; require(device->CreateQuery(&query, &slot.completion), "Cannot create video completion query");
    }
    LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency); qpc_frequency = double(frequency.QuadPart);
  }
  struct Observation {
    UINT id;
    LONGLONG time;
    UINT refresh = 0;
  };
  void record(Surface& state, Observation media, Observation regular) {
    // Media and standard statistics may describe different flips on the
    // same poll. Reconcile both in this chain's submission order, including
    // UINT wraparound. Never infer that an intervening ID was displayed.
    auto consumed = state.pending.begin();
    for (auto it = consumed; it != state.pending.end(); ++it) {
      if (it->id != media.id && it->id != regular.id) continue;
      const auto sample = it->id == media.id ? media : regular;
      const auto skipped = static_cast<size_t>(std::distance(consumed, it));
      state.unobserved += skipped;
      if (it->epoch != epoch || it->clear || sample.time <= 0) state.sampling.have_flip = false;
      else if (state.sampling.consecutive(it->id, sample.refresh, skipped))
        state.single_refresh_skips += skipped;
      consumed = std::next(it);
      if (it->epoch == epoch && it->sequence != state.observed_sequence) {
        state.observed_sequence = it->sequence;
        if (!it->clear) {
          const double time = sample.time / qpc_frequency;
          ++state.presented;
          if (!state.first_presented) state.first_presented = time;
          state.last_presented = (std::max)(state.last_presented, time);
        }
      }
      if (media.id == regular.id) break;
    }
    if (consumed != state.pending.begin()) {
      state.pending.erase(state.pending.begin(), consumed);
      state.snapshot_pending();
    }
  }
  void statistics(Surface& state) {
    if (!state.chain || state.pending.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    const double gap = std::chrono::duration<double, std::milli>(now - state.last_sample).count();
    state.last_sample = now;
    DXGI_FRAME_STATISTICS_MEDIA media{};
    DXGI_FRAME_STATISTICS regular{};
    const bool has_media = state.media && SUCCEEDED(state.media->GetFrameStatisticsMedia(&media));
    // On a jump, ask the second source before retiring any skipped IDs.
    const bool has_regular = (!has_media || state.sampling.confirm(state.pending.front().id, media, now)) &&
      SUCCEEDED(state.chain->GetFrameStatistics(&regular));
    if (has_regular && has_media && regular.PresentCount == media.PresentCount &&
        regular.SyncRefreshCount == media.SyncRefreshCount) {
      state.sampling.agreed_id = media.PresentCount;
      state.sampling.agreed_sync = media.SyncRefreshCount;
      state.sampling.agreement = now;
    } else if (!has_media || has_regular) {
      state.sampling.agreement = {};
    }
    std::lock_guard<std::mutex> guard(state.mutex);
    state.max_observation_gap_ms = (std::max)(state.max_observation_gap_ms, gap);
    state.statistics_available = has_media || has_regular;
    if (!state.statistics_available) {
      ++state.statistics_failures;
      state.sampling = {};
      state.refresh_period_ms = 0;
      return;
    }
    state.sampling.sample(has_media ? media.SyncRefreshCount : regular.SyncRefreshCount,
                          has_media ? media.SyncQPCTime.QuadPart : regular.SyncQPCTime.QuadPart, qpc_frequency);
    state.refresh_period_ms = state.sampling.intervals >= 3 ? state.sampling.period_ms : 0;
    const Observation a{media.PresentCount, media.SyncQPCTime.QuadPart, media.PresentRefreshCount};
    const Observation b{regular.PresentCount, regular.SyncQPCTime.QuadPart, regular.PresentRefreshCount};
    record(state, has_media ? a : b, has_regular ? b : a);
  }
  void release_surface(Surface& state, bool detach = true) {
    if (detach) {
      state.visual->SetContent(nullptr); state.composition->Commit();
      state.content_attached = false;
    }
    if (state.frame_ready) { CloseHandle(state.frame_ready); state.frame_ready = nullptr; }
    state.frame_permitted = false;
    state.set_back_buffer(nullptr);
    state.reset_pending(); state.paced.Reset(); state.media.Reset(); state.chain.Reset();
  }
  void upload_video(Slot& slot) {
    if (!slot.video_texture || slot.video_width != slot.width || slot.video_height != slot.height) {
      slot.video_input.Reset(); slot.input_enumerator.Reset();
      slot.video_texture.Reset();
      D3D11_TEXTURE2D_DESC desc{}; desc.Width = slot.width; desc.Height = slot.height;
      desc.MipLevels = desc.ArraySize = 1; desc.SampleDesc.Count = 1;
      desc.Format = DXGI_FORMAT_NV12; desc.BindFlags = D3D11_BIND_DECODER;
      require(device->CreateTexture2D(&desc, nullptr, &slot.video_texture), "Cannot allocate video processor input");
      slot.video_width = slot.width; slot.video_height = slot.height;
    }
    if (!slot.video_uploaded) {
      const size_t y_size = size_t(slot.width) * slot.height, c_size = y_size / 4;
      video_bytes.resize(y_size + c_size * 2);
      std::memcpy(video_bytes.data(), slot.bytes.data(), y_size);
      const auto* u = slot.bytes.data() + y_size; const auto* v = u + c_size;
      auto* chroma = video_bytes.data() + y_size; size_t i = 0;
      for (; i + 16 <= c_size; i += 16) {
        const auto a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(u + i));
        const auto b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + i));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(chroma + i * 2), _mm_unpacklo_epi8(a, b));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(chroma + i * 2 + 16), _mm_unpackhi_epi8(a, b));
      }
      for (; i < c_size; ++i) { chroma[i * 2] = u[i]; chroma[i * 2 + 1] = v[i]; }
      context->UpdateSubresource(slot.video_texture.Get(), 0, nullptr, video_bytes.data(), slot.width, 0);
      slot.video_uploaded = true;
    }
  }
  bool draw_video(Surface& state, Slot& slot, ID3D11Texture2D* back, const std::array<float, 4>& uv) {
    if (!video_device || !video_context || !slot.video_uploaded) return false;
    const bool changed = state.video_width != slot.width || state.video_height != slot.height ||
      state.video_output_width != state.width || state.video_output_height != state.height;
    if (changed) {
      state.video_output.Reset();
      state.video_processor.Reset(); state.video_enumerator.Reset(); state.video_unavailable = false;
      state.video_width = slot.width; state.video_height = slot.height;
      state.video_output_width = state.width; state.video_output_height = state.height;
    }
    if (state.video_unavailable) return false;
    try {
      if (!state.video_processor) {
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc{};
        desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        desc.InputWidth = slot.width; desc.InputHeight = slot.height;
        desc.OutputWidth = state.width; desc.OutputHeight = state.height;
        desc.InputFrameRate = desc.OutputFrameRate = {60, 1}; desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        require(video_device->CreateVideoProcessorEnumerator(&desc, &state.video_enumerator), "Cannot enumerate video scaling");
        UINT input = 0, output = 0;
        require(state.video_enumerator->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &input), "Cannot query video input");
        require(state.video_enumerator->CheckVideoProcessorFormat(DXGI_FORMAT_B8G8R8A8_UNORM, &output), "Cannot query video output");
        if (!(input & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT) || !(output & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT)) {
          state.video_unavailable = true; return false;
        }
        require(video_device->CreateVideoProcessor(state.video_enumerator.Get(), 0, &state.video_processor), "Cannot create video scaler");
        auto* processor = state.video_processor.Get();
        video_context->VideoProcessorSetStreamFrameFormat(processor, 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        video_context->VideoProcessorSetStreamAutoProcessingMode(processor, 0, FALSE);
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE color{}; color.YCbCr_Matrix = 1;
        color.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        video_context->VideoProcessorSetStreamColorSpace(processor, 0, &color);
        color.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        video_context->VideoProcessorSetOutputColorSpace(processor, &color);
        D3D11_VIDEO_COLOR black{}; black.RGBA.A = 1;
        video_context->VideoProcessorSetOutputBackgroundColor(processor, FALSE, &black);
      }
      if (!slot.video_input || slot.input_enumerator.Get() != state.video_enumerator.Get()) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC in_desc{};
        in_desc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        require(video_device->CreateVideoProcessorInputView(slot.video_texture.Get(), state.video_enumerator.Get(),
          &in_desc, slot.video_input.ReleaseAndGetAddressOf()), "Cannot create video processor input");
        slot.input_enumerator = state.video_enumerator;
      }
      state.set_back_buffer(back);
      if (!state.video_output) {
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC out_desc{};
        out_desc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        require(video_device->CreateVideoProcessorOutputView(back, state.video_enumerator.Get(),
          &out_desc, &state.video_output), "Cannot create video processor output");
      }
      const auto round = [](double value) { return LONG(std::lround(value)); };
      RECT source{round((std::max)(0.f, uv[0]) * slot.width), round((std::max)(0.f, uv[1]) * slot.height),
        round((std::min)(1.f, uv[0] + uv[2]) * slot.width), round((std::min)(1.f, uv[1] + uv[3]) * slot.height)};
      RECT destination{round((std::max)(0.f, -uv[0] / uv[2]) * state.width), round((std::max)(0.f, -uv[1] / uv[3]) * state.height),
        round((std::min)(1.f, (1 - uv[0]) / uv[2]) * state.width), round((std::min)(1.f, (1 - uv[1]) / uv[3]) * state.height)};
      if (source.left >= source.right || source.top >= source.bottom || destination.left >= destination.right || destination.top >= destination.bottom) return false;
      RECT target{0, 0, state.width, state.height}; auto* processor = state.video_processor.Get();
      video_context->VideoProcessorSetStreamSourceRect(processor, 0, TRUE, &source);
      video_context->VideoProcessorSetStreamDestRect(processor, 0, TRUE, &destination);
      video_context->VideoProcessorSetOutputTargetRect(processor, TRUE, &target);
      D3D11_VIDEO_PROCESSOR_STREAM stream{}; stream.Enable = TRUE; stream.pInputSurface = slot.video_input.Get();
      require(video_context->VideoProcessorBlt(processor, state.video_output.Get(), 0, 1, &stream), "Cannot scale video frame");
      return true;
    } catch (const Error&) {
      state.video_unavailable = true; return false;
    }
  }
  void retry_present(Surface& state, const Slot& slot) {
    if (!slot.clear && state.submitted_sequence != slot.sequence &&
        (state.retry_sequence != slot.sequence || state.retry_epoch != slot.epoch)) {
      state.retry_started = PresentationClock::now();
      state.retry_sequence = slot.sequence;
      state.retry_epoch = slot.epoch;
      std::lock_guard<std::mutex> guard(state.mutex);
      ++state.retries;
    }
    state.redraw = true;
  }
  bool draw(Surface& state, Slot& slot, bool fresh) {
    if (state.invalidated || state.failed || slot.epoch != epoch || slot.timeline != timeline) return false;
    Layout layout; bool redraw;
    { std::lock_guard<std::mutex> guard(state.mutex); layout = state.layout; redraw = state.redraw.exchange(false); }
    if (!layout.visible || !layout.width || !layout.height) {
      state.retry_sequence = 0;
      if (state.content_attached) { state.visual->SetContent(nullptr); state.composition->Commit(); state.content_attached = false; }
      return false;
    }
    if (!fresh && !redraw) return false;
    if (state.retry_sequence && (state.retry_sequence != slot.sequence || state.retry_epoch != slot.epoch)) {
      if (state.retry_epoch == slot.epoch) { std::lock_guard<std::mutex> guard(state.mutex); ++state.dropped; }
      state.retry_sequence = 0;
    }
    const bool resized = state.width != layout.width || state.height != layout.height;
    if (!state.chain || resized) {
      // Keep the displayed swapchain attached until its replacement has a frame.
      release_surface(state, false);
      DXGI_SWAP_CHAIN_DESC1 desc{}; desc.Width = layout.width; desc.Height = layout.height; desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      desc.SampleDesc.Count = 1; desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount = 3;
      desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
      desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL; desc.Scaling = DXGI_SCALING_STRETCH;
      // Both shaders and the processor fill the clipped viewport, including
      // letterboxing, with opaque video. No per-pixel blending is needed.
      desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
      require(factory->CreateSwapChainForComposition(device.Get(), &desc, nullptr, &state.chain), "Cannot create video viewport swapchain");
      require(state.chain.As(&state.paced), "Cannot configure video viewport latency");
      require(state.paced->SetMaximumFrameLatency(state.frame_latency.load()), "Cannot bound video viewport latency");
      state.frame_ready = state.paced->GetFrameLatencyWaitableObject();
      if (!state.frame_ready) throw Error("VIDEO_RENDERER_UNAVAILABLE", "Cannot monitor video viewport availability");
      state.chain.As(&state.media); state.width = layout.width; state.height = layout.height;
      state.content_changed = true;
    }
    if (fresh && !slot.clear) {
      // One queued flip is sufficient for film rates. At 50/60 fps the
      // next upload can arrive just before the compositor releases a buffer.
      // Estimate wall cadence so variable playback rates work as well.
      const auto now = PresentationClock::now();
      const double delta = std::chrono::duration<double, std::milli>(now - state.last_arrival).count();
      state.last_arrival = now;
      if (delta > 100) { state.interval_ms = 0; state.cadence_samples = 0; }
      else if (delta > 0 && state.cadence_samples < 1) ++state.cadence_samples;
      else if (delta > 0) {
        if (state.cadence_samples < 4) ++state.cadence_samples;
        state.interval_ms = state.interval_ms ? (7 * state.interval_ms + delta) / 8 : delta;
        const UINT limit = state.interval_ms < 22 ? 2 :
          state.cadence_samples >= 4 && state.interval_ms > 27 ? 1 : state.frame_latency.load();
        if (limit != state.frame_latency && SUCCEEDED(state.paced->SetMaximumFrameLatency(limit)))
          state.frame_latency = limit;
      }
    }
    if (!state.frame_permitted) {
      const auto ready = WaitForSingleObject(state.frame_ready, 0);
      if (ready == WAIT_TIMEOUT) {
        retry_present(state, slot);
        return false;
      }
      if (ready != WAIT_OBJECT_0) throw Error("VIDEO_RENDERER_UNAVAILABLE", "Cannot poll video viewport availability");
      state.frame_permitted = true;
    }
    ComPtr<ID3D11Texture2D> back; require(state.chain->GetBuffer(0, IID_PPV_ARGS(&back)), "Cannot get video viewport buffer");
    auto uv = layout.uv;
    if (layout.aspect && layout.content_width > 0 && layout.content_height > 0) {
      const double fit = (std::min)(layout.content_width / slot.width, layout.content_height / slot.height);
      const double fw = fit * slot.width / layout.content_width, fh = fit * slot.height / layout.content_height;
      uv = {float((uv[0] - (1 - fw) / 2) / fw), float((uv[1] - (1 - fh) / 2) / fh), float(uv[2] / fw), float(uv[3] / fh)};
    }
    if (!draw_video(state, slot, back.Get(), uv)) {
      state.set_back_buffer(back.Get());
      if (!state.render_target)
        require(device->CreateRenderTargetView(back.Get(), nullptr, &state.render_target), "Cannot create video viewport target");
      D3D11_VIEWPORT viewport{0, 0, float(layout.width), float(layout.height), 0, 1}; context->RSSetViewports(1, &viewport);
      if (!slot.shader_uploaded) upload_shader(slot);
      float values[8]={float(layout.width),float(layout.height),float(slot.width),float(slot.height),uv[0]*slot.width,uv[1]*slot.height,uv[2]*slot.width,uv[3]*slot.height};
      context->UpdateSubresource(constants.Get(), 0, nullptr, values, 0, 0); auto* cb=constants.Get(); context->PSSetConstantBuffers(0,1,&cb);
      context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); context->VSSetShader(vertex.Get(),nullptr,0); context->PSSetShader(pixel.Get(),nullptr,0);
      ID3D11ShaderResourceView* views[] = {slot.views[0].Get(), slot.views[1].Get(), slot.views[2].Get()};
      const UINT plane_count = i420 ? 3 : 1;
      context->PSSetShaderResources(0, plane_count, views);
      auto* filter = sampler.Get(); context->PSSetSamplers(0, 1, &filter);
      auto* render_target = state.render_target.Get(); context->OMSetRenderTargets(1, &render_target, nullptr);
      context->Draw(3, 0);
      ID3D11ShaderResourceView* empty[3]{};
      context->PSSetShaderResources(0, plane_count, empty); context->OMSetRenderTargets(0, nullptr, nullptr);
    }
    if (i420 && !slot.conversion_counted) { slot.conversion_counted = true; ++converted; }
    if (state.invalidated || slot.epoch != epoch || slot.timeline != timeline) return true;
    // Upload and conversion can span a refresh under load.
    statistics(state);
    const auto started=std::chrono::steady_clock::now();
    // A replacement must have a front buffer before the visual switches to it.
    const HRESULT result=state.chain->Present(state.content_changed ? 0 : 1,DXGI_PRESENT_DO_NOT_WAIT);
    {std::lock_guard<std::mutex> guard(state.mutex);state.max_present_ms=(std::max)(state.max_present_ms,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count());}
    if (result == DXGI_ERROR_WAS_STILL_DRAWING) { retry_present(state, slot); return true; }
    require(result,"Cannot present video viewport");
    state.frame_permitted=false;
    state.retry_sequence=0;
    {std::lock_guard<std::mutex> guard(state.mutex);state.has_frame=!slot.clear;state.sequence=slot.sequence;}
    UINT id=0; require(state.chain->GetLastPresentCount(&id),"Cannot query video submission");
    if(state.submitted_sequence!=slot.sequence){state.submitted_sequence=slot.sequence;std::lock_guard<std::mutex> guard(state.mutex);if(!slot.clear)++state.submitted;}
    if (state.pending.empty()) state.last_sample = std::chrono::steady_clock::now();
    state.pending.push_back({id, slot.sequence, slot.epoch, slot.clear});
    {
      std::lock_guard<std::mutex> guard(state.mutex);
      if (state.pending.size() > 64) { state.pending.pop_front(); ++state.unobserved; }
      state.snapshot_pending();
    }
    if(!state.content_attached||state.content_changed||state.visual_x!=layout.x||state.visual_y!=layout.y){
      require(state.visual->SetOffsetX(layout.x),"Cannot position video viewport");require(state.visual->SetOffsetY(layout.y),"Cannot position video viewport");
      require(state.visual->SetContent(state.chain.Get()),"Cannot set video viewport content");require(state.composition->Commit(),"Cannot commit video viewport");
      state.content_attached=true;state.content_changed=false;state.visual_x=layout.x;state.visual_y=layout.y;
    }
    return true;
  }
  void upload_shader(Slot& slot) {
    // RGBA uses integer loads clipped to the current frame. Keep a larger
    // allocation across e.g. 4K -> portrait -> 4K. The planar shader uses
    // normalized coordinates and still requires exact-size planes.
    const bool allocate = i420 ? slot.texture_width != slot.width || slot.texture_height != slot.height
                               : slot.texture_width < slot.width || slot.texture_height < slot.height;
    if (allocate) {
      slot.views = {}; slot.textures = {};
      for (int plane = 0; plane < (i420 ? 3 : 1); ++plane) {
        D3D11_TEXTURE2D_DESC tex{};
        tex.Width = plane ? slot.width / 2 : slot.width; tex.Height = plane ? slot.height / 2 : slot.height;
        tex.MipLevels = tex.ArraySize = 1; tex.SampleDesc.Count = 1;
        tex.Format = i420 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
        tex.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        require(device->CreateTexture2D(&tex, nullptr, &slot.textures[plane]), "Cannot allocate shared video texture");
        require(device->CreateShaderResourceView(slot.textures[plane].Get(), nullptr, &slot.views[plane]), "Cannot create shared video view");
      }
      slot.texture_width = slot.width; slot.texture_height = slot.height;
    }
    if (i420) {
      const size_t luma_bytes = size_t(slot.width) * slot.height;
      const auto* data = slot.bytes.data();
      context->UpdateSubresource(slot.textures[0].Get(), 0, nullptr, data, slot.width, 0);
      context->UpdateSubresource(slot.textures[1].Get(), 0, nullptr, data + luma_bytes, slot.width / 2, 0);
      context->UpdateSubresource(slot.textures[2].Get(), 0, nullptr, data + luma_bytes + luma_bytes / 4, slot.width / 2, 0);
    } else {
      const D3D11_BOX frame{0, 0, 0, slot.width, slot.height, 1};
      const bool full = slot.width == slot.texture_width && slot.height == slot.texture_height;
      const auto* pixels = slot.storage ? slot.storage->data() : slot.bytes.data();
      context->UpdateSubresource(slot.textures[0].Get(), 0, full ? nullptr : &frame, pixels, slot.width * 4, 0);
      // D3D11 has consumed the CPU data. Do not pin a transport message
      // through presentation retries, paused redraws or GPU retirement.
      slot.storage.reset();
    }
    slot.shader_uploaded = true;
  }
  void upload(Slot& slot) {
    slot.video_uploaded = slot.shader_uploaded = slot.conversion_counted = false;
    if (video_device && video_context) {
      try { upload_video(slot); } catch (const Error&) { slot.video_uploaded = false; }
    }
    if (!slot.video_uploaded) upload_shader(slot);
    dimensions.store((uint64_t(slot.width) << 32) | slot.height);
    ++uploaded;
  }
  void draw_surfaces(const std::vector<std::shared_ptr<Surface>>& states, Slot& slot, bool fresh, bool retry_only = false) {
    bool commands = fresh;
    for (auto& state : states) {
      if (retry_only && (state->retry_sequence != slot.sequence || state->retry_epoch != slot.epoch)) continue;
      try { commands = draw(*state, slot, fresh) || commands; }
      catch (const std::exception& error) {
        require(device->GetDeviceRemovedReason(), "Video D3D device was removed");
        { std::lock_guard<std::mutex> guard(state->mutex); state->error = error.what(); state->has_frame = false; }
        state->failed = true; release_surface(*state); commands = true;
      }
    }
    if (commands) { context->End(slot.completion.Get()); context->Flush(); }
  }
  // Only claim queued slots under the same lock used for seek eviction.
  // Neither GPU work nor copying the frame holds this lock.
  Slot* take_next(bool& waiting_for_gpu) {
    std::lock_guard<std::mutex> lock(wake_mutex);
    Slot* next = nullptr;
    for (auto& slot : slots) if (slot.status == 2) {
      if (slot.epoch != epoch || slot.timeline != timeline) slot.discard_queued();
      else if (!next || slot.sequence < next->sequence) next = &slot;
    }
    // Do not let a newer, ready slot overtake the oldest queued frame.
    waiting_for_gpu = next && next->gpu_pending;
    if (waiting_for_gpu) return nullptr;
    if (next) next->status = 3;
    return next;
  }
  Slot* reserve(uint16_t next_timeline, uint64_t next_epoch) {
    std::lock_guard<std::mutex> lock(wake_mutex);
    timeline = next_timeline;
    Slot* selected = nullptr;
    for (auto& slot : slots) {
      if (slot.status == 2 && (slot.timeline != next_timeline || slot.epoch != next_epoch)) slot.discard_queued();
      if (slot.status == 0 && (!selected || (selected->gpu_pending && !slot.gpu_pending)))
        selected = &slot;
    }
    if (selected) selected->status = 1;
    return selected;
  }
  void run() noexcept {
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try {
      initialize();
      initializing = false;
      while(!stopping&&!failed){
        require(device->GetDeviceRemovedReason(),"Video D3D device was removed");
        auto states=attached();
        for (auto& state : states) if (!state->invalidated) statistics(*state);
        if(current_epoch!=epoch){
          current_epoch=epoch;if(current){current->retire();current=nullptr;}
          for(auto& state:states){state->visual->SetContent(nullptr);state->composition->Commit();state->content_attached=false;state->reset_pending();state->redraw=true;std::lock_guard<std::mutex> guard(state->mutex);state->has_frame=false;}
        }
        // Give a busy single viewport a bounded chance to present the
        // retained frame. Never make another viewport wait, or delay a seek.
        const bool defer = current && states.size() == 1 && !states.front()->invalidated &&
          states.front()->retry_sequence == current->sequence && states.front()->retry_epoch == current->epoch &&
          current->epoch == epoch && current->timeline == timeline &&
          PresentationClock::now() - states.front()->retry_started <
            std::chrono::milliseconds(states.front()->frame_latency == 2 ? 18 : 8);
        bool waiting_for_gpu = false;
        auto* next = defer ? nullptr : take_next(waiting_for_gpu);
        if (next) {
          // A change of source dimensions does not invalidate the retained
          // texture. Retry it before uploading its successor on this timeline.
          if (current && current->epoch == next->epoch && current->timeline == next->timeline)
            draw_surfaces(states, *current, false, true);
          if (current) current->retire();
          current = next;
          upload(*next);
        }
        // Always fence a fresh upload, even if a seek arrived while it was in flight.
        if (current && (next || (current->timeline == timeline && current->epoch == epoch)))
          draw_surfaces(states, *current, next != nullptr);
        bool retiring = false;
        for (auto& slot : slots) if (slot.gpu_pending) {
          const auto result = context->GetData(slot.completion.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
          require(result, "Cannot retire video texture");
          if (result == S_OK) slot.gpu_pending = false;
          else retiring = true;
        }
        std::vector<std::shared_ptr<Surface>> removed;
        {std::lock_guard<std::mutex> guard(surfaces_mutex);for(auto it=surfaces.begin();it!=surfaces.end();)if((*it)->invalidated){removed.push_back(*it);it=surfaces.erase(it);}else ++it;}
        for(auto& state:removed)release_surface(*state);
        if (!stopping && ((waiting_for_gpu && retiring) || (defer && states.front()->retry_sequence) ||
            std::none_of(slots.begin(), slots.end(), [](const Slot& s) { return s.status == 2; })))
          wait_for_work(states, retiring);
      }
    }catch(const std::exception& error){fail(error.what());}
    for(auto& state:attached())release_surface(*state);
    if(context){context->ClearState();context->Flush();}
    for (auto& slot : slots) { slot.views = {}; slot.textures = {}; slot.video_input.Reset(); slot.input_enumerator.Reset(); slot.video_texture.Reset(); slot.completion.Reset(); }
    constants.Reset();sampler.Reset();vertex.Reset();pixel.Reset();factory.Reset();video_context.Reset();video_device.Reset();context.Reset();device.Reset();
    CoUninitialize();
  }
};
class Source final : public VideoPresentationSource {
public:
  std::shared_ptr<Worker> worker;
  Source(int width,int height,bool i420):worker(std::make_shared<Worker>(width,height,i420)) {
    std::thread([state=worker]{state->run();}).detach();
  }
  ~Source() override{worker->stopping=true;worker->notify();}
  void submit(const VideoPresentationFrame& frame) override {
    if(worker->failed||worker->stopping)return;
    if(!frame.data||!frame.bytes){++worker->epoch;worker->notify();return;}
    const uint32_t width=frame.width?frame.width:uint32_t(worker->width),height=frame.height?frame.height:uint32_t(worker->height);
    if(!width||!height||width>8192||height>8192||uint64_t(width)*height>10485760||
       (worker->i420&&((width&1)||(height&1)))||(frame.stride&&frame.stride!=width*(worker->i420?1:4))||
       frame.bytes!=size_t(width)*height*(worker->i420?3:8)/2){worker->fail("Invalid native video frame dimensions");return;}
    const uint64_t epoch=frame.discontinuity?++worker->epoch:worker->epoch.load();
    Slot* selected = worker->reserve(frame.timeline, epoch);
    if(!selected){++worker->dropped;return;}
    try {
      selected->stage(frame, !worker->i420);
    }
    catch(const std::exception& error){selected->status=0;worker->fail(error.what());return;}
    selected->width=width;selected->height=height;selected->timeline=frame.timeline;
    selected->sequence = frame.sequence; selected->epoch = epoch; selected->clear = frame.discontinuity;
    { std::lock_guard<std::mutex> lock(worker->wake_mutex); selected->status = 2; }
    worker->notify();
  }
};
class Presenter final : public WinVideoPresenter {
  std::shared_ptr<CompositionHost> host_;
  std::shared_ptr<Source> source_;
  std::shared_ptr<Surface> state_=std::make_shared<Surface>();
  uint64_t generation_=0;
  Json layout_;
  RECT bounds_{};
  double scale_=1;
  bool visible_=false;
public:
  Presenter(std::shared_ptr<CompositionHost> host,std::shared_ptr<Source> source):host_(std::move(host)),source_(std::move(source)) {
    state_->composition=host_->composition;require(host_->composition->CreateVisual(&state_->visual),"Cannot create native video visual");generation_=host_->attach(state_->visual.Get());
    {std::lock_guard<std::mutex> guard(source_->worker->surfaces_mutex);source_->worker->surfaces.push_back(state_);}source_->worker->notify();
  }
  ~Presenter() override{invalidate();}
  std::shared_ptr<VideoPresentationSource> source()const override{return source_;}
  bool closed()const override{return state_->invalidated||state_->failed||source_->worker->failed;}
  void detach_view()noexcept override{host_->detach(generation_);}
  void invalidate()noexcept override{state_->invalidated=true;if(GetCurrentThreadId()==host_->thread)detach_view();source_->worker->notify();}
  void layout(const Json& value)override{layout_=value;update_view(bounds_,scale_,visible_);}
  void update_view(const RECT& bounds,double scale,bool visible)override {
    bounds_=bounds;scale_=scale;visible_=visible;
    if(closed()){detach_view();return;}
    Layout next;
    if(layout_.is_object()&&scale>0&&std::isfinite(scale)){
      const auto& rect=layout_.at("rect");const auto& clip=layout_.at("clip");
      double x=rect.at("x"),y=rect.at("y"),w=rect.at("width"),h=rect.at("height");
      const double left=(std::max)({x,clip.at("x").get<double>(),0.0});const double top=(std::max)({y,clip.at("y").get<double>(),0.0});
      const double right=(std::min)({x+w,clip.at("x").get<double>()+clip.at("width").get<double>(),(bounds.right-bounds.left)/scale});
      const double bottom=(std::min)({y+h,clip.at("y").get<double>()+clip.at("height").get<double>(),(bounds.bottom-bounds.top)/scale});
      if(w>0&&h>0&&right>left&&bottom>top){
        next.content_width=w;next.content_height=h;next.aspect=layout_.value("preserveAspect",true);
        next.width=int(std::ceil((right-left)*scale));next.height=int(std::ceil((bottom-top)*scale));
        if(next.width>8192||next.height>8192||uint64_t(next.width)*next.height>10485760)throw Error("VIDEO_PIXEL_BUDGET","Native video viewport exceeds the pixel budget");
        next.x=float(bounds.left+left*scale);next.y=float(bounds.top+top*scale);next.uv={float((left-x)/w),float((top-y)/h),float((right-left)/w),float((bottom-top)/h)};next.visible=visible;
      }
    }
    {std::lock_guard<std::mutex> guard(state_->mutex);const auto& old=state_->layout;if(old.width==next.width&&old.height==next.height&&old.x==next.x&&old.y==next.y&&old.uv==next.uv&&old.content_width==next.content_width&&old.content_height==next.content_height&&old.aspect==next.aspect&&old.visible==next.visible)return;state_->layout=next;state_->redraw=true;}
    source_->worker->notify();
  }
  Json diagnostics()const override {
    Layout layout;
    { std::lock_guard<std::mutex> guard(state_->mutex); layout = state_->layout; }
    const auto exposed = exposed_points(host_->window, layout);
    std::lock_guard<std::mutex> guard(state_->mutex);
    const bool available = state_->statistics_available;
    const double pending_ms = state_->pending_count
      ? std::chrono::duration<double, std::milli>(PresentationClock::now() - state_->oldest_pending).count() : 0;
    const auto dimensions=source_->worker->dimensions.load();
    const auto source_drops=source_->worker->dropped.load();
    return {{"renderer","native-d3d11"},{"closed",closed()},{"hasFrame",state_->has_frame},{"submittedFrames",state_->submitted},
      {"presentedFrames",available?Json(state_->presented):Json(nullptr)},{"droppedFrames",state_->dropped+source_drops},
      {"sourceWidth",uint32_t(dimensions>>32)},{"sourceHeight",uint32_t(dimensions)},{"sequence",state_->sequence},
      {"sourceUploadedFrames",source_->worker->uploaded.load()},{"sourceConvertedFrames",source_->worker->converted.load()},{"sourceDroppedFrames",source_drops},
      {"initializing",source_->worker->initializing.load() && !closed()},
      {"maximumFrameLatency",state_->frame_latency.load()},
      {"refreshPeriodMs",state_->refresh_period_ms ? Json(state_->refresh_period_ms) : Json(nullptr)},
      {"singleRefreshSkips",state_->single_refresh_skips},
      {"exposedSamplePoints",exposed < 0 ? Json(nullptr) : Json(exposed)},
      {"pendingPresents",state_->pending_count},{"oldestPendingPresentMs",pending_ms},
      {"presentationRetries",state_->retries},{"unobservedPresents",state_->unobserved},
      {"statisticsFailures",state_->statistics_failures},{"maxObservationGapMs",state_->max_observation_gap_ms},
      {"presentationAvailable",available},{"presentationCounter","dxgi-observed"},
      {"presentationFPS",available?Json(state_->presented>1&&state_->last_presented>state_->first_presented?(state_->presented-1)/(state_->last_presented-state_->first_presented):0):Json(nullptr)},
      {"maxDrawableAcquireMs",state_->max_present_ms},{"error",state_->error}};
  }
};
}
std::shared_ptr<WinVideoHost> make_win_video_host(HWND window){return std::make_shared<CompositionHost>(window);}
std::shared_ptr<WinVideoPresenter> make_win_video_presenter(const std::shared_ptr<WinVideoHost>& host,const Json& descriptor) {
  const int width=descriptor.at("width"),height=descriptor.at("height");const bool i420=descriptor.value("format","")=="i420";
  if((!i420&&descriptor.value("format","")!="rgba8")||width<=0||height<=0||uint64_t(width)*height>10485760||descriptor.value("stride",0)!=width*(i420?1:4))throw Error("VIDEO_FORMAT_UNSUPPORTED","Native D3D presentation requires tightly packed project video frames");
  const auto conversion=descriptor.value("colorConversion","");
  if(i420&&(descriptor.value("colorMatrix","")!="bt709"||descriptor.value("colorRange","")!="limited"||
      (conversion!="reaper-sse"&&conversion!="reaper-directdraw")||width%2||height%2))throw Error("VIDEO_FORMAT_UNSUPPORTED","Native D3D I420 presentation requires the verified REAPER conversion");
  const auto name=descriptor.at("name").get<std::string>();if(name.empty())throw Error("INVALID_ARGUMENT","Video source name is required");
  static std::mutex mutex;static std::map<std::string,std::weak_ptr<Source>> registry;std::shared_ptr<Source> source;
  {std::lock_guard<std::mutex> guard(mutex);for(auto it=registry.begin();it!=registry.end();)if(it->second.expired())it=registry.erase(it);else ++it;
    source=registry[name].lock();if(source&&source->worker->i420!=i420)throw Error("VIDEO_FORMAT_CHANGED","Native video source format changed");
    if(!source){source=std::make_shared<Source>(width,height,i420);registry[name]=source;}}
  return std::make_shared<Presenter>(std::static_pointer_cast<CompositionHost>(host),std::move(source));
}
}
