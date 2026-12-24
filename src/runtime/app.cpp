#include "runtime/services.hpp"
#include <chrono>
#include <fstream>

namespace reaweb {
AppLaunchOptions AppLaunchOptions::parse(const Json& options, bool jsfx) {
  AppLaunchOptions launch;
  for (const auto* key : {"dawKeyboard", "videoHighRefreshRate"})
    if (options.contains(key) && !options.at(key).is_boolean())
      throw Error("INVALID_ARGUMENT", std::string(key) + " must be a boolean");
  launch.daw_keyboard = options.value("dawKeyboard", jsfx);
  launch.video_high_refresh_rate = options.value("videoHighRefreshRate", false);
  // Ordinary child windows can inherit isolation. The JSFX association always defines it.
  if (jsfx || options.contains("crossOriginIsolation")) {
    const auto mode = options.value("crossOriginIsolation", Json("off"));
    if (mode != "required" && mode != "off")
      throw Error("INVALID_ARGUMENT", "crossOriginIsolation must be off or required");
    launch.isolation = mode == "required";
  }
  return launch;
}

Json app_info(const fs::path& root, const fs::path& data, const std::string& id) {
  Json result = {{"id", id}, {"name", root.filename().u8string()}, {"version", nullptr},
    {"author", nullptr}, {"description", nullptr}, {"type", "dev"}, {"entry", nullptr},
    {"rootPath", fs::canonical(root).u8string()}};
  std::error_code error; fs::create_directories(data, error);
  if (error) throw Error("APP_DATA_UNAVAILABLE", "Cannot create the App data directory: " + error.message());
  result["dataPath"] = fs::canonical(data).u8string();
  // Verify write access even when a previous installation created this directory.
  fs::path probe;
  for (int attempt = 0; attempt < 4; ++attempt) {
    auto candidate = data / (".write-check-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(attempt));
    if (fs::create_directory(candidate, error)) { probe = candidate; break; }
    if (error) break;
  }
  if (probe.empty()) throw Error("APP_DATA_UNAVAILABLE", "App data directory is not writable");
  struct RemoveProbe { fs::path path; ~RemoveProbe() { std::error_code ignored; fs::remove(path / "check", ignored); fs::remove(path, ignored); } } cleanup{probe};
  std::ofstream check(probe / "check", std::ios::binary); check << '1'; check.close();
  if (!check) throw Error("APP_DATA_UNAVAILABLE", "Cannot write to the App data directory");
  return result;
}
}
