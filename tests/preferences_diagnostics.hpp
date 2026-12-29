#pragma once
#include "plugin/preferences.hpp"
#include <stdexcept>

// Exercise native controls through the same commands on Win32 and SWELL.
inline void check_diagnostic_preferences(REAPER_PLUGIN_HINSTANCE module, HWND parent, const std::filesystem::path& root) {
  using namespace reaweb;
#define DIAG_CHECK(expr) do { if (!(expr)) throw std::runtime_error("Diagnostic preferences line " + std::to_string(__LINE__) + ": " #expr); } while (false)
  const auto ini = root / "ReaWebAPI.ini";
  std::vector<DiagnosticChoice> live{
    {DiagnosticTarget::Apps, "App | Mixer", "mixer"},
    {DiagnosticTarget::Apps, "App | Meter", "meter"},
    {DiagnosticTarget::Window, "Window 2 | Mixer", "2"},
    {DiagnosticTarget::Fx, "JSFX | Meter | Track 1", "17"},
    {DiagnosticTarget::Fx, "JSFX | Meter | Track 2", "18"}};
  DiagnosticSettings applied;
  int opened = 0, changes = 0;
  auto page = initialize_preferences(module, root, {}, {}, [&](const auto& settings) { applied = settings; ++changes; },
    [&] { ++opened; }, [&] { return live; }, [&] { return applied; });
  auto dialog = page->create(parent);
  const auto notify = [&](int id, int code) { SendMessage(dialog, WM_COMMAND, MAKEWPARAM(id, code), 0); };
  const auto select = [&](int id, int index) {
    SendDlgItemMessage(dialog, id, CB_SETCURSEL, index, 0);
    notify(id, CBN_SELCHANGE);
  };
  const auto selected = [&](int id) { return SendDlgItemMessage(dialog, id, CB_GETCURSEL, 0, 0); };
  const auto apply = [&] { SendMessage(dialog, WM_USER * 2, 0, 0); };
  auto reopen = [&] { DestroyWindow(dialog); dialog = page->create(parent); };
  DIAG_CHECK(selected(1021) == 1 && selected(1023) == 0);
  DIAG_CHECK(IsWindowEnabled(GetDlgItem(dialog, 1025)) && !IsWindowEnabled(GetDlgItem(dialog, 1023)));
  select(1021, 2);
  select(1023, 3);
  reopen(); // Cancel
  DIAG_CHECK(selected(1021) == 1 && changes == 0);
  CheckDlgButton(dialog, 1025, BST_CHECKED);
  apply();
  DIAG_CHECK(applied.mode == DiagnosticMode::Basic && applied.warnings);
  select(1021, 2);
  DIAG_CHECK(IsWindowEnabled(GetDlgItem(dialog, 1023)) && !IsWindowEnabled(GetDlgItem(dialog, 1025)));
  select(1023, 2);
  CheckDlgButton(dialog, 1036, BST_UNCHECKED);
#ifdef _WIN32
  SetDlgItemInt(dialog, 1004, 33, FALSE);
  apply();
  DIAG_CHECK(changes == 1 && read_diagnostic_settings(ini) == applied);
  SetDlgItemInt(dialog, 1004, 2, FALSE);
#endif
  apply();
  DIAG_CHECK(applied.mode == DiagnosticMode::Debug && applied.kind == DiagnosticTarget::Apps && applied.target == "mixer");
  DIAG_CHECK(applied.categories == 191 && read_diagnostic_settings(ini) == applied);
  select(1028, 2);
  select(1028, 1); // Do not duplicate an ID.
  apply();
  DIAG_CHECK(applied.target == "mixer,meter" && read_diagnostic_settings(ini) == applied);
  reopen();
  DIAG_CHECK(selected(1023) == 1 && IsWindowEnabled(GetDlgItem(dialog, 1022)));
#ifdef _WIN32
  SetDlgItemTextA(dialog, 1022, "before-launch");
#else
  SetDlgItemText(dialog, 1022, "before-launch");
#endif
  apply();
  DIAG_CHECK(applied.target == "before-launch");
  select(1023, 4);
  apply();
  DIAG_CHECK(applied.kind == DiagnosticTarget::Window && applied.target == "2");
  DIAG_CHECK(read_diagnostic_settings(ini).mode == DiagnosticMode::Basic);
  select(1023, 6);
  apply();
  DIAG_CHECK(applied.kind == DiagnosticTarget::Fx && applied.target == "18");
  reopen();
  DIAG_CHECK(selected(1023) == 6);
  live.erase(live.begin());
  notify(1027, BN_CLICKED);
  DIAG_CHECK(selected(1023) == 5);
  live.pop_back();
  notify(1027, BN_CLICKED);
  DIAG_CHECK(selected(1023) != 0); // Lost the instance, never silently select All.
#ifdef _WIN32
  const auto prior = changes;
  apply();
  DIAG_CHECK(changes == prior && applied.target == "18");
#endif
  select(1023, 0);
  select(1026, 2);
  apply();
  DIAG_CHECK(applied.kind == DiagnosticTarget::All && applied.minutes == 15 && applied.mode == DiagnosticMode::Debug);
  DIAG_CHECK(read_diagnostic_settings(ini).mode == DiagnosticMode::Basic);
  applied.mode = DiagnosticMode::Basic; // Runtime timed out with the dialog still open.
  const auto expired = changes;
  apply();
  DIAG_CHECK(changes == expired && selected(1021) == 1);
  select(1021, 2);
  select(1023, 1);
#ifdef _WIN32
  SetDlgItemTextA(dialog, 1022, "invalid id");
#else
  SetDlgItemText(dialog, 1022, "invalid id");
#endif
  select(1021, 0);
  apply();
  DIAG_CHECK(applied.mode == DiagnosticMode::Off && read_diagnostic_settings(ini) == applied);
  notify(1024, BN_CLICKED);
  DIAG_CHECK(opened == 1);
#ifdef _WIN32
  SendDlgItemMessageW(dialog, 1003, BM_CLICK, 0, 0);
  apply();
  DIAG_CHECK(applied == DiagnosticSettings{});
#endif
  DestroyWindow(dialog);
#undef DIAG_CHECK
}
