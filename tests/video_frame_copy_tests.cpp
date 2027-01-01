#include "platform/linux/video_frame_copy.hpp"
#include <algorithm>
#include <cstdio>
#include <vector>

int main() {
  constexpr size_t mib = 1024 * 1024;
  constexpr size_t maximum = 40 * mib;
  std::vector<unsigned char> input(maximum + 16);
  std::vector<unsigned char> output(maximum + 8192);
  for (size_t i = 0; i < input.size(); ++i)
    input[i] = static_cast<unsigned char>((i * 17) ^ (i >> 9) ^ (i >> 21));

  // Closing a page before its first frame must not start or wait on helpers.
  { reaweb::VideoFrameCopy unused; unused.copy(nullptr, nullptr, 0); }
  for (unsigned pass = 0; pass < 2; ++pass) {
    reaweb::VideoFrameCopy copier;
    unsigned frame = 0;
    for (const size_t size : {16 * mib - 1, 16 * mib, 16 * mib + 1, 31 * mib + 177,
                              size_t(3840 * 2160 * 4), size_t(127), maximum}) {
      ++frame;
      auto* src = input.data() + frame;
      auto* dst = output.data() + 4096 - frame * (pass + 1);
      std::fill(output.begin(), output.end(), 0x55);
      copier.copy(dst, src, size);
      if (std::memcmp(dst, src, size) || dst[-1] != 0x55 || dst[size] != 0x55) {
        std::fprintf(stderr, "Video copy mismatch on frame %u (%zu bytes)\n", frame, size);
        return 1;
      }
      // ACK allows the producer to overwrite the slot immediately.
      const unsigned char first = dst[0], last = dst[size - 1];
      std::fill(src, src + size, 0xaa);
      if (dst[0] != first || dst[size - 1] != last) return 2;
      for (size_t i = 0; i < size; ++i) src[i] = static_cast<unsigned char>((i * 37) ^ (i >> 13) ^ frame);
    }
  }
}
