#include "platform/shared/color_profile.hpp"
#include <windows.h>
#include <objbase.h>
#include <WebView2.h>
#include <fstream>
#include <iostream>
#include <chrono>

namespace {
std::wstring browser_arguments;
HRESULT inspect_environment(PCWSTR browser, PCWSTR data, ICoreWebView2EnvironmentOptions* options,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* callback) {
  LPWSTR arguments = nullptr;
  if (options) options->get_AdditionalBrowserArguments(&arguments);
  browser_arguments = arguments ? arguments : L"";
  CoTaskMemFree(arguments);
  return CreateCoreWebView2EnvironmentWithOptions(browser, data, options, callback);
}
}
#define CreateCoreWebView2EnvironmentWithOptions inspect_environment
#include "../src/platform/windows/platform_win.cpp"
#undef CreateCoreWebView2EnvironmentWithOptions
#include "plugin/preferences.hpp"

using namespace reaweb;
#define CHECK(value) do { if (!(value)) throw std::runtime_error(std::string("Check failed at ") + std::to_string(__LINE__) + ": " #value); } while (false)

void pump(const std::function<bool()>& done) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  do {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
    if (done()) return;
    Sleep(5);
  } while (std::chrono::steady_clock::now() < deadline);
  throw std::runtime_error("WebView2 startup timed out");
}

void check_layout(HWND dialog) {
  RECT client{}, frame{}, button{}, checkbox{};
  GetClientRect(dialog, &client);
  GetWindowRect(GetDlgItem(dialog, 1000), &frame);
  GetWindowRect(GetDlgItem(dialog, 1003), &button);
  GetWindowRect(GetDlgItem(dialog, 1001), &checkbox);
  MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&frame), 2);
  MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&button), 2);
  MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&checkbox), 2);
  CHECK(frame.left == 0 && frame.top == 0 && frame.right == client.right && frame.bottom == client.bottom);
  CHECK(client.right - button.right == checkbox.left && client.bottom - button.bottom == checkbox.left);
  int controls = 0;
  for (auto child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) ++controls;
  CHECK(GetDlgItem(dialog, 1004));
#ifdef REAWEB_EXTERNAL_CLIENTS
  CHECK(controls == 25 && !GetDlgItem(dialog, 1016) && !GetDlgItem(dialog, 1018));
  for (const auto id : {1009, 1010, 1011, 1012, 1013, 1014, 1015, 1017}) CHECK(GetDlgItem(dialog, id));
#else
  CHECK(controls == 13 && !GetDlgItem(dialog, 1009) && !GetDlgItem(dialog, 1015));
#endif
}

int main(int argc, char**) {
  try {
    const auto confirmation_timer = SetTimer(nullptr, 0, 20, [](HWND, UINT, UINT_PTR, DWORD) {
      EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
        wchar_t title[64]{}; GetWindowTextW(window, title, 64);
        if (std::wstring(title) == L"ReaWebAPI settings") {
          auto button = GetDlgItem(window, IDOK);
          if (!button) button = GetDlgItem(window, IDCANCEL); // MB_OK may expose its sole button as IDCANCEL.
          if (button) PostMessageW(button, BM_CLICK, 0, 0);
        }
        return TRUE;
      }, 0);
    });
    struct StopTimer { UINT_PTR id; ~StopTimer() { KillTimer(nullptr, id); } } stop_timer{confirmation_timer};
    const bool srgb = argc > 1;
    const auto root = fs::current_path() / ("color-profile-test-" + std::to_string(GetCurrentProcessId()));
    fs::create_directories(root);
    const auto ini = root / "ReaWebAPI.ini";
    const auto module = GetModuleHandleW(nullptr);
    auto page = initialize_preferences(module, root);
    CHECK(std::string(page->displayname) == "ReaWebAPI" && page->par_id == 0x9a);
    CHECK(startup_color_profile == ColorProfile::Default);
    auto parent = CreateWindowExW(0, L"STATIC", L"Preferences", WS_OVERLAPPEDWINDOW,
      0, 0, 720, 500, nullptr, nullptr, module, nullptr);
    CHECK(parent);
    auto apply = CreateWindowExW(0, L"BUTTON", L"Apply", WS_CHILD,
      0, 0, 50, 24, parent, reinterpret_cast<HMENU>(0x478), module, nullptr);
    EnableWindow(apply, FALSE);
    auto dialog = page->create(parent);
    CHECK(dialog && IsWindowEnabled(GetDlgItem(dialog, 1001)));
    CHECK(GetDlgItemInt(dialog, 1004, nullptr, FALSE) == 2);
    check_layout(dialog);
    for (const auto width : {1000, 640, 1200}) {
      SetWindowPos(dialog, nullptr, 0, 0, width, 520, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
      check_layout(dialog);
    }
    CHECK(IsDlgButtonChecked(dialog, 1001) == BST_UNCHECKED);
    SendDlgItemMessageW(dialog, 1001, BM_CLICK, 0, 0);
    CHECK(IsDlgButtonChecked(dialog, 1001) == BST_CHECKED);
    CHECK(IsWindowEnabled(apply) && !fs::exists(ini));
    DestroyWindow(dialog); // Cancel discards the selection.
    dialog = page->create(parent);
    CHECK(IsDlgButtonChecked(dialog, 1001) == BST_UNCHECKED);
    SendDlgItemMessageW(dialog, 1001, BM_CLICK, 0, 0);
    SendMessageW(dialog, WM_USER * 2, 0, 0);
    CHECK(fs::exists(ini) && startup_color_profile == ColorProfile::Default);
    DestroyWindow(dialog);
    page = initialize_preferences(module, root); // Simulate the next REAPER startup.
    CHECK(startup_color_profile == ColorProfile::SRGB);
    dialog = page->create(parent);
    CHECK(IsDlgButtonChecked(dialog, 1001) == BST_CHECKED);
    EnableWindow(apply, FALSE);
    SendDlgItemMessageW(dialog, 1003, BM_CLICK, 0, 0);
    CHECK(IsDlgButtonChecked(dialog, 1001) == BST_UNCHECKED && IsWindowEnabled(apply));
    DestroyWindow(dialog);
    dialog = page->create(parent);
    CHECK(IsDlgButtonChecked(dialog, 1001) == BST_CHECKED); // Cancel also discards Restore defaults.
    SendDlgItemMessageW(dialog, 1003, BM_CLICK, 0, 0);
    SendMessageW(dialog, WM_USER * 2, 0, 0);
    CHECK(startup_color_profile == ColorProfile::SRGB);
    DestroyWindow(dialog);
    initialize_preferences(module, root);
    unsigned applied_idle = 99;
    page = initialize_preferences(module, root, {}, [&](unsigned count) { applied_idle = count; });
    dialog = page->create(parent);
    SetDlgItemInt(dialog, 1004, 7, FALSE); DestroyWindow(dialog);
    dialog = page->create(parent); CHECK(GetDlgItemInt(dialog, 1004, nullptr, FALSE) == 2);
    for (unsigned count : {7u, 0u, 32u}) {
      SetDlgItemInt(dialog, 1004, count, FALSE); SendMessageW(dialog, WM_USER * 2, 0, 0);
      CHECK(applied_idle == count && idle_webview_preferences() == count);
      CHECK(GetPrivateProfileIntW(L"ReaWebAPI", L"IdleWebViews", 99, ini.c_str()) == count);
    }
    SetDlgItemInt(dialog, 1004, 33, FALSE); SendMessageW(dialog, WM_USER * 2, 0, 0);
    CHECK(applied_idle == 32 && idle_webview_preferences() == 32);
    SendDlgItemMessageW(dialog, 1003, BM_CLICK, 0, 0); SendMessageW(dialog, WM_USER * 2, 0, 0);
    CHECK(applied_idle == 2 && idle_webview_preferences() == 2);
    DestroyWindow(dialog);
    CHECK(startup_color_profile == ColorProfile::Default);
    CHECK(WritePrivateProfileStringW(L"ReaWebAPI", L"WebViewColorProfile", L"invalid", ini.c_str()));
    initialize_preferences(module, root);
    CHECK(startup_color_profile == ColorProfile::Default);
    CHECK(WritePrivateProfileStringW(L"ReaWebAPI", L"WebViewColorProfile", srgb ? L"sRGB" : L"Default", ini.c_str()));
    initialize_preferences(module, root);
    DiagnosticSettings applied;
    int opened = 0;
    page = initialize_preferences(module, root, {}, {}, [&](const DiagnosticSettings& settings) { applied = settings; }, [&] { ++opened; });
    dialog = page->create(parent);
    CHECK(IsDlgButtonChecked(dialog, 1021) == BST_UNCHECKED && IsDlgButtonChecked(dialog, 1023) == BST_UNCHECKED);
    SetDlgItemTextA(dialog, 1022, "target-app"); SendDlgItemMessageW(dialog, 1021, BM_CLICK, 0, 0);
    DestroyWindow(dialog); dialog = page->create(parent);
    CHECK(IsDlgButtonChecked(dialog, 1021) == BST_UNCHECKED);
    SetDlgItemTextA(dialog, 1022, "target-app"); SendDlgItemMessageW(dialog, 1021, BM_CLICK, 0, 0);
    SendMessageW(dialog, WM_USER * 2, 0, 0);
    CHECK(applied.app_debug && !applied.runtime_debug && applied.target == "target-app");
    SendDlgItemMessageW(dialog, 1023, BM_CLICK, 0, 0); SendMessageW(dialog, WM_USER * 2, 0, 0);
    CHECK(applied.runtime_debug && read_diagnostic_settings(ini) == applied);
    SendDlgItemMessageW(dialog, 1024, BM_CLICK, 0, 0); CHECK(opened == 1);
    SendDlgItemMessageW(dialog, 1003, BM_CLICK, 0, 0); SendMessageW(dialog, WM_USER * 2, 0, 0);
    CHECK(!applied.app_debug && !applied.runtime_debug && applied.target.empty());
    DestroyWindow(dialog);
#ifdef REAWEB_EXTERNAL_CLIENTS
    ExternalSettings received;
    page = initialize_preferences(module, root, [&](const auto& settings) { received = settings; });
    dialog = page->create(parent);
    for (int id : {1015, 1017})
      CHECK(IsDlgButtonChecked(dialog, id) == BST_UNCHECKED && !IsWindowEnabled(GetDlgItem(dialog, id)));
    SendDlgItemMessageW(dialog, 1010, BM_CLICK, 0, 0);
    CHECK(IsWindowEnabled(GetDlgItem(dialog, 1015)) && IsWindowEnabled(GetDlgItem(dialog, 1017)));
    EnableWindow(apply, FALSE);
    SendDlgItemMessageW(dialog, 1015, BM_CLICK, 0, 0);
    CHECK(IsWindowEnabled(apply));
    DestroyWindow(dialog);
    dialog = page->create(parent);
    CHECK(IsDlgButtonChecked(dialog, 1015) == BST_UNCHECKED);
    SendDlgItemMessageW(dialog, 1010, BM_CLICK, 0, 0);
    SendMessageW(dialog, WM_USER * 2, 0, 0);
    CHECK(received.enabled && !received.allow_lan && !received.allow_http && received.token.size() == 64);
    const auto token = received.token;
    for (int id : {1015, 1017}) {
      CHECK(IsWindowEnabled(GetDlgItem(dialog, id)));
      EnableWindow(apply, FALSE);
      SendDlgItemMessageW(dialog, id, BM_CLICK, 0, 0);
      CHECK(IsWindowEnabled(apply));
    }
    SendMessageW(dialog, WM_USER * 2, 0, 0);
    CHECK(received.allow_http && received.allow_lan && received.token == token && read_external_settings(ini) == received);
    DestroyWindow(dialog);
    page = initialize_preferences(module, root, [&](const auto& settings) { received = settings; });
    dialog = page->create(parent);
    for (int id : {1015, 1017}) CHECK(IsDlgButtonChecked(dialog, id) == BST_CHECKED);
    SendDlgItemMessageW(dialog, 1003, BM_CLICK, 0, 0);
    SendMessageW(dialog, WM_USER * 2, 0, 0);
    CHECK(!received.enabled && !received.allow_lan && !received.allow_http && received.token == token && read_external_settings(ini) == received);
    DestroyWindow(dialog);
#endif
    DestroyWindow(parent);

    const auto entry = root / "index.html";
    std::ofstream(entry) << "<!doctype html><title>Color profile</title><body style='background:#808080'>sRGB</body>";
    auto platform = make_platform(root / "WebViewData");
    CHECK((browser_arguments.find(L"--force-color-profile=srgb") != std::wstring::npos) == srgb);
    std::string error;
    int ready = 0;
    WindowOptions options;
    options.entry = entry; options.title = "Color profile regression";
    options.script = "addEventListener('DOMContentLoaded',()=>chrome.webview.postMessage('ready'));";
    options.on_message = [&](std::string value) { if (value == "ready") ++ready; };
    options.on_error = [&](std::string value) { error = value; };
    auto first = platform->open(options), second = platform->open(options);
    pump([&] { return ready == 2 || !error.empty(); });
    CHECK(error.empty() && ready == 2);
    first.reset(); second.reset();
    auto reopened = platform->open(options);
    pump([&] { return ready == 3 || !error.empty(); });
    CHECK(error.empty() && ready == 3);
    reopened.reset(); platform.reset();
    std::cout << "PASS: Preferences checkbox, resizing, Restore defaults, Cancel/Apply, persistence, restart boundary, invalid value, "
      << (srgb ? "sRGB" : "Default") << " environment and multiple/reopened WebViews\n";
    return 0;
  } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
