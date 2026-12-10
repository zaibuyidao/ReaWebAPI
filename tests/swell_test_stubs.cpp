#include <swell/swell.h>

// Tests can install their own callbacks when they model a window hierarchy.
decltype(IsWindow) IsWindow = [](HWND) { return false; };
decltype(GetWindowLong) GetWindowLong = [](HWND, int) -> LONG_PTR { return 0; };
decltype(EnumWindows) EnumWindows = [](BOOL (*)(HWND, LPARAM), LPARAM) -> BOOL { return TRUE; };
decltype(EnumChildWindows) EnumChildWindows = [](HWND, BOOL (*)(HWND, LPARAM), LPARAM) -> BOOL { return TRUE; };
