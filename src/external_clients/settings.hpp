#pragma once
#include "core/core.hpp"

namespace reaweb {
struct ExternalSettings {
  bool enabled = false;
  uint16_t port = 9123;
  std::string token;
  bool allow_lan = false;
  bool allow_http = false;

  bool operator==(const ExternalSettings& other) const {
    return enabled == other.enabled && port == other.port && token == other.token &&
      allow_lan == other.allow_lan && allow_http == other.allow_http;
  }
};
ExternalSettings read_external_settings(const fs::path& file);
void write_external_settings(const fs::path& file, const ExternalSettings& settings);
}
