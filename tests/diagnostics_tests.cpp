#include "runtime/diagnostics.hpp"
#include "runtime/external_settings.hpp"
#include <fstream>
#include <iostream>
#include <set>
using namespace reaweb;
using M = DiagnosticMode;
using T = DiagnosticTarget;
using C = DiagnosticCategory;
using L = Diagnostics::Level;
using S = Diagnostics::Scope;
#define CHECK(x) do { if (!(x)) throw std::runtime_error("Check failed: " #x); } while (false)
std::vector<Json> records(const fs::path& file) {
  std::ifstream stream(file); std::string line; std::vector<Json> result;
  while (std::getline(stream, line)) result.push_back(Json::parse(line));
  return result;
}
int main() {
  const auto root = fs::temp_directory_path() / ("reaweb-diagnostics-" + external_token().substr(0, 16));
  try {
    fs::create_directories(root);
    const auto ini = root / "ReaWebAPI.ini";
    CHECK(read_diagnostic_settings(ini) == DiagnosticSettings{});
    std::ofstream(ini) << "[Diagnostics]\nRuntimeDebug=1\n";
    auto legacy = read_diagnostic_settings(ini);
    CHECK(legacy.mode == M::Debug && legacy.kind == T::All && !(legacy.categories & unsigned(C::JavaScript)));
    std::ofstream(ini) << "[Diagnostics]\nAppDebug=1\nTargetAppId=target\n";
    legacy = read_diagnostic_settings(ini);
    CHECK(legacy.mode == M::Debug && legacy.kind == T::Apps && legacy.target == "target");
    std::ofstream(ini) << "[Diagnostics]\nMode=Off\nRuntimeDebug=1\n";
    CHECK(read_diagnostic_settings(ini).mode == M::Off);
    std::ofstream(ini) << "[Diagnostics]\nMode=Debug\nCategories=-1\n";
    CHECK(read_diagnostic_settings(ini).mode == M::Off);
    std::ofstream(ini) << "[ReaWebAPI]\nIdleWebViews=7\n[ExternalClients]\nEnabled=0\nPort=9123\n";
    const DiagnosticSettings off{M::Off};
    write_diagnostic_settings(ini, off);
    {
      Diagnostics disabled(root);
      CHECK(disabled.settings() == off);
      for (auto level : {L::Debug, L::Info, L::Warn, L::Error}) {
        CHECK(!disabled.enabled(level, S::App, "target"));
        disabled.event(level, S::Runtime, "off", "target");
      }
      disabled.flush();
      CHECK(!fs::exists(disabled.directory()));
    }
    for (auto kind : {T::Window, T::Fx}) {
      write_diagnostic_settings(ini, {M::Debug, kind, "1"});
      CHECK(read_diagnostic_settings(ini) == DiagnosticSettings{});
    }
    auto timed = DiagnosticSettings{M::Debug, T::Apps, "target", unsigned(C::JSFX), 5, true};
    write_diagnostic_settings(ini, timed);
    timed.mode = M::Basic;
    CHECK(read_diagnostic_settings(ini) == timed);
    DiagnosticSettings settings{M::Debug, T::Apps, "target,second"};
    CHECK(settings.matches("target", 1, 0) && settings.matches("second", 2, 1));
    CHECK(!settings.matches("arget", 1, 0) && !settings.matches("target-x", 2, 0));
    write_diagnostic_settings(ini, settings);
    CHECK(read_diagnostic_settings(ini) == settings);
#ifdef REAWEB_EXTERNAL_CLIENTS
    CHECK(read_external_settings(ini).port == 9123);
    auto external = read_external_settings(ini); external.port = 9124;
    write_external_settings(ini, external);
    CHECK(read_diagnostic_settings(ini) == settings);
#endif
    for (const auto& invalid : std::vector<DiagnosticSettings>{
        {M::Debug, T::Apps, "../escape"}, {M::Debug, T::Apps, ""}, {M::Debug, T::Apps, "foo,"},
        {M::Debug, T::Apps, "foo,foo"}, {M::Debug, T::Window, "0"}, {M::Debug, T::Fx, "001"},
        {M::Debug, T::Window, "2147483648"}, {M::Debug, T::Fx, "18446744073709551616"},
        {M::Debug, T::All, "", 0}, {M::Debug, T::All, "", 256}, {M::Debug, T::All, "", 255, 2}}) {
      bool rejected = false;
      try { write_diagnostic_settings(ini, invalid); } catch (const Error&) { rejected = true; }
      CHECK(rejected && read_diagnostic_settings(ini) == settings);
    }
    Diagnostics log(root);
    const auto dir = log.directory();
    log.event(L::Debug, S::Runtime, "target.runtime", "target", 1);
    log.event(L::Debug, S::App, "target.app", "target", 2);
    log.event(L::Debug, S::Runtime, "other.runtime", "other", 3);
    log.event(L::Error, S::App, "other.app", "other", 3);
    log.flush();
    CHECK(records(dir / "runtime.log").size() == 1);
    CHECK(records(dir / "app-target.log").size() == 2);
    CHECK(!fs::exists(dir / "app-other.log"));
    log.configure({M::Debug, T::Window, "2"});
    CHECK(log.enabled(L::Debug, S::App, "target", 2));
    CHECK(!log.enabled(L::Debug, S::App, "target", 1));
    log.configure({M::Debug, T::Fx, "123", unsigned(C::JSFX)});
    CHECK(log.enabled(L::Debug, S::Runtime, "target", 1, 123, C::JSFX));
    CHECK(!log.enabled(L::Debug, S::Runtime, "target", 1, 123, C::Native));
    CHECK(!log.enabled(L::Error, S::Runtime, "target", 1, 124, C::JSFX));
    log.event(L::Error, S::Runtime, "fx.wrong", "fx", 1, "failure", {}, 124, C::JSFX);
    log.event(L::Info, S::Runtime, "fx.right", "fx", 1, "ok", {}, 123, C::JSFX);
    log.flush();
    const auto fx = records(dir / "app-fx.log");
    CHECK(fx.size() == 1 && fx.front()["fxInstanceId"] == 123);
    log.configure({M::Debug});
    log.event(L::Error, S::Runtime, "webRuntime.isolation.fail", "browser", 1, "CROSS_ORIGIN_ISOLATION_FAILED",
      {{"browser", {{"worker", false}, {"url", "secret"}, {"errors", {{"worker", "PROBE_TIMEOUT"}, {"blobWorker", "secret"}}},
        {"workers", {{"worker", {{"sharedRoundTrip", true}, {"payload", "secret"}}}}}}},
       {"isolation", {{"requested", "required"}, {"active", false}, {"documentGeneration", 3}, {"token", "secret"}}},
       {"method", "https://secret.example"}, {"revision", "secret"}});
    log.flush();
    const auto browser = records(dir / "app-browser.log").at(0);
    CHECK(browser["browser"]["worker"] == false && browser["browser"]["errors"]["worker"] == "PROBE_TIMEOUT");
    CHECK(browser["browser"]["workers"]["worker"]["sharedRoundTrip"] == true);
    CHECK(browser["isolation"]["documentGeneration"] == 3 && browser["isolation"]["requested"] == "required");
    CHECK(browser.dump().find("secret") == std::string::npos);
    log.event(L::Debug, S::Runtime, "other.runtime", "other", 3);
    log.configure({});
    log.event(L::Warn, S::App, "silent", "other", 3);
    log.event(L::Error, S::App, "basic", "other", 3);
    log.flush();
    CHECK(records(dir / "app-other.log").size() == 2);
    DiagnosticSettings basic;
    basic.warnings = true;
    log.configure(basic);
    log.event(L::Info, S::Runtime, "silent");
    log.event(L::Warn, S::App, "warning", "other", 3, "TIMEOUT", {{"message", "secret"}, {"token", "secret"}, {"generation", 2}});
    log.flush();
    const auto warnings = records(dir / "app-other.log");
    CHECK(warnings.size() == 3 && warnings.back()["level"] == "WARN");
    CHECK(!warnings.back().contains("message") && !warnings.back().contains("token"));
    CHECK(warnings.back()["generation"] == 2 && warnings.back()["sessionId"] == warnings.front()["sessionId"]);
    const auto bytes = fs::file_size(dir / "runtime.log");
    std::thread realtime([&] { log.event(L::Error, S::Runtime, "must.not.write"); log.configure(settings); });
    realtime.join();
    log.flush();
    CHECK(fs::file_size(dir / "runtime.log") == bytes && !log.enabled(L::Debug, S::Runtime));
    log.configure({M::Debug});
    for (int i = 0; i < 100; ++i) log.event(L::Info, S::App, "repeat", "rate", 1);
    log.event(L::Error, S::App, "repeat", "rate", 1);
    log.flush();
    const auto rate = records(dir / "app-rate.log");
    CHECK(rate.size() == 21 && rate.back()["level"] == "ERROR");
    for (int i = 0; i < 5000; ++i) log.event(L::Debug, S::App, "pressure", "burst", i);
    log.event(L::Error, S::App, "critical", "burst", 1);
    log.configure(off);
    log.flush();
    CHECK(records(dir / "app-burst.log").back()["event"] == "critical");
    for (int i = 0; i < 20; ++i) {
      log.configure(basic);
      log.event(L::Error, S::App, "during", "switch", i);
      log.configure(off);
      log.event(L::Error, S::App, "after", "switch", i);
    }
    log.flush();
    CHECK(records(dir / "app-switch.log").size() == 20);
    log.configure(basic);
    for (int i = 0; i < 18000; ++i) {
      log.event(L::Error, S::App, "rotation", "rotate", i);
      if ((i + 1) % 512 == 0) log.flush();
    }
    log.flush();
    CHECK(fs::exists(dir / "app-rotate.log.1"));
    for (int i = 0; i < 80; ++i) log.event(L::Warn, S::App, "bounded", "retention-" + std::to_string(i));
    log.flush();
    size_t count = 0;
    for (const auto& file : fs::directory_iterator(dir)) { ++count; CHECK(file.file_size() <= Diagnostics::file_limit); }
    CHECK(count <= Diagnostics::file_count);
    CHECK(Diagnostics::filename("con") == "app-con.log");
    bool rejected = false;
    try { Diagnostics::filename("../escape"); } catch (...) { rejected = true; }
    CHECK(rejected);
    std::ofstream(root / "unwritable") << "file";
    Diagnostics unavailable(root / "unwritable");
    unavailable.event(L::Error, S::Runtime, "must.not.throw");
    unavailable.flush();
    {
      Diagnostics exiting(root / "last");
      exiting.event(L::Error, S::Runtime, "final.error");
    }
    CHECK(records(root / "last" / "ReaWebAPI" / "Diagnostics" / "runtime.log").at(0)["event"] == "final.error");
    fs::remove_all(root);
    std::cout << "Diagnostics: filtering, persistence, privacy, thread rejection, rotation, retention and I/O isolation passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n'; std::error_code ignored; fs::remove_all(root, ignored); return 1;
  }
}
