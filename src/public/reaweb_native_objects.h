#ifndef REAWEB_NATIVE_OBJECTS_H
#define REAWEB_NATIVE_OBJECTS_H

#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

enum ReaWeb_NativeObjectKind {
  REAWEB_NATIVE_CONTROL_SURFACE = 1,
  REAWEB_NATIVE_DOCK_WINDOW = 2,
  REAWEB_NATIVE_FONT = 3,
  REAWEB_NATIVE_RESOURCE_MODULE = 4,
  REAWEB_NATIVE_COMPARATOR = 5,
  REAWEB_NATIVE_DECODER_FACTORY = 6,
  REAWEB_NATIVE_AUDIO_HOOK = 7,
  REAWEB_NATIVE_OSC_RECEIVER = 8,
  REAWEB_NATIVE_SCREENSET = 9,
  REAWEB_NATIVE_OWNED_FONT = 10,
  REAWEB_NATIVE_POST_COMMAND = 11,
  REAWEB_NATIVE_POST_COMMAND2 = 12,
  REAWEB_NATIVE_TIMER = 13,
  REAWEB_NATIVE_ACTION_HOOK = 14,
  REAWEB_NATIVE_ACTION_HOOK2 = 15,
  REAWEB_NATIVE_API = 16,
  REAWEB_NATIVE_TOGGLE_ACTION = 17,
  REAWEB_NATIVE_ACCELERATOR = 18,
  REAWEB_NATIVE_ENCODER_CONFIG = 19,
  REAWEB_NATIVE_PROJECT_CONFIG = 20,
  REAWEB_NATIVE_ENCODER_PROFILE = 21,
  REAWEB_NATIVE_CUSTOM_MENU_HOOK = 22,
  REAWEB_NATIVE_UPDATE_HOOK = 23,
  REAWEB_NATIVE_TOOLBAR_ICON_MAP = 24,
  REAWEB_NATIVE_WINDOW_INFO = 25
};

typedef struct ReaWeb_NativeComparator {
  int (*compare)(const void* left, const void* right);
} ReaWeb_NativeComparator;

typedef struct ReaWeb_NativeDecoderFactory {
  void* (*create)(void* user);
  void* user;
} ReaWeb_NativeDecoderFactory;

typedef struct ReaWeb_NativeOscReceiver {
  void (*receive)(void* user, const char* packet, int size);
  void* user;
} ReaWeb_NativeOscReceiver;

typedef struct ReaWeb_NativeScreenset {
  intptr_t (*callback)(int action, const char* id, void* user, void* data, int size);
  void* user;
} ReaWeb_NativeScreenset;

typedef struct ReaWeb_NativePostCommand {
  void (*callback)(int command, int flag);
} ReaWeb_NativePostCommand;

typedef struct ReaWeb_NativePostCommand2 {
  void (*callback)(void* section, int command, int value, int hardwareValue, int relativeMode, void* window, void* project);
} ReaWeb_NativePostCommand2;

typedef struct ReaWeb_NativeTimer {
  void (*callback)(void);
} ReaWeb_NativeTimer;

typedef struct ReaWeb_NativeActionHook {
  bool (*callback)(int command, int flag);
} ReaWeb_NativeActionHook;

typedef struct ReaWeb_NativeActionHook2 {
  bool (*callback)(void* section, int command, int value, int hardwareValue, int relativeMode, void* window);
} ReaWeb_NativeActionHook2;

typedef struct ReaWeb_NativeToggleAction {
  int (*callback)(int command);
} ReaWeb_NativeToggleAction;

typedef struct ReaWeb_NativeCustomMenuHook {
  void (*callback)(const char* menu_id, void* menu, int flag);
} ReaWeb_NativeCustomMenuHook;

typedef struct ReaWeb_NativeUpdateHook {
  void (*callback)(void);
} ReaWeb_NativeUpdateHook;

typedef struct ReaWeb_NativeWindowInfo {
  int (*callback)(void* window, intptr_t infoType);
} ReaWeb_NativeWindowInfo;

typedef struct ReaWeb_NativeToolbarIconMap {
  const char* (*callback)(const char* toolbar, int command, int state);
} ReaWeb_NativeToolbarIconMap;

typedef struct ReaWeb_NativeApi {
  void* address;
  int (*invoke)(void* user, const char* args, int args_size, char* result, int result_capacity);
  void* user;
} ReaWeb_NativeApi;

typedef struct ReaWeb_NativeEncoderConfig {
  const char* data;
  int size;
} ReaWeb_NativeEncoderConfig;

typedef struct ReaWeb_NativeEncoderProfile {
  ReaWeb_NativeEncoderConfig config;
  int channels;
  int sample_rate;
  int build_peaks;
} ReaWeb_NativeEncoderProfile;

/* Resolve ReaWeb_PublishNativeObject through REAPER's GetFunc. Use REAPER's
   main thread for publication, unpublication, and native object teardown.
   The ID is case sensitive and can contain up to 64 ASCII letters, digits,
   dots, underscores, or hyphens. Use a plugin-specific ID.
   For a surface, pass the exact registered IReaperControlSurface*.
   For a window, pass a live, dockable HWND owned by the publishing extension.
   Pass a live HFONT from the host's GDI or SWELL implementation. Copy mode
   creates a GDI font or retains a separate SWELL reference. A borrow pins
   the publication until the LICE font is replaced or destroyed.
   Publishing REAWEB_NATIVE_OWNED_FONT transfers a live HFONT on success.
   Withdraw an unused offer to delete it. A consumer can take it once.
   For a resource module on Windows, pass a live HINSTANCE for the loaded module or resource mapping.
   For a comparator, keep a ReaWeb_NativeComparator alive until unpublication.
   Its callback executes synchronously on REAPER's main thread and must not
   throw, reenter the bridge, or retain the compared record pointers.
   A ReaWeb_NativeDecoderFactory returns an exclusive ISimpleMediaDecoder*
   or null. Keep the decoder implementation loaded until every decoder it
   created and every SDK duplicate have been destroyed. Callbacks must not
   throw or reenter the bridge.
   For an audio hook, pass an idle SDK audio_hook_register_t* and retain its
   storage and userdata until unpublication succeeds. Use only realtime-safe
   code in its audio-thread callback. The same hook may be installed once.
   OSC receivers and screensets pass the declared callback and userdata to
   REAPER. Keep the descriptor, callback and userdata alive and immutable
   until unpublication succeeds. Callbacks must not throw or reenter the bridge.
   Post-command callbacks must be idle when published. Do not register them
   independently while the bridge holds them. Section, window and project
   arguments are borrowed for the duration of the callback.
   A timer callback runs on REAPER's main thread. Publish it idle and retain
   the descriptor until withdrawal succeeds. Do not register it independently.
   Action hooks use the SDK hookcommand or hookcommand2 ABI and the same idle
   publication contract. A true result consumes the action. Section and window
   pointers are borrowed during the callback. Do not reenter the bridge.
   A toggle-action callback has the same idle publication contract. Return
   -1 for an unhandled command, 0 for off and 1 for on.
   A custom-menu hook uses the SDK hookcustommenu ABI. REAPER borrows the
   callback for initialization (flag 0) and before display (flag 1). Menu
   pointers are valid only inside that callback. Publish it idle, keep the
   descriptor alive until withdrawal succeeds, and do not reenter the bridge.
   An update hook follows the same idle publication and withdrawal contract.
   REAPER calls it during timeline updates on its main thread.
   A window-info hook uses the SDK two-argument hwnd_info ABI. The window
   is borrowed for the callback. Follow the same idle publication and
   withdrawal contract, and do not reenter the bridge from the callback.
   A toolbar icon map uses the SDK toolbar_icon_map ABI. Return null to keep
   the host icon. Keep any returned icon name valid until withdrawal succeeds.
   The callback follows the same idle publication and withdrawal contract.
   For an accelerator, pass an idle SDK gaccel_register_t for the publisher's
   command ID. Retain the descriptor and description without changes until
   unpublication succeeds. Register it only through the bridge while retained.
   An encoder configuration must be valid for its installed encoder. Retain
   the immutable descriptor and data until withdrawal. The bridge copies it.
   An encoder profile attests that the installed factory accepts its exact
   configuration, channel count, sample rate and build_peaks flag (0 or 1).
   Use it with PCM_Sink_CreateEx. Keep the immutable descriptor and data until
   withdrawal. Keep the factory implementation loaded while any sink is live.
   A native API descriptor binds the exact address returned by GetFunc to a
   synchronous JSON adapter. The adapter receives an array of arguments as
   UTF-8 and writes one UTF-8 JSON value. Return its byte length, or a negative
   value on failure. Do not retain the buffers, throw, or reenter the bridge.
   Withdrawal returns 0 while an active SDK registration or borrowed font
   retains the publication. Retry after its document resource is released.
   Unpublish with the same kind, ID and pointer before unregistering a surface
   or destroying a window, deleting a font, or unloading a module.
   The extension retains ownership.
   Return 1 on success and 0 for an invalid or conflicting publication. */
typedef int (*ReaWeb_PublishNativeObjectFn)(int kind, const char* id, void* object, int publish);

#endif
