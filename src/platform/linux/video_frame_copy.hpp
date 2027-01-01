#pragma once
#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>

namespace reaweb {
// Called synchronously by a single WebKit document thread. Only raw byte
// spans cross threads. Workers never touch JavaScriptCore. Each job ends before copy returns.
class VideoFrameCopy {
  static constexpr size_t threshold = 16 * 1024 * 1024;
  static constexpr unsigned max_helpers = 3;
  struct Part { unsigned char* dst; const unsigned char* src; size_t size; };
  std::array<Part, max_helpers> parts_{};
  std::array<std::thread, max_helpers> threads_;
  std::mutex mutex_;
  std::condition_variable work_, finished_;
  unsigned helpers_ = 0, remaining_ = 0;
  uint64_t generation_ = 0;
  bool initialized_ = false, stopping_ = false;

  void run(unsigned index) {
    uint64_t seen = 0;
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
      work_.wait(lock, [&]{ return stopping_ || generation_ != seen; });
      if (stopping_) return;
      seen = generation_;
      const auto part = parts_[index];
      lock.unlock();
      std::memcpy(part.dst, part.src, part.size);
      lock.lock();
      if (!--remaining_) finished_.notify_one();
    }
  }

public:
  ~VideoFrameCopy() {
    if (!helpers_) return;
    { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; }
    work_.notify_all();
    for (unsigned i = 0; i < helpers_; ++i) threads_[i].join();
  }
  void copy(void* output, const void* input, size_t size) {
    if (!size) return;
    if (size < threshold) { std::memcpy(output, input, size); return; }
    std::unique_lock<std::mutex> lock(mutex_);
    if (!initialized_) {
      initialized_ = true;
      const auto cpus = std::thread::hardware_concurrency();
      const unsigned limit = cpus >= 8 ? max_helpers : cpus >= 4 ? 1u : 0u;
      try {
        for (; helpers_ < limit; ++helpers_) threads_[helpers_] = std::thread(&VideoFrameCopy::run, this, helpers_);
      } catch (...) {
        // A sandbox or resource limit can prevent thread creation. Use
        // the helpers that actually started, or copy on the calling thread.
      }
    }
    if (!helpers_) { lock.unlock(); std::memcpy(output, input, size); return; }
    auto* dst = static_cast<unsigned char*>(output);
    const auto* src = static_cast<const unsigned char*>(input);
    // Split at destination page boundaries so workers do not contend
    // for the same newly allocated JavaScriptCore backing pages.
    size_t begin = 0;
    for (unsigned i = 0; i < helpers_; ++i) {
      size_t end = (size / (helpers_ + 1)) * (i + 1);
      end -= reinterpret_cast<uintptr_t>(dst + end) % (64 * 1024);
      parts_[i] = {dst + begin, src + begin, end - begin};
      begin = end;
    }
    remaining_ = helpers_;
    ++generation_;
    lock.unlock();
    work_.notify_all();
    std::memcpy(dst + begin, src + begin, size - begin);
    lock.lock();
    finished_.wait(lock, [&]{ return remaining_ == 0; });
  }
};
} // namespace reaweb
