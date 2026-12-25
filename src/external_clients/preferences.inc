// Included by the native Preferences page on Windows and SWELL.
namespace external_page {
ExternalSettings saved_external;
std::string external_read_error;
std::function<void(const ExternalSettings&)> external_apply;
constexpr int enable_control = 1010, port_control = 1011, token_control = 1012, copy_control = 1013, regenerate_control = 1014;
constexpr int lan_control = 1015, http_control = 1017;

void enable_options(HWND window, bool enabled) {
  for (int id : {lan_control, http_control}) EnableWindow(GetDlgItem(window, id), enabled);
}

void show_token(HWND window) {
  set_text(window, token_control, saved_external.token);
  EnableWindow(GetDlgItem(window, copy_control), !saved_external.token.empty());
}
void save_external(const ExternalSettings& settings) {
  if (settings == saved_external) {
    if (external_apply) external_apply(settings);
    return;
  }
  write_external_settings(settings_file, settings);
  try { if (external_apply) external_apply(settings); }
  catch (...) { write_external_settings(settings_file, saved_external); throw; }
  saved_external = settings;
}

void initialize(std::function<void(const ExternalSettings&)> callback) {
  external_apply = std::move(callback);
  external_read_error.clear(); saved_external = {};
  try {
    saved_external = read_external_settings(settings_file);
    if (saved_external.enabled && saved_external.token.empty()) {
      saved_external.token = external_token(); write_external_settings(settings_file, saved_external);
    }
  } catch (const std::exception& error) { saved_external = {}; external_read_error = error.what(); }
}
void show(HWND window) {
  CheckDlgButton(window, enable_control, saved_external.enabled ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(window, lan_control, saved_external.allow_lan ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(window, http_control, saved_external.allow_http ? BST_CHECKED : BST_UNCHECKED);
  enable_options(window, saved_external.enabled);
  SetDlgItemInt(window, port_control, saved_external.port, FALSE);
  show_token(window);
  if (!external_read_error.empty()) error_message(window, external_read_error.c_str());
}
void restore(HWND window) {
  CheckDlgButton(window, enable_control, BST_UNCHECKED);
  CheckDlgButton(window, lan_control, BST_UNCHECKED);
  CheckDlgButton(window, http_control, BST_UNCHECKED);
  enable_options(window, false);
  SetDlgItemInt(window, port_control, 9123, FALSE);
}
void apply(HWND window) {
  auto settings = saved_external;
  settings.enabled = IsDlgButtonChecked(window, enable_control) == BST_CHECKED;
  settings.allow_lan = IsDlgButtonChecked(window, lan_control) == BST_CHECKED;
  settings.allow_http = IsDlgButtonChecked(window, http_control) == BST_CHECKED;
  BOOL translated = FALSE;
  const auto port = GetDlgItemInt(window, port_control, &translated, FALSE);
  if (!translated || port < 1 || port > 65535) throw Error("INVALID_ARGUMENT", "Port must be an integer from 1 to 65535.");
  settings.port = static_cast<uint16_t>(port);
  if (settings.enabled && settings.token.empty()) settings.token = external_token();
  save_external(settings); show_token(window);
}
bool command(HWND window, WPARAM command) {
  if (LOWORD(command) == copy_control && HIWORD(command) == BN_CLICKED) {
    if (!saved_external.token.empty() && OpenClipboard(window)) {
      auto memory = GlobalAlloc(GMEM_MOVEABLE, static_cast<int>(saved_external.token.size() + 1));
      if (memory) {
        auto pointer = GlobalLock(memory);
        if (pointer) {
          std::memcpy(pointer, saved_external.token.c_str(), saved_external.token.size() + 1);
          GlobalUnlock(memory); EmptyClipboard(); SetClipboardData(CF_TEXT, memory);
        } else GlobalFree(memory);
      }
      CloseClipboard();
    }
    return TRUE;
  }
  if (LOWORD(command) == regenerate_control && HIWORD(command) == BN_CLICKED) {
    try { auto settings = saved_external; settings.token = external_token(); save_external(settings); show_token(window); }
    catch (const std::exception& error) { error_message(window, error.what()); }
    return TRUE;
  }
  if (((LOWORD(command) == enable_control || LOWORD(command) == lan_control ||
        LOWORD(command) == http_control) && HIWORD(command) == BN_CLICKED) ||
      (LOWORD(command) == port_control && HIWORD(command) == EN_CHANGE)) {
    if (LOWORD(command) == enable_control) {
      const auto enabled = IsDlgButtonChecked(window, enable_control) == BST_CHECKED;
      enable_options(window, enabled);
    }
    EnableWindow(GetDlgItem(GetParent(window), 0x478), TRUE);
    return true;
  }
  return false;
}
}
