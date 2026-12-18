#include "runtime/fs.hpp"
#include <algorithm>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#elif defined(__APPLE__)
#import <Foundation/Foundation.h>
#else
#include <cstdlib>
#include <fstream>
#include <pwd.h>
#include <unistd.h>
#endif

namespace reaweb {
namespace {
constexpr std::string_view names[] = {
  "desktop", "documents", "downloads", "music", "pictures", "videos",
  "home", "temp", "appData", "localAppData", "cache"
};

#ifdef _WIN32
struct Lookup {
  fs::path operator()(std::string_view name) const {
    if (name == "temp") {
      std::error_code ec;
      return fs::temp_directory_path(ec);
    }
    // Windows uses the local (non-roaming) data root for general application caches.
    const KNOWNFOLDERID& id = name == "desktop" ? FOLDERID_Desktop :
      name == "documents" ? FOLDERID_Documents : name == "downloads" ? FOLDERID_Downloads :
      name == "music" ? FOLDERID_Music : name == "pictures" ? FOLDERID_Pictures :
      name == "videos" ? FOLDERID_Videos : name == "home" ? FOLDERID_Profile :
      name == "appData" ? FOLDERID_RoamingAppData : FOLDERID_LocalAppData;
    PWSTR raw = nullptr;
    const auto hr = SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &raw);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(raw, CoTaskMemFree);
    return SUCCEEDED(hr) && raw ? fs::path(raw) : fs::path{};
  }
};
#elif defined(__APPLE__)
struct Lookup {
  fs::path operator()(std::string_view name) const {
    @autoreleasepool {
      NSString* path = nil;
      if (name == "home") path = NSHomeDirectory();
      else if (name == "temp") path = NSTemporaryDirectory();
      else {
        const auto dir = name == "desktop" ? NSDesktopDirectory :
          name == "documents" ? NSDocumentDirectory : name == "downloads" ? NSDownloadsDirectory :
          name == "music" ? NSMusicDirectory : name == "pictures" ? NSPicturesDirectory :
          name == "videos" ? NSMoviesDirectory : name == "cache" ? NSCachesDirectory :
          NSApplicationSupportDirectory;
        path = [[NSFileManager defaultManager] URLsForDirectory:dir inDomains:NSUserDomainMask].firstObject.path;
      }
      const char* bytes = path.fileSystemRepresentation;
      return bytes ? fs::path(bytes) : fs::path{};
    }
  }
};
#else
fs::path absolute_env(const char* key, const fs::path& fallback = {}) {
  const auto value = std::getenv(key);
  return value && value[0] == '/' ? fs::path(value) : fallback;
}
fs::path user_home() {
  auto home = absolute_env("HOME");
  if (!home.empty()) return home;
  struct passwd user{}, *entry = nullptr;
  char buffer[16384];
  if (getpwuid_r(getuid(), &user, buffer, sizeof(buffer), &entry) == 0 && entry && entry->pw_dir)
    return entry->pw_dir;
  return {};
}
// Read the quoted XDG_USER_DIRS format as data. Only the initial $HOME is expanded.
fs::path user_path(std::string_view value, const fs::path& home) {
  auto first = value.find_first_not_of(" \t");
  if (first == value.npos || value[first] != '"' || value.find('\0') != value.npos) return {};
  value.remove_prefix(first + 1);
  std::string path;
  if (value.substr(0, 6) == "$HOME/") {
    if (home.empty()) return {};
    path = home.native();
    value.remove_prefix(5);
  } else if (value.empty() || value.front() != '/') return {};
  for (size_t i = 0; i < value.size(); ++i) {
    if (value[i] == '"') {
      auto tail = value.find_first_not_of(" \r\t", i + 1);
      if (tail != value.npos && value[tail] != '#') return {};
      // xdg-user-dirs disables a directory by assigning the home directory.
      return path == home || path == home.native() + "/" ? fs::path{} : fs::path(path);
    }
    if (value[i] == '\\' && ++i == value.size()) return {};
    path += value[i];
  }
  return {};
}
struct Lookup {
  fs::path home = user_home();
  std::map<std::string, fs::path> dirs;
  bool loaded = false;
  fs::path operator()(std::string_view name) {
    if (name == "home") return home;
    if (name == "temp") {
      std::error_code ec;
      return fs::temp_directory_path(ec);
    }
    if (name == "appData" || name == "localAppData")
      return absolute_env("XDG_DATA_HOME", home / ".local/share");
    if (name == "cache") return absolute_env("XDG_CACHE_HOME", home / ".cache");
    if (!loaded) {
      loaded = true;
      auto config = absolute_env("XDG_CONFIG_HOME", home / ".config");
      if (!config.is_absolute()) return {};
      std::ifstream file(config / "user-dirs.dirs");
      std::string line;
      while (std::getline(file, line)) {
        const auto start = line.find_first_not_of(" \t");
        if (start == line.npos || line.compare(start, 4, "XDG_") != 0) continue;
        const auto split = line.find_first_of(" \t=", start);
        const auto eq = line.find_first_not_of(" \t", split);
        if (eq == line.npos || line[eq] != '=') continue;
        dirs[line.substr(start, split - start)] = user_path(std::string_view(line).substr(eq + 1), home);
      }
    }
    return dirs[name == "desktop" ? "XDG_DESKTOP_DIR" : name == "documents" ? "XDG_DOCUMENTS_DIR" :
      name == "downloads" ? "XDG_DOWNLOAD_DIR" : name == "music" ? "XDG_MUSIC_DIR" :
      name == "pictures" ? "XDG_PICTURES_DIR" : "XDG_VIDEOS_DIR"];
  }
};
#endif

Json resolve(Lookup& lookup, const Json& key) {
  if (!key.is_string()) throw Error("INVALID_ARGUMENT", "Expected a known folder name");
  const auto& name = key.get_ref<const std::string&>();
  if (std::find(std::begin(names), std::end(names), name) == std::end(names))
    throw Error("INVALID_ARGUMENT", "Unknown folder name");
  std::error_code ec;
  const auto path = lookup(name);
  if (!path.is_absolute() || !fs::is_directory(path, ec)) return nullptr;
  auto result = path.has_filename() ? path : path.parent_path();
  // An unrepresentable OS path must not prevent returning the other directories.
  try {
    Json value = result.u8string();
    (void)value.dump();
    return value;
  } catch (const Json::exception&) { return nullptr; }
}
} // namespace

Json known_folders(const Json& args, bool single) {
  if (!args.is_array() || args.size() > 1 || (single && args.empty()))
    throw Error("INVALID_ARGUMENT", "Wrong known folder argument count");
  Lookup lookup;
  if (single) return resolve(lookup, args[0]);
  Json result = Json::object();
  if (args.empty()) {
    for (auto name : names) result[std::string(name)] = resolve(lookup, name);
  } else {
    if (!args[0].is_array()) throw Error("INVALID_ARGUMENT", "Expected an array of folder names");
    for (const auto& key : args[0]) {
      if (key.is_string() && result.contains(key.get_ref<const std::string&>())) continue;
      auto value = resolve(lookup, key);
      result[key.get_ref<const std::string&>()] = std::move(value);
    }
  }
  return result;
}
}
