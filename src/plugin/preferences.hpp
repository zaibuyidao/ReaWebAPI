#pragma once
#include <reaper_plugin.h>
#include <filesystem>
#include "runtime/external_settings.hpp"
#include "runtime/diagnostics.hpp"

namespace reaweb {
prefs_page_register_t* initialize_preferences(REAPER_PLUGIN_HINSTANCE instance,
  const std::filesystem::path& resource, std::function<void(const ExternalSettings&)> apply_external = {},
  std::function<void(unsigned)> apply_webviews = {},
  std::function<void(const DiagnosticSettings&)> apply_diagnostics = {}, std::function<void()> open_diagnostics = {},
  std::function<std::vector<DiagnosticChoice>()> list_targets = {}, std::function<DiagnosticSettings()> current_diagnostics = {});
#ifdef REAWEB_EXTERNAL_CLIENTS
const ExternalSettings& external_preferences();
#endif
unsigned idle_webview_preferences();
}
