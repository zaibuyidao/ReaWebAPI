BEGIN
  GROUPBOX "ReaWebAPI settings", 1000, 0, 0, 330, 300
  CONTROL "Use sRGB for WebView rendering on Windows (requires REAPER restart)", 1001, "Button", BS_AUTOCHECKBOX | WS_TABSTOP, 10, 10, 300, 12
  LTEXT "Preloaded WebView containers:", -1, 10, 29, 104, 12
  EDITTEXT 1004, 118, 26, 30, 14, ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP
  LTEXT "(0 = off)", -1, 152, 29, 50, 12
#ifdef REAWEB_EXTERNAL_CLIENTS
#include "../external_clients/controls.inc"
#define REAWEB_DIAGNOSTICS_TOP 168
#else
#define REAWEB_DIAGNOSTICS_TOP 44
#endif
  GROUPBOX "Diagnostics", 1020, 10, REAWEB_DIAGNOSTICS_TOP, 310, 108
  CONTROL "Enable App debug logging", 1021, "Button", BS_AUTOCHECKBOX | WS_TABSTOP, 20, REAWEB_DIAGNOSTICS_TOP + 12, 285, 12
  LTEXT "Target App ID:", -1, 20, REAWEB_DIAGNOSTICS_TOP + 31, 62, 12
  EDITTEXT 1022, 84, REAWEB_DIAGNOSTICS_TOP + 28, 220, 14, ES_AUTOHSCROLL | WS_TABSTOP
  CONTROL "Enable Runtime debug logging", 1023, "Button", BS_AUTOCHECKBOX | WS_TABSTOP, 20, REAWEB_DIAGNOSTICS_TOP + 48, 285, 12
  PUSHBUTTON "Open diagnostics log folder", 1024, 20, REAWEB_DIAGNOSTICS_TOP + 67, 140, 16
  LTEXT "Apply to activate logging and health monitoring.", -1, 20, REAWEB_DIAGNOSTICS_TOP + 90, 285, 12
  PUSHBUTTON "Restore defaults", 1003, 250, 282, 70, 14
END
#undef REAWEB_DIAGNOSTICS_TOP
