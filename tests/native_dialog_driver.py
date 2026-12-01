"""Answer only dialogs carrying this isolated REAPER profile's unique title."""
import subprocess
import sys


def answer(pid, title, cancel, *, body=None, button_id=None, filename=None):
    if sys.platform == "win32":
        import ctypes
        from ctypes import wintypes
        user = ctypes.windll.user32
        hits = []
        callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

        @callback
        def visit(hwnd, _):
            owner = wintypes.DWORD()
            user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
            if owner.value == pid and user.IsWindowVisible(hwnd):
                caption = ctypes.create_unicode_buffer(512)
                user.GetWindowTextW(hwnd, caption, len(caption))
                if caption.value == title:
                    hits.append(hwnd)
            return True

        user.EnumWindows(visit, 0)
        if not hits:
            return False
        if body is not None:
            matched = []
            get_text = user.SendMessageTimeoutW
            get_text.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
                                 wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t)]
            get_text.restype = ctypes.c_ssize_t
            for dialog in hits:
                @callback
                def text_control(hwnd, _):
                    kind = ctypes.create_unicode_buffer(32)
                    user.GetClassNameW(hwnd, kind, len(kind))
                    if kind.value != "Static":
                        return True
                    caption = ctypes.create_unicode_buffer(len(body)+8)
                    written = ctypes.c_size_t()
                    if get_text(hwnd,0x000d,len(caption),ctypes.addressof(caption),2,150,ctypes.byref(written)):
                        if caption.value.replace("\r\n","\n") == body:
                            matched.append(dialog)
                    return True
                user.EnumChildWindows(wintypes.HWND(dialog),text_control,0)
            hits = list(dict.fromkeys(matched))
            if len(hits) != 1:
                return False
        buttons = []
        edits = []
        @callback
        def button(hwnd, _):
            kind = ctypes.create_unicode_buffer(64)
            user.GetClassNameW(hwnd,kind,len(kind))
            if kind.value == "Button" and user.IsWindowVisible(hwnd) and user.IsWindowEnabled(hwnd):
                buttons.append((user.GetDlgCtrlID(hwnd),hwnd))
            elif filename is not None and kind.value == "Edit" and user.IsWindowVisible(hwnd) and user.IsWindowEnabled(hwnd):
                edits.append((user.GetDlgCtrlID(hwnd),hwnd))
            return True
        user.EnumChildWindows(wintypes.HWND(hits[0]),button,0)
        expected_id = button_id if button_id is not None else (2 if cancel else 1)
        target = next((h for ident,h in buttons if ident == expected_id),None)
        if body is None and target is None and len(buttons) == 1:
            target = buttons[0][1]
        if filename is not None:
            edit = next((h for ident,h in edits if ident in (0x480,0x47c)),None)
            if edit is None and len(edits)==1:
                edit = edits[0][1]
            if not edit or not target:
                return False
            set_text = user.SendMessageTimeoutW
            set_text.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM,
                                 wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t)]
            set_text.restype = ctypes.c_ssize_t
            buffer = ctypes.create_unicode_buffer(filename)
            value = ctypes.c_size_t()
            if not set_text(edit,0x000c,0,ctypes.addressof(buffer),2,150,ctypes.byref(value)) or not value.value:
                return False
        return bool(target and user.PostMessageW(wintypes.HWND(target), 0x00F5, 0, 0))
    if body is not None or button_id is not None or filename is not None:
        raise ValueError("Exact prompt matching is only available in the Windows fixture")
    if sys.platform == "darwin":
        script = '''
        on run argv
          set targetPid to (item 1 of argv) as integer
          set targetTitle to item 2 of argv
          tell application "System Events"
            set p to first application process whose unix id is targetPid
            repeat with w in windows of p
              if name of w is targetTitle or exists (static texts of w whose value is targetTitle) then
                if item 3 of argv is "cancel" then
                  set b to value of attribute "AXCancelButton" of w
                else
                  set b to value of attribute "AXDefaultButton" of w
                end if
                perform action "AXPress" of b
                return "answered"
              end if
            end repeat
          end tell
        end run'''
        result = subprocess.run(["osascript","-e",script,"--",str(pid),title,"cancel" if cancel else "accept"],
                                text=True,capture_output=True,timeout=10)
        if result.returncode and "(-1728)" not in result.stderr:
            raise RuntimeError(result.stderr.strip())
        return result.stdout.strip() == "answered"
    result = subprocess.run(["xdotool","search","--onlyvisible","--name","^"+title+"$"],
                            text=True,capture_output=True)
    if not result.stdout.strip():
        return False
    window = result.stdout.splitlines()[0]
    subprocess.run(["xdotool","windowfocus","--sync",window,"key","Escape" if cancel else "Return"],check=True,timeout=5)
    return True
