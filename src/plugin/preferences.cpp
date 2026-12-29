#include "plugin/preferences.hpp"
#include "platform/shared/color_profile.hpp"
#include "platform/shared/idle_pool.hpp"
#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <cstring>

#ifndef _WIN32
#define TEXT(value) value
#include <swell/swell-dlggen.h>
SWELL_DEFINE_DIALOG_RESOURCE_BEGIN2(201, SWELL_DLG_WS_CHILD, "ReaWebAPI settings", 330, 300)
#include "preferences_controls.inc"
SWELL_DEFINE_DIALOG_RESOURCE_END2(201)
#endif

namespace reaweb {
namespace {
REAPER_PLUGIN_HINSTANCE module;
std::filesystem::path settings_file;
ColorProfile saved_profile = ColorProfile::Default;
unsigned saved_idle_webviews = default_idle_webviews;
std::function<void(unsigned)> webviews_apply;
DiagnosticSettings saved_diagnostics;
std::function<void(const DiagnosticSettings&)> diagnostics_apply;
std::function<void()> diagnostics_open;
constexpr int idle_control = 1004;
constexpr int frame_control = 1000, profile_control = 1001, restore_control = 1003;


void set_text(HWND window, int control, const std::string& text) {
#ifdef _WIN32
  SetDlgItemTextA(window, control, text.c_str());
#else
  SetDlgItemText(window, control, text.c_str());
#endif
}
void error_message(HWND window, const char* message) {
#ifdef _WIN32
  MessageBoxA(window, message, "ReaWebAPI settings", MB_OK | MB_ICONERROR);
#else
  MessageBox(window, message, "ReaWebAPI settings", MB_OK | MB_ICONERROR);
#endif
}
#ifdef REAWEB_EXTERNAL_CLIENTS
#include "external_clients/preferences.inc"
#endif
#include "preferences_diagnostics.inc"

void resize(HWND window) {
  const auto frame = GetDlgItem(window, frame_control), restore = GetDlgItem(window, restore_control);
  if (!frame || !restore) return;
  RECT client{}, button{}, checkbox{};
  GetClientRect(window, &client);
  GetWindowRect(restore, &button);
  GetWindowRect(GetDlgItem(window, profile_control), &checkbox);
  POINT inset{checkbox.left, checkbox.top};
  ScreenToClient(window, &inset);
  const int width = button.right - button.left, height = std::abs(button.bottom - button.top);
  SetWindowPos(frame, nullptr, 0, 0, client.right, client.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
  SetWindowPos(restore, nullptr, std::max(0, static_cast<int>(client.right - inset.x) - width),
    std::max(0, static_cast<int>(client.bottom - inset.x) - height), width, height, SWP_NOZORDER | SWP_NOACTIVATE);
  InvalidateRect(window, nullptr, TRUE);
}

INT_PTR CALLBACK procedure(HWND window, UINT message, WPARAM command, LPARAM) {
  if (message == WM_DESTROY) {
    KillTimer(window, diagnostic_page::expiry_timer);
    delete static_cast<diagnostic_page::Controls*>(RemoveProp(window, diagnostic_page::property));
    return FALSE;
  }
  if (message == WM_INITDIALOG) {
    CheckDlgButton(window, profile_control, saved_profile == ColorProfile::SRGB ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(window, profile_control), supports_srgb_profile());
#ifdef REAWEB_EXTERNAL_CLIENTS
    external_page::show(window);
#endif
    SetDlgItemInt(window, idle_control, saved_idle_webviews, FALSE);
    try {
      auto controls = std::make_unique<diagnostic_page::Controls>();
      controls->window = window;
      controls->initialize();
      if (!SetProp(window, diagnostic_page::property, controls.get())) throw Error("SETTINGS_IO", "Cannot initialize diagnostics controls.");
      controls.release();
    } catch (const std::exception& error) { error_message(window, error.what()); }
    resize(window);
    return FALSE;
  }
  if (message == WM_SIZE) { resize(window); return TRUE; }
  auto* controls = static_cast<diagnostic_page::Controls*>(GetProp(window, diagnostic_page::property));
  if (!controls) return FALSE;
  if (message == WM_TIMER && command == diagnostic_page::expiry_timer) {
    controls->sync_expiry();
    return TRUE;
  }
  if (message == WM_COMMAND && LOWORD(command) >= diagnostic_page::mode && LOWORD(command) < diagnostic_page::category + 8) {
    try { return controls->command(LOWORD(command), HIWORD(command)); }
    catch (const std::exception& error) { error_message(window, error.what()); return TRUE; }
  }
#ifdef REAWEB_EXTERNAL_CLIENTS
  if (message == WM_COMMAND && external_page::command(window, command)) return TRUE;
#endif
  if (message == WM_COMMAND && LOWORD(command) == idle_control && HIWORD(command) == EN_CHANGE) {
    EnableWindow(GetDlgItem(GetParent(window), 0x478), TRUE);
    return TRUE;
  }
  if (message == WM_COMMAND && HIWORD(command) == BN_CLICKED &&
      (LOWORD(command) == profile_control || LOWORD(command) == restore_control)) {
    if (LOWORD(command) == restore_control) {
      if (MessageBox(window, TEXT("Are you sure you want to restore the default settings?"),
          TEXT("ReaWebAPI settings"), MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return TRUE;
      CheckDlgButton(window, profile_control, BST_UNCHECKED);
#ifdef REAWEB_EXTERNAL_CLIENTS
      external_page::restore(window);
#endif
      try { controls->show({}); }
      catch (const std::exception& error) { error_message(window, error.what()); }
      SetDlgItemInt(window, idle_control, default_idle_webviews, FALSE);
    }
    EnableWindow(GetDlgItem(GetParent(window), 0x478), TRUE); // REAPER Preferences Apply
    return TRUE;
  }
  if (message == WM_USER * 2) {
    try {
      const auto diagnostics = controls->read();
      BOOL idle_valid = FALSE;
      const auto idle = GetDlgItemInt(window, idle_control, &idle_valid, FALSE);
      if (!idle_valid || idle > max_idle_webviews) throw Error("INVALID_ARGUMENT", "Idle WebView count must be an integer from 0 to 32.");
#ifdef REAWEB_EXTERNAL_CLIENTS
      // This validates the port before committing the first change on this page.
      external_page::apply(window);
#endif
      if (idle != saved_idle_webviews) {
#ifdef _WIN32
        const bool written = WritePrivateProfileStringW(L"ReaWebAPI", L"IdleWebViews", std::to_wstring(idle).c_str(), settings_file.c_str()) != FALSE;
#else
        const bool written = WritePrivateProfileString("ReaWebAPI", "IdleWebViews", std::to_string(idle).c_str(), settings_file.c_str()) != FALSE;
#endif
        if (!written) throw Error("SETTINGS_IO", "Could not save the idle WebView count.");
        saved_idle_webviews = idle;
        if (webviews_apply) webviews_apply(idle);
      }
      if (!(diagnostics == saved_diagnostics)) {
        write_diagnostic_settings(settings_file, diagnostics);
        saved_diagnostics = diagnostics;
        if (diagnostics_apply) diagnostics_apply(diagnostics);
        controls->watch_expiry();
      }
    } catch (const std::exception& error) { error_message(window, error.what()); return FALSE; }
#ifdef _WIN32
    const auto profile = IsDlgButtonChecked(window, profile_control) == BST_CHECKED ? ColorProfile::SRGB : ColorProfile::Default;
    if (profile == saved_profile) return TRUE;
    if (!WritePrivateProfileStringW(L"ReaWebAPI", L"WebViewColorProfile",
        profile == ColorProfile::SRGB ? L"sRGB" : L"Default", settings_file.c_str())) {
      MessageBox(window, TEXT("Could not save the WebView color profile."), TEXT("ReaWebAPI settings"), MB_OK | MB_ICONERROR);
      return FALSE;
    }
    saved_profile = profile;
#endif
    return TRUE;
  }
  return FALSE;
}

HWND create(HWND parent) { return CreateDialogParam(module, MAKEINTRESOURCE(201), parent, procedure, 0); }
prefs_page_register_t page{"reawebapi", "ReaWebAPI", create, 0x9a, "", 0, nullptr, nullptr, {}};
}

#ifdef REAWEB_EXTERNAL_CLIENTS
const ExternalSettings& external_preferences() { return external_page::saved_external; }
#endif
unsigned idle_webview_preferences() { return saved_idle_webviews; }
prefs_page_register_t* initialize_preferences(REAPER_PLUGIN_HINSTANCE instance, const std::filesystem::path& resource,
    std::function<void(const ExternalSettings&)> apply_external, std::function<void(unsigned)> apply_webviews,
    std::function<void(const DiagnosticSettings&)> apply_diagnostics, std::function<void()> open_diagnostics,
    std::function<std::vector<DiagnosticChoice>()> list_targets, std::function<DiagnosticSettings()> current_diagnostics) {
  module = instance;
  settings_file = resource / "ReaWebAPI.ini";
  webviews_apply = std::move(apply_webviews);
  diagnostics_apply = std::move(apply_diagnostics);
  diagnostics_open = std::move(open_diagnostics);
  diagnostic_page::list_targets = std::move(list_targets);
  diagnostic_page::current = std::move(current_diagnostics);
  saved_diagnostics = read_diagnostic_settings(settings_file);
#ifdef _WIN32
  saved_idle_webviews = GetPrivateProfileIntW(L"ReaWebAPI", L"IdleWebViews", default_idle_webviews, settings_file.c_str());
#else
  saved_idle_webviews = GetPrivateProfileInt("ReaWebAPI", "IdleWebViews", default_idle_webviews, settings_file.c_str());
#endif
  if (saved_idle_webviews > max_idle_webviews) saved_idle_webviews = default_idle_webviews;
#ifdef REAWEB_EXTERNAL_CLIENTS
  external_page::initialize(std::move(apply_external));
#endif
  saved_profile = ColorProfile::Default;
#ifdef _WIN32
  wchar_t value[32]{};
  GetPrivateProfileStringW(L"ReaWebAPI", L"WebViewColorProfile", L"Default", value, 32, settings_file.c_str());
  if (std::wstring(value) == L"sRGB") saved_profile = ColorProfile::SRGB;
#endif
  startup_color_profile = saved_profile;
  return &page;
}
}
