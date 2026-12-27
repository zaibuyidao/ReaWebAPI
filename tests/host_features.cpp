#include "core/core.hpp"
#include "runtime/fs.hpp"
#include "core/file_time.hpp"
#include "core/worker.hpp"
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
using namespace reaweb;
#define CHECK(x) do { if (!(x)) throw std::runtime_error("Check failed: " #x); } while(false)
template<class F> void rejects(const char* code, F run) {
  try { run(); } catch(const Error& e) { CHECK(e.code == code); return; }
  throw std::runtime_error(std::string("Expected ") + code);
}
int main() { try {
  CHECK(file_time_ticks(0) == "0");
  CHECK(file_time_ticks(123456789) == "123456789");
  CHECK(file_time_ticks(-123456789) == "-123456789");
  CHECK(file_time_ticks(std::numeric_limits<int64_t>::max()) == "9223372036854775807");
  CHECK(file_time_ticks(std::numeric_limits<int64_t>::min()) == "-9223372036854775808");
#if defined(__SIZEOF_INT128__)
  // Exercise the macOS libc++ representation even on Linux/libstdc++ CI.
  using WideTicks = __int128_t;
  const auto beyond64 = static_cast<WideTicks>(std::numeric_limits<int64_t>::max()) + 1;
  CHECK(file_time_ticks(beyond64) == "9223372036854775808");
  CHECK(file_time_ticks(beyond64 + 1) == "9223372036854775809");
  CHECK(file_time_ticks(-beyond64 - 1) == "-9223372036854775809");
  CHECK(file_time_ticks(std::numeric_limits<WideTicks>::max()) == "170141183460469231731687303715884105727");
  CHECK(file_time_ticks(std::numeric_limits<WideTicks>::min()) == "-170141183460469231731687303715884105728");
#endif
  using FileTime = fs::file_time_type;
  const FileTime epoch{};
  CHECK(file_time_ticks(epoch.time_since_epoch().count()) == "0");
  CHECK(file_time_ticks((epoch + FileTime::duration(1)).time_since_epoch().count()) == "1");
  CHECK(file_time_ticks((epoch - FileTime::duration(1)).time_since_epoch().count()) == "-1");
  const std::string big(100000, 'x');
  CHECK(parse_request(Json{{"id", 1}, {"method", "ReaWeb_WriteFile"}, {"args", {"large.txt", big}}}.dump())["args"][1] == big);
  CHECK(validate_dev_url("http://127.0.0.1:5173") == "http://127.0.0.1:5173/");
  CHECK(validate_dev_url("http://[::1]:5173/app/") == "http://[::1]:5173/app/");
  rejects("INVALID_URL", [&] { validate_dev_url(std::string("http://localhost:5173/") + '\0'); });
  for (const auto* url : {"https://example.com/", "http://localhost.evil:5173/", "http://localhost:0/", "http://localhost:65536/", "http://user@localhost:5173/"})
    rejects("INVALID_URL", [&] { validate_dev_url(url); });
  for (const auto* url : {"javascript:alert(1)", "file:///tmp/a", "https://example.com/\n", "http://", "mailto:"})
    rejects("INVALID_URL", [&] { validate_external_url(url); });
  validate_external_url("https://www.reaper.fm/"); validate_external_url("mailto:dev@example.com");

  auto root = fs::current_path() / ("host-test-" + std::to_string(Clock::now().time_since_epoch().count()));
  fs::create_directories(root);
  auto io = [&](const char* method, Json args) { return file_call(root, method, args); };
  CHECK(is_file_method("ReaWeb_GetKnownFolder") && is_file_method("ReaWeb_GetKnownFolders"));
  const auto folders = io("ReaWeb_GetKnownFolders", Json::array());
  CHECK(folders.size() == 11 && folders.at("home").is_string() && folders.at("temp").is_string());
  for (auto name : {"desktop","documents","downloads","music","pictures","videos","home","temp","appData","localAppData","cache"}) {
    auto path = io("ReaWeb_GetKnownFolder", {name});
    CHECK(folders.at(name) == path);
    if (!path.is_null()) {
      auto dir = fs::u8path(path.get<std::string>());
      CHECK(dir.is_absolute() && fs::is_directory(dir));
    }
  }
  const auto pair = io("ReaWeb_GetKnownFolders", {{"desktop","documents","desktop"}});
  CHECK(pair.size() == 2 && pair.at("desktop") == folders.at("desktop") && pair.at("documents") == folders.at("documents"));
  CHECK(io("ReaWeb_GetKnownFolders", Json::array({Json::array()})) == Json::object());
  for (Json args : {Json::array(), Json{42}, Json{"../home"}, Json{"temp","home"}})
    rejects("INVALID_ARGUMENT", [&]{ io("ReaWeb_GetKnownFolder", args); });
  for (Json args : {Json{"home"}, Json{{"home",false}}, Json{{"__proto__"}}, Json{{"temp"},{"home"}}})
    rejects("INVALID_ARGUMENT", [&]{ io("ReaWeb_GetKnownFolders", args); });
#if defined(__linux__)
  // A redirected XDG location may have spaces, escaped quotes and non-ASCII names.
  const auto user = root / "home", config = root / "config", docs = root / u8"我的 文档";
  for (auto& path : std::vector<fs::path>{config,docs,user/"Desk top",user/"a\"b",user/"data",user/".cache"})
    fs::create_directories(path);
  setenv("HOME", user.c_str(), 1);
  setenv("XDG_CONFIG_HOME", config.c_str(), 1);
  setenv("XDG_DATA_HOME", (user/"data").c_str(), 1);
  setenv("XDG_CACHE_HOME", "relative", 1);
  std::ofstream(config/"user-dirs.dirs")
    << "XDG_DESKTOP_DIR=\"$HOME/Desk top\"\nXDG_DOCUMENTS_DIR=\"" << docs.string() << "\"\n"
    << "XDG_DOWNLOAD_DIR=\"$HOME/missing\"\nXDG_MUSIC_DIR=\"$HOME/\"\n"
    << "XDG_PICTURES_DIR = \"$HOME/a\\\"b\" # comment\nXDG_VIDEOS_DIR=\"relative\"\n";
  const auto xdg = io("ReaWeb_GetKnownFolders", Json::array());
  CHECK(xdg.at("desktop") == (user/"Desk top").string() && xdg.at("documents") == docs.string());
  CHECK(xdg.at("pictures") == (user/"a\"b").string() && xdg.at("videos").is_null());
  CHECK(xdg.at("music").is_null() && xdg.at("downloads").is_null() && !fs::exists(user/"missing"));
  CHECK(xdg.at("cache") == (user/".cache").string() && xdg.at("appData") == (user/"data").string());
  CHECK(xdg.at("localAppData") == xdg.at("appData"));
  std::ofstream(config/"user-dirs.dirs") << "XDG_DESKTOP_DIR=\"$HOME/data\"\n";
  CHECK(io("ReaWeb_GetKnownFolder", {"desktop"}) == (user/"data").string());
#endif
  CHECK(io("ReaWeb_Stat", {"absent"})["exists"] == false);
  CHECK(io("ReaWeb_MakeDirectory", {"sub/inner", {{"recursive", true}}}) == true);
  CHECK(io("ReaWeb_WriteFile", {u8"sub/文本.txt", big})["bytes"] == big.size());
  CHECK(io("ReaWeb_ReadFile", {u8"sub/文本.txt"}) == big);
  rejects("FILE_EXISTS", [&] { io("ReaWeb_WriteFile", {u8"sub/文本.txt", "new"}); });
  io("ReaWeb_WriteFile", {u8"sub/文本.txt", u8"中文\n", {{"overwrite", true}}});
  CHECK(io("ReaWeb_ReadFile", {u8"sub/文本.txt"}) == u8"中文\n");
  std::string binary("\0\xff\xfe", 3);
  io("ReaWeb_WriteFile", {"binary", encode_binary(binary.data(), binary.size()), {{"encoding", "binary"}}});
  CHECK(decode_binary(io("ReaWeb_ReadFile", {"binary", {{"encoding", "binary"}}})) == binary);
  rejects("FILE_ENCODING", [&] { io("ReaWeb_ReadFile", {"binary"}); });
  rejects("INVALID_PATH", [&] { io("ReaWeb_ReadFile", {"https://example.com/data"}); });
  const auto plain = io("ReaWeb_ReadDirectory", {"sub"});
  CHECK(plain.size() == 2 && !plain[1].contains("version"));
  auto versions = [&] { return io("ReaWeb_ReadDirectory", {"sub", {{"versions", true}}}); };
  const auto listed = versions();
  CHECK(!listed[0].contains("version") && listed[1].at("version").is_string());
  CHECK(listed == versions());
  io("ReaWeb_WriteFile", {u8"sub/文本.txt", u8"文中\n", {{"overwrite", true}}});
  CHECK(versions()[1].at("version") != listed[1].at("version"));
  io("ReaWeb_WriteFile", {u8"sub/文本.txt", u8"中文\n", {{"overwrite", true}}});
  rejects("INVALID_ARGUMENT", [&] { io("ReaWeb_ReadDirectory", {"sub", {{"versions", 1}}}); });
  CHECK(is_file_method("ReaWeb_ReadTextBatch"));
  CHECK(io("ReaWeb_ReadDirectory", {"sub", {{"versions", false}}}) == plain);
  auto read_batch = [&](const std::string& directory, const Json& names) {
    return io("ReaWeb_ReadTextBatch", {directory, names});
  };
  CHECK(read_batch(".", Json::array()) == Json::array());
  rejects("FILE_NOT_DIRECTORY", [&] { read_batch("binary", Json::array({"x"})); });
  rejects("INVALID_ARGUMENT", [&] { read_batch(".", "a.txt"); });
  for (const auto& item : read_batch(".", Json::array({"", ".", "..", "a:b", "/a", nullptr, 42, std::string("a\0b", 3)})))
    CHECK(item.at("error") == "INVALID_PATH");
  // Mixed formats, empty text and repeated filenames preserve input positions.
  io("ReaWeb_WriteFile", {"config.json", "{}"});
  io("ReaWeb_WriteFile", {"empty.csv", ""});
  io("ReaWeb_WriteFile", {u8"字幕.srt", u8"1\r\n字幕\r\n"});
  const auto mixed = read_batch(root.u8string() + "/", Json::array({"config.json", "binary", "empty.csv", u8"字幕.srt", "config.json"}));
  CHECK(mixed.size() == 5 && mixed[0].at("text") == "{}" && mixed[4] == mixed[0]);
  CHECK(mixed[1].at("error") == "FILE_ENCODING" && mixed[2].at("text") == "");
  CHECK(mixed[3].at("text") == u8"1\r\n字幕\r\n");
  // Feed the names returned by the filesystem back into the batch reader.
  const std::string folder = u8"项目 🎧";
  const std::string filename = u8"cafe\u0301 01.txt";
  io("ReaWeb_MakeDirectory", {folder});
  io("ReaWeb_WriteFile", {folder + "/" + filename, u8"第一行\r\n🎵"});
  auto list_folder = [&] { return io("ReaWeb_ReadDirectory", {folder + "/", {{"versions", true}}}); };
  const auto before = list_folder().at(0);
  const auto actual_name = before.at("name").get<std::string>();
  CHECK(read_batch(folder + "/.", Json::array({actual_name}))[0].at("text") == u8"第一行\r\n🎵");
  CHECK(list_folder()[0].at("version") == before.at("version"));
  const auto actual_path = fs::u8path(before.at("path").get<std::string>());
  const auto written = fs::last_write_time(actual_path);
  { std::ofstream append(actual_path, std::ios::binary | std::ios::app); append << "!"; }
  fs::last_write_time(actual_path, written);
  CHECK(list_folder()[0].at("version") != before.at("version"));
  CHECK(read_batch(folder + "/", Json::array({actual_name}))[0].at("text") == u8"第一行\r\n🎵!");
  // Only Win32 strips trailing dots and spaces when opening a path.
#ifdef _WIN32
  const auto aliases = read_batch(".", Json::array({"config.json.", "config.json ", "config.json"}));
  CHECK(aliases[0].at("error") == "INVALID_PATH" && aliases[1].at("error") == "INVALID_PATH");
  CHECK(aliases[2].at("text") == "{}");
#else
  io("ReaWeb_WriteFile", {"config.json.", "dot"});
  io("ReaWeb_WriteFile", {"config.json ", "space"});
  const auto distinct = read_batch(".", Json::array({"config.json.", "config.json ", "config.json"}));
  CHECK(distinct[0].at("text") == "dot" && distinct[1].at("text") == "space" && distinct[2].at("text") == "{}");
#endif
  io("ReaWeb_WriteFile", {"half", std::string(2 * 1024 * 1024, 'a')});
  const auto exact = read_batch(".", Json::array({"half", "half", "config.json", "empty.csv"}));
  CHECK(exact[0].at("text").get_ref<const std::string&>().size() == 2 * 1024 * 1024 && exact[1] == exact[0]);
  CHECK(exact[2].at("error") == "BUFFER_LIMIT" && exact[3].at("text") == "");
  const auto batch = io("ReaWeb_ReadTextBatch", {"sub", Json::array({u8"文本.txt", "../binary", "absent", "inner", "a\\b", u8"文本.txt"})});
  CHECK(batch.size() == 6 && batch[0].at("text") == u8"中文\n" && batch[0] == batch[5]);
  CHECK(batch[1].at("error") == "INVALID_PATH" && batch[4].at("error") == "INVALID_PATH");
  CHECK(batch[2].at("error") == "FILE_NOT_FOUND" && batch[3].at("error") == "FILE_NOT_FOUND");
  CHECK(io("ReaWeb_ReadTextBatch", {".", Json::array({"binary"})})[0].at("error") == "FILE_ENCODING");
  const std::vector<std::string> many(128, u8"文本.txt");
  const auto all = io("ReaWeb_ReadTextBatch", {"sub", many});
  CHECK(all.size() == 128);
  for (const auto& item : all) CHECK(item == batch[0]);
  rejects("INVALID_ARGUMENT", [&] { io("ReaWeb_ReadTextBatch", {"sub", std::vector<std::string>(129, "x")}); });
  io("ReaWeb_WriteFile", {"chunk", std::string(2097153, 'x')});
  const auto over = io("ReaWeb_ReadTextBatch", {".", Json::array({"chunk", "chunk"})});
  CHECK(over[0].at("text").get_ref<const std::string&>().size() == 2097153 && over[1].at("error") == "BUFFER_LIMIT");
  rejects("FILE_NOT_FOUND", [&] { io("ReaWeb_ReadFile", {"missing"}); });
  CHECK(io("ReaWeb_MoveFile", {u8"sub/文本.txt", u8"sub/移动 文本.txt"})["bytes"] == std::string(u8"中文\n").size());
  CHECK(!fs::exists(root / fs::u8path(u8"sub/文本.txt")));
  CHECK(io("ReaWeb_ReadFile", {u8"sub/移动 文本.txt"}) == u8"中文\n");
  auto moved = root / "moved.bin";
  CHECK(io("ReaWeb_MoveFile", {"binary", moved.u8string()})["path"] == moved.u8string());
  CHECK(io("ReaWeb_MoveFile", {moved.u8string(), "moved.bin"})["bytes"] == 3);
  io("ReaWeb_WriteFile", {"other", "keep"});
  rejects("FILE_EXISTS", [&] { io("ReaWeb_MoveFile", {"moved.bin", "other"}); });
  CHECK(io("ReaWeb_ReadFile", {"other"}) == "keep");
  CHECK(io("ReaWeb_MoveFile", {"moved.bin", "other", {{"overwrite", true}}})["bytes"] == 3);
  CHECK(decode_binary(io("ReaWeb_ReadFile", {"other", {{"encoding", "binary"}}})) == binary);
  for (const auto& args : {Json::array({}), Json::array({"other"}), Json::array({"other", "target", {{"overwrite", "true"}}}),
      Json::array({"other", "target", {{"unknown", true}}})})
    rejects("INVALID_ARGUMENT", [&] { io("ReaWeb_MoveFile", args); });
  for (const auto& path : {"", "https://example.com/a", "sub/", ".", ".."})
    rejects("INVALID_PATH", [&] { io("ReaWeb_MoveFile", {"other", path}); });
  rejects("INVALID_PATH", [&] { io("ReaWeb_MoveFile", {"other", "sub"}); });
  rejects("FILE_NOT_FOUND", [&] { io("ReaWeb_MoveFile", {"absent", "target"}); });
  rejects("FILE_NOT_FOUND", [&] { io("ReaWeb_MoveFile", {"sub", "target"}); });
  rejects("FILE_IO", [&] { io("ReaWeb_MoveFile", {"other", "absent/target"}); });
  CHECK(fs::exists(root / "other"));
  std::error_code symlink_error;
  fs::create_symlink(root / "other", root / "link", symlink_error);
  if (!symlink_error) {
    CHECK(io("ReaWeb_ReadTextBatch", {".", Json::array({"link"})})[0].at("error") == "INVALID_PATH");
    for (const auto& entry : io("ReaWeb_ReadDirectory", {".", {{"versions", true}}}))
      if (entry.at("name") == "link") CHECK(!entry.contains("version"));
    rejects("INVALID_PATH", [&] { io("ReaWeb_MoveFile", {"link", "target"}); });
    rejects("INVALID_PATH", [&] { io("ReaWeb_MoveFile", {"other", "link", {{"overwrite", true}}}); });
  }
  // Move large files without the bridge's read/write payload limit.
  { std::ofstream large(root / "large", std::ios::binary); large.seekp(20 * 1024 * 1024); large.put('x'); }
  CHECK(io("ReaWeb_MoveFile", {"large", "large-moved"})["bytes"] == 20 * 1024 * 1024 + 1);
#ifndef _WIN32
  if (const auto volume = std::getenv("REAWEB_TEST_MOVE_VOLUME")) {
    const auto target = fs::path(volume) / root.filename(); fs::create_directory(target);
    CHECK(io("ReaWeb_MoveFile", {"large-moved", (target / "large").u8string()})["bytes"] == 20 * 1024 * 1024 + 1);
    CHECK(!fs::exists(root / "large-moved"));
    std::ifstream content(target / "large", std::ios::binary); content.seekg(20 * 1024 * 1024); CHECK(content.get() == 'x'); content.close();
    fs::remove(target / "large"); fs::remove(target);
  }
#endif
  fs::remove_all(root);

  std::cout << "Host features: files, URLs, large messages passed\n";
  return 0;
} catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; } }
