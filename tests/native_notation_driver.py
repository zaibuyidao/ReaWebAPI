"""Drive the stock notation editor's clef menu in the isolated Windows host."""
import ctypes
from ctypes import wintypes
import time


def visible_staves(editor, score, dpi):
    user, gdi = ctypes.windll.user32, ctypes.windll.gdi32
    outer, inner = wintypes.RECT(), wintypes.RECT()
    user.GetWindowRect(wintypes.HWND(editor), ctypes.byref(outer))
    user.GetWindowRect(wintypes.HWND(score), ctypes.byref(inner))
    width, height = outer.right-outer.left, outer.bottom-outer.top
    x_offset, y_offset = inner.left-outer.left, inner.top-outer.top
    user.GetWindowDC.restype = wintypes.HDC
    gdi.CreateCompatibleDC.restype = wintypes.HDC
    gdi.CreateCompatibleBitmap.restype = wintypes.HBITMAP
    gdi.SelectObject.restype = wintypes.HANDLE
    original = wintypes.HDC(user.GetWindowDC(wintypes.HWND(editor)))
    memory = wintypes.HDC(gdi.CreateCompatibleDC(original))
    bitmap = wintypes.HBITMAP(gdi.CreateCompatibleBitmap(original, width, height))
    previous = gdi.SelectObject(memory, bitmap)
    try:
        if not user.PrintWindow(wintypes.HWND(editor), memory, 2):
            raise RuntimeError("Could not capture the isolated score")
        columns = [round(x*dpi/96)+x_offset for x in (130, 176, 225, 273, 321, 369, 418)]
        rows = []
        for y in range(round(40*dpi/96), inner.bottom-inner.top-30):
            pixels = [gdi.GetPixel(memory,x,y+y_offset) for x in columns]
            if sum(pixel != -1 and max(pixel & 255, pixel >> 8 & 255, pixel >> 16 & 255)<100 for pixel in pixels)>=6:
                if not rows or y>rows[-1]+2:
                    rows.append(y)
        groups = []
        for start in range(len(rows)-4):
            lines = rows[start:start+5]
            intervals = [b-a for a,b in zip(lines, lines[1:])]
            if 5*dpi/96<=min(intervals) and max(intervals)<=20*dpi/96 and max(intervals)-min(intervals)<=2:
                if not groups or lines[0]>groups[-1][-1]:
                    groups.append(lines)
        return groups
    finally:
        gdi.SelectObject(memory, wintypes.HANDLE(previous))
        gdi.DeleteObject(bitmap)
        gdi.DeleteDC(memory)
        user.ReleaseDC(wintypes.HWND(editor), original)


def drive_notation(pid, action="default", text=None):
    user = ctypes.windll.user32
    user.GetSubMenu.restype = wintypes.HMENU
    callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def windows(class_name, parent=None):
        result = []

        @callback
        def visit(hwnd, _):
            owner = wintypes.DWORD()
            user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
            if owner.value == pid and user.IsWindowVisible(hwnd):
                name = ctypes.create_unicode_buffer(64)
                user.GetClassNameW(hwnd, name, len(name))
                if name.value == class_name:
                    result.append(hwnd)
            return True

        if parent:
            user.EnumChildWindows(wintypes.HWND(parent), visit, 0)
        else:
            user.EnumWindows(visit, 0)
        return result

    def wait(read, label):
        for _ in range(25):
            result = read()
            if result:
                return result
            time.sleep(.04)
        raise RuntimeError(label)

    def menu(window):
        result = wintypes.LPARAM()
        user.SendMessageTimeoutW(wintypes.HWND(window), 0x01e1, 0, 0, 2, 60, ctypes.byref(result))
        return result.value

    def labels(handle):
        result = []
        for index in range(user.GetMenuItemCount(wintypes.HMENU(handle))):
            name = ctypes.create_unicode_buffer(128)
            user.GetMenuStringW(wintypes.HMENU(handle), index, name, len(name), 0x0400)
            result.append(name.value.replace("&", ""))
        return result

    def clef_menu(label):
        for popup in windows("#32768"):
            handle = menu(popup)
            if handle and label in (items := labels(handle)):
                return popup, handle, items.index(label)

    def post(window, message, param=0, point=0):
        if not user.PostMessageW(wintypes.HWND(window), message, wintypes.WPARAM(param), wintypes.LPARAM(point)):
            raise ctypes.WinError()

    editors = windows("REAPERmidieditorwnd")
    if len(editors) != 1:
        raise RuntimeError("Expected one isolated MIDI editor")
    score, = wait(lambda: windows("MIDIScoreWindow", editors[0]), "Notation score window is not visible")
    if action == "text":
        from native_dialog_driver import answer

        previous = set(windows("#32770"))
        post(editors[0], 0x0111, 41129)

        def notation_dialog():
            for window in windows("#32770"):
                if window in previous:
                    continue
                caption = ctypes.create_unicode_buffer(256)
                user.GetWindowTextW(wintypes.HWND(window), caption, len(caption))
                if "text" in caption.value.lower() or "notation" in caption.value.lower():
                    return window, caption.value

        dialog, title = wait(notation_dialog, "Notation text dialog did not open")
        if not answer(pid, title, False, filename=text):
            raise RuntimeError(f"Unable to submit the {title} dialog")
        wait(lambda: not user.IsWindowVisible(wintypes.HWND(dialog)), "Notation text dialog stayed open")
        return {"dialog": title, "text": text}
    dpi = user.GetDpiForWindow(wintypes.HWND(score)) or 96

    def choose_clef(y, menu_label, selection, x=45):
        point = (y << 16) | round(x*dpi/96)
        post(score, 0x0204, 2, point)
        post(score, 0x0205, 0, point)
        try:
            popup, handle, index = wait(lambda: clef_menu(menu_label), f"{menu_label} menu at {x},{y} did not open")
        except RuntimeError as error:
            contents = []
            for popup in windows("#32768"):
                handle = menu(popup)
                if handle:
                    contents.extend(labels(handle))
                post(popup,0x0100,0x1b)
            raise RuntimeError(f"{error}. Open menu items: {contents}") from error
        submenu = user.GetSubMenu(wintypes.HMENU(handle), index)
        items = labels(submenu)
        checked = next((name for i, name in enumerate(items)
                        if user.GetMenuState(wintypes.HMENU(submenu), i, 0x0400) & 8), None)
        if selection is None:
            post(popup, 0x0100, 0x1b)
        else:
            post(popup, 0x01e5, index)
            post(popup, 0x0100, 0x27)
            child = wait(lambda: next((w for w in windows("#32768") if menu(w) == submenu), None),
                         "Clef submenu did not open")
            post(child, 0x01e5, items.index(selection))
            post(child, 0x0100, 0x0d)
        wait(lambda: not windows("#32768"), "Staff context menu did not close")
        return checked

    upper = round(191*dpi/96)
    if action in ("lower", "lower-read"):
        user.SetWindowPos(wintypes.HWND(editors[0]), None, 0, 0, round(850*dpi/96), round(720*dpi/96), 0x0002 | 0x0004)
        if action == "lower":
            choose_clef(upper, "Default clef", "Treble+bass")
        before = wait(lambda: visible_staves(editors[0],score,dpi), "No visible staff lines in the isolated score")
        if len(before)<2:
            raise RuntimeError(f"Expected a visible grand staff, observed {before}")
        upper, lower = before[0][2], before[1][2]
        default = choose_clef(upper, "Default clef", None, x=32)
        lowerBefore = choose_clef(lower, "Change clef", "Alto" if action == "lower" else None, x=32)
        upperAfter = choose_clef(upper, "Change clef", None, x=32)
        after = visible_staves(editors[0],score,dpi)
        lowerAfter = choose_clef(lower, "Change clef", None, x=32) if len(after)>1 and abs(after[1][2]-lower)<3 else None
        return {"default": default, "lowerBefore": lowerBefore, "upperAfter": upperAfter,
                "lowerAfter": lowerAfter, "upperY": upper, "lowerY": lower, "before": before, "after": after}

    menu_label = "Change clef" if action.startswith("measure") else "Default clef"
    selections = {"measure": ("Alto", None), "measure-read": (None,)}.get(action, ("Bass", "Treble+bass", None))
    checked = [choose_clef(upper,menu_label,selection) for selection in selections]
    return {"menu": menu_label, "checked": checked, "selected": selections[-2] if len(selections)>1 else None}
