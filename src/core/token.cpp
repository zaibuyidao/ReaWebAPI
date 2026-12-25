#include "runtime/external_settings.hpp"
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <stdlib.h>
#else
#include <sys/random.h>
#include <cerrno>
#endif

namespace reaweb {
std::string external_token() {
  unsigned char bytes[32];
#ifdef _WIN32
  if (BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
    throw Error("TOKEN_UNAVAILABLE", "Cannot generate an access token");
#elif defined(__APPLE__)
  arc4random_buf(bytes, sizeof(bytes));
#else
  for (size_t offset = 0; offset < sizeof(bytes);) {
    auto n = getrandom(bytes + offset, sizeof(bytes) - offset, 0);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) throw Error("TOKEN_UNAVAILABLE", "Cannot generate an access token");
    offset += size_t(n);
  }
#endif
  std::string token;
  for (auto byte : bytes) { token += "0123456789abcdef"[byte >> 4]; token += "0123456789abcdef"[byte & 15]; }
  return token;
}
}
