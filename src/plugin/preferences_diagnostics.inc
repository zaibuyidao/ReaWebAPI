// Shared by the Windows and SWELL Preferences dialogs. The combo boxes store
// indices into this dialog's snapshot, never references to live sessions.
namespace diagnostic_page {
constexpr int mode = 1021, ids = 1022, target = 1023, folder = 1024, warnings = 1025;
constexpr int duration = 1026, refresh = 1027, add = 1028, category = 1030;
constexpr std::array<unsigned, 4> minutes{0, 5, 15, 30};
constexpr auto property = TEXT("ReaWebAPI.DiagnosticControls");
constexpr UINT_PTR expiry_timer = 0x52d1;
std::function<std::vector<DiagnosticChoice>()> list_targets;
std::function<DiagnosticSettings()> current;

void append(HWND window, int control, const std::string& text) {
#ifdef _WIN32
  const int length = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
  std::wstring wide(length, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), length);
  SendDlgItemMessageW(window, control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wide.c_str()));
#else
  SendDlgItemMessage(window, control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
#endif
}
int selection(HWND window, int id) {
  return static_cast<int>(SendDlgItemMessage(window, id, CB_GETCURSEL, 0, 0));
}
void select_item(HWND window, int id, int index) {
  SendDlgItemMessage(window, id, CB_SETCURSEL, index, 0);
}
std::string app_ids(HWND window) {
  char text[4097]{}; // One byte beyond the validated maximum, to reject rather than truncate.
#ifdef _WIN32
  GetDlgItemTextA(window, ids, text, sizeof(text));
#else
  GetDlgItemText(window, ids, text, sizeof(text));
#endif
  return text;
}
bool transient(DiagnosticTarget kind) {
  return kind == DiagnosticTarget::Window || kind == DiagnosticTarget::Fx;
}

struct Controls {
  HWND window = nullptr;
  std::vector<DiagnosticChoice> choices;
  std::vector<std::string> apps;
  bool updating = false;

  void set_ids(const std::string& value) {
    updating = true; // SetDlgItemText may synchronously send EN_CHANGE.
    set_text(window, ids, value);
    updating = false;
  }

  void enable() {
    const auto selected = static_cast<DiagnosticMode>(selection(window, mode));
    const bool debug = selected == DiagnosticMode::Debug;
    EnableWindow(GetDlgItem(window, warnings), selected == DiagnosticMode::Basic);
    for (int id : {duration, refresh, target}) EnableWindow(GetDlgItem(window, id), debug);
    EnableWindow(GetDlgItem(window, ids), debug && choices.at(selection(window, target)).kind == DiagnosticTarget::Apps);
    EnableWindow(GetDlgItem(window, add), debug && !apps.empty());
    for (int i = 0; i < 8; ++i) EnableWindow(GetDlgItem(window, category + i), debug);
  }

  void populate(DiagnosticTarget kind, const std::string& value) {
    auto live = list_targets ? list_targets() : std::vector<DiagnosticChoice>{};
    choices = {{DiagnosticTarget::All, "All apps and Runtime", {}}, {DiagnosticTarget::Apps, "App IDs below (comma-separated)", {}}};
    apps.clear();
    int index = kind == DiagnosticTarget::All ? 0 : 1;
    SendDlgItemMessage(window, add, CB_RESETCONTENT, 0, 0);
    append(window, add, "+ App");
    for (auto& item : live) {
      if (item.kind == kind && item.value == value) index = static_cast<int>(choices.size());
      if (item.kind == DiagnosticTarget::Apps) {
        apps.push_back(item.value);
        append(window, add, item.label);
      }
      choices.push_back(std::move(item));
    }
    // Never widen a vanished instance selection to all apps.
    if (transient(kind) && index == 1) {
      index = static_cast<int>(choices.size());
      choices.push_back({kind, "Unavailable - select another target", value});
    }
    SendDlgItemMessage(window, target, CB_RESETCONTENT, 0, 0);
    for (const auto& item : choices) append(window, target, item.label);
    select_item(window, target, index);
    select_item(window, add, 0);
    enable();
  }

  void show(const DiagnosticSettings& settings) {
    select_item(window, mode, static_cast<int>(settings.mode));
    CheckDlgButton(window, warnings, settings.warnings ? BST_CHECKED : BST_UNCHECKED);
    for (int i = 0; i < 8; ++i)
      CheckDlgButton(window, category + i, (settings.categories & (1u << i)) ? BST_CHECKED : BST_UNCHECKED);
    for (int i = 0; i < 4; ++i) if (settings.minutes == minutes[i]) select_item(window, duration, i);
    set_ids(settings.kind == DiagnosticTarget::Apps ? settings.target : "");
    populate(settings.kind, settings.target);
  }

  void watch_expiry() {
    KillTimer(window, expiry_timer);
    if (current && saved_diagnostics.mode == DiagnosticMode::Debug &&
        (saved_diagnostics.minutes || transient(saved_diagnostics.kind)))
      SetTimer(window, expiry_timer, 1000, nullptr);
  }

  void initialize() {
    for (const auto* label : {"Off", "Basic (errors)", "Debug"}) append(window, mode, label);
    for (const auto* label : {"Manual", "5 min", "15 min", "30 min"}) append(window, duration, label);
#ifdef _WIN32
    RECT bounds{};
    GetWindowRect(GetDlgItem(window, target), &bounds);
    for (int id : {target, add}) SendDlgItemMessageW(window, id, CB_SETDROPPEDWIDTH, 2 * (bounds.right - bounds.left), 0);
#endif
    if (current) saved_diagnostics = current();
    show(saved_diagnostics);
    watch_expiry();
  }

  // Also checked synchronously on Apply so an unrelated edit cannot restart
  // a timed recording between the deadline and the next UI refresh.
  void sync_expiry() {
    if (!current || saved_diagnostics.mode != DiagnosticMode::Debug) return;
    const auto latest = current();
    if (latest.mode == DiagnosticMode::Debug) return;
    saved_diagnostics = latest;
    if (selection(window, mode) == static_cast<int>(DiagnosticMode::Debug)) {
      select_item(window, mode, static_cast<int>(latest.mode));
      enable();
    }
    watch_expiry();
  }

  DiagnosticSettings read() {
    sync_expiry();
    DiagnosticSettings settings;
    settings.mode = static_cast<DiagnosticMode>(selection(window, mode));
    settings.warnings = IsDlgButtonChecked(window, warnings) == BST_CHECKED;
    settings.minutes = minutes.at(selection(window, duration));
    settings.categories = 0;
    for (int i = 0; i < 8; ++i)
      if (IsDlgButtonChecked(window, category + i) == BST_CHECKED) settings.categories |= 1u << i;
    const auto& choice = choices.at(selection(window, target));
    settings.kind = choice.kind;
    settings.target = choice.kind == DiagnosticTarget::Apps ? app_ids(window) : choice.value;
    if (settings.mode == DiagnosticMode::Debug && transient(settings.kind)) {
      const auto live = list_targets();
      if (std::none_of(live.begin(), live.end(), [&](const auto& item) {
        return item.kind == choice.kind && item.value == choice.value;
      })) throw Error("SETTINGS_INVALID", "The selected instance is no longer available. Refresh and select another target.");
    }
    try { validate_diagnostic_settings(settings); }
    catch (const Error&) {
      // Inactive text edits must not prevent stopping a capture. Never turn
      // invalid IDs into a broader All target when Debug is next selected.
      if (settings.mode == DiagnosticMode::Debug || settings.kind != DiagnosticTarget::Apps) throw;
      settings.target = saved_diagnostics.kind == DiagnosticTarget::Apps ? saved_diagnostics.target : "";
      validate_diagnostic_settings(settings);
      set_ids(settings.target);
    }
    return settings;
  }

  bool command(int id, int notification) {
    if (updating) return true;
    if (id == folder && notification == BN_CLICKED) {
      if (diagnostics_open) diagnostics_open();
      return true;
    }
    if (id == refresh && notification == BN_CLICKED) {
      const auto item = choices.at(selection(window, target));
      populate(item.kind, item.kind == DiagnosticTarget::Apps ? app_ids(window) : item.value);
      return true;
    }
    if ((id == mode || id == target || id == add || id == duration) && notification == CBN_SELCHANGE) {
      if (id == target) {
        const auto& item = choices.at(selection(window, target));
        if (item.kind != DiagnosticTarget::Apps) set_ids("");
        else if (!item.value.empty()) set_ids(item.value);
      } else if (id == add) {
        const int position = selection(window, add);
        if (position < 1) return true;
        const auto& app = apps.at(position - 1);
        auto list = app_ids(window);
        if (("," + list + ",").find("," + app + ",") == std::string::npos)
          list += (list.empty() ? "" : ",") + app;
        select_item(window, add, 0);
        select_item(window, target, 1);
        set_ids(list);
      }
      enable();
    } else if (id == ids && notification == EN_CHANGE) {
      select_item(window, target, 1);
    } else if (!(notification == BN_CLICKED && (id == warnings || (id >= category && id < category + 8)))) return false;
    EnableWindow(GetDlgItem(GetParent(window), 0x478), TRUE);
    return true;
  }
};
}
