#include <swell/swell.h>

// Tests can install their own callbacks when they model a window hierarchy.
decltype(SWELL_CloneGDIObject) SWELL_CloneGDIObject = nullptr;
decltype(DeleteObject) DeleteObject = [](HGDIOBJ) {};
decltype(IsWindow) IsWindow = [](HWND) { return false; };
decltype(GetProp) GetProp = [](HWND,const char*) -> HANDLE { return nullptr; };
decltype(SetProp) SetProp = [](HWND,const char*,HANDLE) -> BOOL { return FALSE; };
decltype(RemoveProp) RemoveProp = [](HWND,const char*) -> HANDLE { return nullptr; };
decltype(IsWindowVisible) IsWindowVisible = [](HWND) { return false; };
decltype(IsWindowEnabled) IsWindowEnabled = [](HWND) { return false; };
decltype(IsChild) IsChild = [](HWND, HWND) { return 0; };
decltype(GetFocus) GetFocus = []() -> HWND { return nullptr; };
decltype(SetFocus) SetFocus = [](HWND) {};
decltype(SendMessage) SendMessage = [](HWND, UINT, WPARAM, LPARAM) -> LRESULT { return 0; };
decltype(GetWindowLong) GetWindowLong = [](HWND, int) -> LONG_PTR { return 0; };
decltype(EnumWindows) EnumWindows = [](BOOL (*)(HWND, LPARAM), LPARAM) -> BOOL { return TRUE; };
decltype(EnumChildWindows) EnumChildWindows = [](HWND, BOOL (*)(HWND, LPARAM), LPARAM) -> BOOL { return TRUE; };
