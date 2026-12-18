"""Run targeted Native SDK contracts without rerunning the baseline host suite."""
import argparse
import errno
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import wave

ASIO_SIGNED_CASES = {"source-slice-asio-128-signed-seek-controls", "source-slice-asio-128-fixed-restart-trace",
                     "source-slice-asio-128-marker-restart-trace", "source-slice-asio-128-sdk-restart-replay",
                     "source-slice-asio-128-landmark-replay", "source-slice-asio-128-landmark-aligned", "source-slice-asio-128-project-clock",
                     "source-slice-asio-128-landmark-distinct", "source-slice-wasapi-landmark-coded", "source-slice-wasapi-landmark-wide",
                     "source-slice-wasapi-paired-restart",
                     "source-slice-asio-128-project-clock-reference", "source-slice-asio-128-project-clock-live"}
ASIO_STEREO_CASES = ASIO_SIGNED_CASES | {"source-slice-asio-128-track-audio-controls",
                                       "source-slice-asio-128-calibrated-audio-controls",
                                       "source-slice-asio-128-short-seek-matrix", "source-slice-asio-128-cursor-timing",
                                       "source-slice-asio-128-cursor-audible-timing", "source-slice-asio-128-managed-zero",
                                       "source-slice-asio-128-short-forward-confirmation", "source-slice-asio-128-short-forward-step",
                                       "source-slice-wasapi-short-forward", "source-slice-wasapi-zero-ramp", "source-slice-wasapi-auto-ramp",
                                       "source-slice-asio-128-stop-liveness", "source-midi-native-voice-receiver"}
PEAK_SNAPSHOT_FILE_CASES = {"peak-bitmap-source-background-snapshot", "peak-bitmap-source-expanded-snapshot",
                            "peak-bitmap-source-disk-fault", "peak-bitmap-source-disk-full"}
PEAK_DISK_FULL_SIZE = 240 * 1024 * 1024 - 4


def fill_snapshot_volume(app, scratch, stop):
    request = app / "sdk-peak-disk-request.txt"
    release = app / "sdk-peak-disk-release.txt"
    receipt = app / "sdk-peak-disk-receipt.json"
    reserve = scratch / "reserve.bin"
    cluster = 4096
    try:
        with reserve.open("x+b", buffering=0) as filler:
            free = shutil.disk_usage(scratch).free
            reserve_bytes = (free - PEAK_DISK_FULL_SIZE - 8 * 1024 * 1024) // cluster * cluster
            if reserve_bytes <= 0:
                raise RuntimeError("Fixture volume needs enough space for the initial snapshot preflight")
            filler.truncate(reserve_bytes)
            (app / "sdk-peak-disk-armed.txt").write_text("1", encoding="ascii")
            while not stop.is_set():
                if request.is_file():
                    for candidate in scratch.glob("reaweb-peak-*/*"):
                        try:
                            partial = candidate.stat().st_size
                        except FileNotFoundError:
                            continue
                        if partial >= PEAK_DISK_FULL_SIZE:
                            raise RuntimeError("Copy completed before the volume was filled")
                        if partial >= 128 * 1024:
                            break
                    else:
                        stop.wait(.001)
                        continue
                    break
                stop.wait(.005)
            else:
                return
            initial_free = shutil.disk_usage(scratch).free
            # Allocate NTFS clusters in larger steps, then confirm the precise OS failure.
            while True:
                free = shutil.disk_usage(scratch).free
                reserve_bytes = filler.seek(0, os.SEEK_END)
                extra = max(cluster, (free - cluster) // cluster * cluster)
                try:
                    filler.truncate(reserve_bytes + extra)
                except OSError as exc:
                    if exc.errno != errno.ENOSPC and getattr(exc, "winerror", None) not in (39, 112):
                        raise
                    remaining = shutil.disk_usage(scratch).free
                    if remaining < cluster:
                        receipt.write_text(json.dumps({"partial":partial,"freeBefore":initial_free,"freeAfter":remaining,
                                                       "errno":exc.errno,"winerror":getattr(exc,"winerror",None)}),encoding="ascii")
                        break
                if stop.is_set():
                    return
            while not release.is_file() and not stop.wait(.01):
                pass
    except Exception as exc:
        receipt.write_text(json.dumps({"error":str(exc)},ensure_ascii=True),encoding="ascii")
    finally:
        reserve.unlink(missing_ok=True)
        (app / "sdk-peak-disk-released.txt").write_text("1", encoding="ascii")

RENDER_STATISTICS_CASES = {"CalcMediaSrcLoudness", "windows-audit-evidence-render-statistics", "windows-audit-evidence-render-action"}
MODAL_TESTS = {
    "APITest": (r"api|^REAPER$", "ok"),
    "DoActionShortcutDialog": (r"keyboard|shortcut|midi.*osc", "close"),
    "EditTempoTimeSigMarker": (r"tempo|time signature", "close"),
    "GR_SelectColor": (r"colou?r", "close"),
    "ViewPrefs": (r"preferences", "close"),
    "PitchShiftSubModeMenu": (r"", "menu"),
    "ShowPopupMenu": (r"", "menu"),
    "windows-audit-sdk-item-popup": (r"", "menu"),
    "windows-audit-evidence-popup-track_input": (r"", "menu"),
    "windows-audit-evidence-popup-track_area": (r"", "menu"),
    "windows-audit-evidence-popup-track_routing": (r"", "menu"),
    "windows-audit-evidence-popup-ruler": (r"", "menu"),
    "windows-audit-evidence-popup-envelope": (r"", "menu"),
    "windows-audit-evidence-popup-envelope_point": (r"", "menu"),
    "windows-audit-evidence-popup-envelope_item": (r"", "menu"),
    "windows-audit-sdk-custom-context-use": (r"", "menu"),
    "windows-audit-custom-menu-hook": (r"", "menu"),
    "CalcMediaSrcLoudness": (r"^finished in", "close"),
    "windows-audit-evidence-render-statistics": (r"^finished in", "close"),
    "windows-audit-evidence-render-action": (r"^finished in", "close"),
    "CSurf_OnRecord": (r"^select files to save or delete$", "save"),
    "StuffMIDIMessage": (r"^select files to save or delete$", "save"),
    "StuffMIDIMessage-native": (r"^select files to save or delete$", "save"),
    "MIDI_GetRecentInputEvent": (r"^select files to save or delete$", "save"),
    "CrossfadeEditor_OnCommand": (r"^actions\b", "close"),
    "screenset_updateLastFocus": (r"^save windows screenset #1$", "save-screenset"),
    "windows-audit-sdk-screenset-state": (r"^save windows screenset #1$", "save-screenset"),
    "windows-audit-published-screenset": (r"^save windows screenset #1$", "save-screenset"),
    "windows-audit-published-screenset-legacy": (r"^save windows screenset #1$", "save-screenset"),
    "windows-audit-exact-legacy-screenset": (r"^save windows screenset #1$", "save-screenset"),
    "custom-menu-named-section": (r"customiz.*(?:menu|toolbar)|menu.*toolbar", "close"),
}
DISK_ERROR_CASES = {f"windows-audit-evidence-disk-{kind}-{subject}"
                    for kind in ("unknown", "full") for subject in ("direct", "bridge")}
MODAL_TESTS.update(dict.fromkeys(DISK_ERROR_CASES, (r"^select files to save or delete$", "save")))
DIRTY_CACHE_CASES = {"track-item-dirty-native-cache", "track-item-dirty-native-cache-item"}
OSC_LEARN_CASES = {"osc-action-shortcut", "osc-action-shortcut2", "osc-track-mute-shortcut", "osc-track-mute-shortcut2",
                   "windows-audit-osc-optional"}
CACHE_STATE_CASES = {"ClearPeakCache-generation", "screenset-registered-focus", "mac-live-cursor-context",
                     "DockWindowRefresh-cocoa", "windows-audit-params-screenset_updateLastFocus"} | DIRTY_CACHE_CASES
# The state readbacks are valid for these REAPER 7.86 binaries.
CACHE_STATE_HOST_SHA256 = {
    "win32": "1d3befc95395b722d16647dc92b9fc6ba35b8f67037227fe1f6dbb12e35a7c1d",
    "darwin": "9bb04baf6b8468eebe97d5c27d58ef37aefbeec9af4db89e2e5bad5680b946b0",
    "linux": "5a3e7719e21f1f29c18aabae13ea683108e1ffdfbbbbbe70f39590b340d44482",
}


def observe_vst3_preset_window(user, callback, hwnd, title, window_class, path, step, events, contents, pid):
    import ctypes
    from ctypes import wintypes

    mode = step.split()[1]
    if mode not in ("call", "run"):
        return
    pointer = events.get(step+":pointer")
    if pointer and step+":restored" not in events and not user.IsWindow(wintypes.HWND(pointer[0])):
        pos = wintypes.POINT()
        if user.GetCursorPos(ctypes.byref(pos)) and [pos.x,pos.y]==pointer[1]:
            user.SetCursorPos(*pointer[2])
        events[step+":restored"] = True
    if "ysfx" in title.lower() and step+":opened" not in events:
        controls = []

        @callback
        def find_preset_button(child, _):
            if not user.IsWindowVisible(child):
                return True
            name = ctypes.create_unicode_buffer(32)
            user.GetClassNameW(child,name,len(name))
            label = contents(child)
            if label and len(label)<128:
                controls.append((name.value,label))
            if name.value=="Button" and label.strip()=="+":
                user.PostMessageW(child,0x00f5,0,0)
                events[step+":opened"] = title
                return False
            return True

        user.EnumChildWindows(hwnd,find_preset_button,0)
        events[step+":controls"] = controls
    if window_class=="#32768" and step+":selected" not in events:
        user.SendMessageW.restype = ctypes.c_ssize_t
        menu = user.SendMessageW(hwnd,0x01e1,0,0)
        if not menu:
            return
        labels = []
        for index in range(min(user.GetMenuItemCount(wintypes.HMENU(menu)),80)):
            label = ctypes.create_unicode_buffer(512)
            user.GetMenuStringW(wintypes.HMENU(menu),index,label,len(label),0x0400)
            labels.append(label.value)
            state = user.GetMenuState(wintypes.HMENU(menu),index,0x0400)
            if not re.search(r"(?:export|save).*?(?:vst3|vstpreset)",label.value,re.I):
                continue
            if state&3:
                events[step+":disabled"] = label.value
                continue
            user.GetForegroundWindow.restype = wintypes.HWND
            owner = wintypes.DWORD()
            user.GetWindowThreadProcessId(user.GetForegroundWindow(),ctypes.byref(owner))
            rect = wintypes.RECT()
            if owner.value!=pid or not user.GetMenuItemRect(hwnd,wintypes.HMENU(menu),index,ctypes.byref(rect)):
                break
            point = wintypes.POINT((rect.left+rect.right)//2,(rect.top+rect.bottom)//2)
            user.WindowFromPoint.argtypes = [wintypes.POINT]
            user.WindowFromPoint.restype = wintypes.HWND
            old = wintypes.POINT()
            if (user.WindowFromPoint(point)==hwnd and not user.GetAsyncKeyState(1)&0x8000
                    and user.GetCursorPos(ctypes.byref(old)) and user.SetCursorPos(point.x,point.y)):
                user.mouse_event(2,0,0,0,0)
                user.mouse_event(4,0,0,0,0)
                events[step+":selected"] = label.value
                events[step+":pointer"] = [hwnd,[point.x,point.y],[old.x,old.y]]
            break
        events[step+":menu"] = labels
    if (window_class=="#32770" and step+":selected" in events and step+":saved" not in events
            and re.search(r"^(?:save as)$|(?:save|export).*?(?:vst3|vstpreset|preset)",title,re.I)):
        edits = []

        @callback
        def find_filename(child, _):
            kind = ctypes.create_unicode_buffer(32)
            user.GetClassNameW(child,kind,len(kind))
            if kind.value=="Edit" and user.IsWindowVisible(child) and user.IsWindowEnabled(child):
                edits.append(child)
            return True

        user.EnumChildWindows(hwnd,find_filename,0)
        button = user.GetDlgItem(hwnd,1)
        if edits and button:
            filename = ctypes.create_unicode_buffer(str((path.parent/f"sdk-042-export-{mode}.vstpreset").resolve()))
            result = ctypes.c_size_t()
            if user.SendMessageTimeoutW(edits[0],0x000c,0,wintypes.LPARAM(ctypes.addressof(filename)),
                                        2,100,ctypes.byref(result)):
                user.PostMessageW(button,0x00f5,0,0)
                events[step+":saved"] = title


def release_item_edit(user, state, ctypes, wintypes):
    if state["phase"] in ("pressed", "moving", "held"):
        user.mouse_event(4, 0, 0, 0, 0)
    current = wintypes.POINT()
    if user.GetCursorPos(ctypes.byref(current)) and [current.x, current.y] == state["point"]:
        user.SetCursorPos(*state["previous"])
    state["phase"] = "released"


def send_xvfb_drag(x, y, destination, release):
    display = os.environ.get("DISPLAY", "")
    if not display.startswith(":") or not display[1:].isdigit():
        raise RuntimeError("Arrange drag tests require a private Xvfb display")
    server = Path("/tmp/.X" + display[1:] + "-lock").read_text().strip()
    if Path("/proc", server, "comm").read_text().strip() != "Xvfb":
        raise RuntimeError("Arrange drag tests require Xvfb")

    def post(kind, column):
        action = {1: ["mousedown", "1"], 2: ["mouseup", "1"]}.get(kind, ["mousemove", str(column), str(y)])
        subprocess.run(["xdotool", *action], check=True, timeout=2)

    if release:
        post(2, destination)
        return
    post(5, x)
    time.sleep(.1)
    post(1, x)
    for i in range(1, 9):
        time.sleep(.035)
        post(6, x + (destination-x)*i//8)


def drive_item_edit(user, pid, app, step, events, ctypes, wintypes):
    if not step.startswith("windows-audit-evidence-item-drag-external-"):
        return
    test, mode = step.split(" ", 1)
    request = app / f"sdk-item-drag-{test.rsplit('-', 1)[1]}-{mode}.json"
    if not request.is_file():
        return
    try:
        phase, x, y, destination = json.loads(request.read_bytes())
    except (UnicodeError, ValueError):
        return
    user.GetForegroundWindow.restype = wintypes.HWND
    user.WindowFromPoint.argtypes = [wintypes.POINT]
    user.WindowFromPoint.restype = wintypes.HWND

    def owned(window):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(window, ctypes.byref(owner))
        return owner.value == pid

    key = step + ":external"
    state = events.get(key)
    if state is None:
        old = wintypes.POINT()
        if (phase != "start" or user.GetAsyncKeyState(1) & 0x8000
                or not owned(user.GetForegroundWindow())
                or not owned(user.WindowFromPoint(wintypes.POINT(x, y)))
                or not user.GetCursorPos(ctypes.byref(old))
                or not user.SetCursorPos(x, y)):
            return
        events[key] = {"phase": "positioned", "point": [x, y], "previous": [old.x, old.y],
                       "started": time.monotonic()}
        return
    if state["phase"] == "released":
        return
    if phase == "release" or time.monotonic() - state["started"] > 7 or not owned(user.GetForegroundWindow()):
        release_item_edit(user, state, ctypes, wintypes)
        return
    if state["phase"] == "positioned":
        if user.GetAsyncKeyState(1) & 0x8000 or not owned(user.WindowFromPoint(wintypes.POINT(x, y))):
            return
        user.mouse_event(2, 0, 0, 0, 0)
        state["phase"] = "pressed"
    elif state["phase"] in ("pressed", "moving"):
        current_x = state["point"][0]
        next_x = min(destination, current_x + 15) if destination > current_x else max(destination, current_x - 15)
        if user.SetCursorPos(next_x, y):
            state["point"] = [next_x, y]
            state["phase"] = "held" if next_x == destination else "moving"


def observe_windows(pid, path, step, events):
    import ctypes
    from ctypes import wintypes

    user = ctypes.windll.user32
    drive_item_edit(user, pid, path.parent, step, events, ctypes, wintypes)
    user.GetMenu.argtypes = [wintypes.HWND]
    user.GetMenu.restype = wintypes.HMENU
    user.GetWindow.argtypes = [wintypes.HWND,wintypes.UINT]
    user.GetWindow.restype = wintypes.HWND
    user.GetDlgItem.argtypes = [wintypes.HWND,ctypes.c_int]
    user.GetDlgItem.restype = wintypes.HWND
    callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    windows = []
    editor_visible = False

    @callback
    def editor_child(hwnd, _):
        nonlocal editor_visible
        if user.IsWindowVisible(hwnd):
            name = ctypes.create_unicode_buffer(128)
            user.GetClassNameW(hwnd,name,len(name))
            editor_visible |= "midieditor" in name.value.lower()
        return True

    def contents(hwnd):
        result = ctypes.c_size_t()
        caption = ctypes.create_unicode_buffer(4096)
        if user.SendMessageTimeoutW(wintypes.HWND(hwnd), 0x000d, wintypes.WPARAM(len(caption)),
                                    wintypes.LPARAM(ctypes.addressof(caption)), 2, 60, ctypes.byref(result)):
            return caption.value
        return ""

    @callback
    def visit(hwnd, _):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value != pid or not user.IsWindowVisible(hwnd):
            return True
        caption, cls = ctypes.create_unicode_buffer(512), ctypes.create_unicode_buffer(128)
        user.GetWindowTextW(hwnd, caption, len(caption))
        user.GetClassNameW(hwnd, cls, len(cls))
        rect = wintypes.RECT()
        user.GetWindowRect(hwnd, ctypes.byref(rect))
        if step.startswith(("DockWindowActivate ","dock-own-window ")):
            editor_child(hwnd,0)
            user.EnumChildWindows(wintypes.HWND(hwnd),editor_child,0)
        row = {"title": caption.value, "class": cls.value,
               "rect": [rect.left, rect.top, rect.right, rect.bottom]}
        if cls.value == "REAPERwnd":
            row["title"] = "REAPER"
            menu = user.GetMenu(wintypes.HWND(hwnd))
            labels = []
            if menu:
                for index in range(user.GetMenuItemCount(wintypes.HMENU(menu))):
                    label = ctypes.create_unicode_buffer(256)
                    user.GetMenuStringW(wintypes.HMENU(menu), index, label, len(label), 0x0400)
                    labels.append(label.value)
            row["menu"] = labels
            if step.startswith("Help_Set "):
                help_text = []

                @callback
                def help_control(child, _):
                    kind = ctypes.create_unicode_buffer(64)
                    user.GetClassNameW(child,kind,len(kind))
                    if kind.value in ("Static","msctls_statusbar32"):
                        message = contents(child)
                        if message.startswith("SDK native help"):
                            help_text.append(message)
                    return True

                user.EnumChildWindows(wintypes.HWND(hwnd),help_control,0)
                row["help"] = help_text
        if caption.value == "ReaScript console output":
            controls = []

            @callback
            def edit(child, _):
                kind = ctypes.create_unicode_buffer(64)
                user.GetClassNameW(child, kind, len(kind))
                if "edit" in kind.value.lower():
                    controls.append(contents(child))
                return True

            user.EnumChildWindows(wintypes.HWND(hwnd), edit, 0)
            row["console"] = "\n".join(controls)
        if cls.value=="#32770" and "Visual C++ Runtime Library" in caption.value and step.startswith((
                "midi-source-", "windows-audit-project-file-reference-extended-")):
            lines=[]
            @callback
            def runtime_child(child,_):
                text=contents(child)
                if text and len(text)<4096:
                    lines.append(text)
                return True
            user.EnumChildWindows(wintypes.HWND(hwnd),runtime_child,0)
            owner=user.GetWindow(wintypes.HWND(hwnd),4)
            evidence={"title":caption.value,"pid":pid,"tid":user.GetWindowThreadProcessId(hwnd,None),
                      "owner":int(owner or 0),"controls":lines}
            records=events.setdefault("runtime-dialogs",[])
            if evidence not in records:
                records.append(evidence)
        if step.startswith("update_disk_counters ") and "performance meter" in caption.value.lower():
            disk = []

            @callback
            def read_counters(child, _):
                text = contents(child)
                disk.extend(line for line in text.splitlines() if re.search(r"disk|(?:read|write)\s*:",line,re.I))
                return True

            user.EnumChildWindows(wintypes.HWND(hwnd),read_counters,0)
            row["disk"] = disk
        windows.append(row)
        name = step.split(" ",1)[0]
        if name=="windows-audit-evidence-vst3-exported-preset" and step.endswith(" export"):
            observe_vst3_preset_window(user,callback,hwnd,caption.value,cls.value,path,step,events,contents,pid)
        if name=="custom-menu-named-section" and cls.value=="#32770" and re.search(MODAL_TESTS[name][0],caption.value,re.I):
            menu_choices = []

            def control_message(handle,message,param=0,buffer=None):
                result = ctypes.c_size_t()
                target = ctypes.addressof(buffer) if buffer is not None else 0
                if user.SendMessageTimeoutW(wintypes.HWND(handle),message,wintypes.WPARAM(param),
                                            wintypes.LPARAM(target),2,60,ctypes.byref(result)):
                    return ctypes.c_ssize_t(result.value).value
                return -1

            @callback
            def read_choices(child, _):
                kind = ctypes.create_unicode_buffer(32)
                user.GetClassNameW(child,kind,len(kind))
                if kind.value in ("ComboBox","ListBox"):
                    count, length, read = (0x146,0x149,0x148) if kind.value=="ComboBox" else (0x18b,0x18a,0x189)
                    total = control_message(child,count)
                    for index in range(min(total,256)):
                        size = control_message(child,length,index)
                        if 0<size<2048:
                            label = ctypes.create_unicode_buffer(size+1)
                            if control_message(child,read,index,label)>=0:
                                menu_choices.append(label.value)
                return True
            user.EnumChildWindows(wintypes.HWND(hwnd),read_choices,0)
            row["menuChoices"] = menu_choices
        if name in OSC_LEARN_CASES and caption.value == "Keyboard/MIDI/OSC Input":
            learned = []

            @callback
            def read_binding(child, _):
                if "/reaweb-sdk/test-action" in contents(child):
                    learned.append(child)
                    return False
                return True

            user.EnumChildWindows(wintypes.HWND(hwnd),read_binding,0)
            button = user.GetDlgItem(wintypes.HWND(hwnd),1)
            if learned and button and user.IsWindowEnabled(button):
                user.PostMessageW(button,0x00f5,0,0)
        if name in DISK_ERROR_CASES and cls.value=="#32770":
            details = []
            buttons = []

            @callback
            def record_error_text(child, _):
                value = contents(child)
                if value:
                    details.append(value)
                    if value.strip().lower() in {"ok", "close", "确定"}:
                        buttons.append(child)
                return True

            user.EnumChildWindows(wintypes.HWND(hwnd),record_error_text,0)
            if re.search(r"disk.*(?:full|write error)|error writing", " ".join([caption.value, *details]), re.I):
                events[step+":writeError"] = {"title": caption.value, "texts": details}
                button = user.GetDlgItem(wintypes.HWND(hwnd),1) or (buttons[0] if buttons else None)
                if button:
                    user.PostMessageW(button,0x00f5,0,0)
                user.PostMessageW(wintypes.HWND(hwnd),0x0010,0,0)
        if name in RENDER_STATISTICS_CASES and cls.value=="#32770" and caption.value=="REAPER Error":
            details = []

            @callback
            def render_error(child, _):
                kind = ctypes.create_unicode_buffer(32)
                user.GetClassNameW(child,kind,len(kind))
                if kind.value=="Static":
                    text = contents(child)
                    if text:
                        details.append(text)
                return True

            user.EnumChildWindows(wintypes.HWND(hwnd),render_error,0)
            row["error"] = details
            if any(text.startswith("Render statistics are not available because the preference") for text in details):
                yes = user.GetDlgItem(wintypes.HWND(hwnd),6)
                if yes:
                    user.PostMessageW(yes,0x00f5,0,0)
        if name in {"windows-audit-sdk-render-context","windows-audit-sdk-script-context"} and cls.value=="#32770":
            messages = []

            @callback
            def collect_diagnostic(child, _):
                value = contents(child)
                if value and ("SDK audit " in value or
                              (name=="windows-audit-sdk-render-context" and caption.value=="Render Error")):
                    messages.append(value)
                return True

            user.EnumChildWindows(wintypes.HWND(hwnd),collect_diagnostic,0)
            if messages:
                diagnostics = events.setdefault(step+":diagnostics",[])
                diagnostics.extend(value for value in messages if value not in diagnostics)
                button = user.GetDlgItem(wintypes.HWND(hwnd),1)
                if button and user.IsWindowEnabled(button):
                    user.PostMessageW(button,0x00f5,0,0)
                else:
                    user.PostMessageW(wintypes.HWND(hwnd),0x0010,0,0)
        if name in MODAL_TESTS and step not in events:
            title, operation = MODAL_TESTS[name]
            is_target = cls.value == "#32768" if operation == "menu" else \
                cls.value == "#32770" and re.search(title, caption.value, re.I)
            if is_target:
                if name=="custom-menu-named-section":
                    mode=step.split()[1]
                    choices=row.get("menuChoices",[])
                    ready=all(any(label in choice for choice in choices) for label in
                              (f"SDK Bridge Named {mode}",f"SDK C++ Named {mode}"))
                    if not ready and time.monotonic()-events.setdefault("wait:"+step,time.monotonic())<1.5:
                        return True
                if operation == "menu":
                    if name.startswith("windows-audit-evidence-popup-"):
                        user.SendMessageW.restype = ctypes.c_ssize_t
                        tree = user.SendMessageW(wintypes.HWND(hwnd),0x01e1,0,0)
                        if tree:
                            labels = []
                            menu = wintypes.HMENU(tree)
                            for index in range(min(user.GetMenuItemCount(menu),64)):
                                label = ctypes.create_unicode_buffer(512)
                                user.GetMenuStringW(menu,index,label,len(label),0x0400)
                                labels.append(label.value)
                            row["items"] = labels
                    popup_owner = user.GetWindow(wintypes.HWND(hwnd),4)
                    if popup_owner:
                        user.PostMessageW(popup_owner,0x001f,0,0)
                    user.PostMessageW(wintypes.HWND(hwnd),0x0100,0x1b,0)
                elif operation in ("ok","save","save-screenset"):
                    buttons = []
                    expected = {"ok":{"ok"},"save":{"save all"},"save-screenset":{"ok","save"}}[operation]

                    @callback
                    def close_button(child, _):
                        label = contents(child).replace("&","").strip().lower()
                        if user.IsWindowEnabled(child) and user.IsWindowVisible(child) and label in expected:
                            buttons.append(child)
                        return True

                    user.EnumChildWindows(wintypes.HWND(hwnd),close_button,0)
                    if not buttons:
                        if operation=="ok":
                            user.PostMessageW(wintypes.HWND(hwnd),0x0010,0,0)
                        else:
                            return True
                    else:
                        user.PostMessageW(wintypes.HWND(buttons[0]),0x00f5,0,0)
                else:
                    user.PostMessageW(wintypes.HWND(hwnd),0x0010,0,0)
                events[step] = row
        return True

    user.EnumWindows(visit, 0)
    if step.startswith(("screenset_updateLastFocus ", "windows-audit-sdk-screenset-state ",
                        "windows-audit-published-screenset ", "windows-audit-published-screenset-legacy ",
                        "windows-audit-exact-legacy-screenset ")) and not any(
        re.fullmatch(r"save windows screenset #1", row["title"], re.I) for row in windows
    ):
        events.pop(step, None)
    cursor = wintypes.POINT()
    user.GetCursorPos(ctypes.byref(cursor))
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps({"windows":windows,"cursor":[cursor.x,cursor.y],"events":events,
                                     "windowColor":user.GetSysColor(5),"midiEditorVisible":editor_visible}))
    try:
        temporary.replace(path)
    except PermissionError:
        # WebView may hold the prior snapshot open on Windows.
        pass


def replace_fixture_wave(app, step):
    request = app/"sdk-wave-replace.txt"
    response = app/"sdk-wave-replaced.txt"
    try:
        name = request.read_text().strip()
        completed = response.read_text().splitlines()[0:1] if response.is_file() else []
    except (FileNotFoundError, PermissionError):
        return
    allowed = {
        case+" "+mode:f"wave-{case}-{mode}.wav"
        for case in ("ClearPeakCache","ClearPeakCache-atomic","MarkTrackItemsDirty") for mode in ("call","run")
    }
    if allowed.get(step) != name:
        return
    if completed == [name]:
        return
    file = app/name
    try:
        stamp = file.stat()
        pcm = file.read_bytes()
        if pcm[:4]!=b"RIFF" or pcm[36:40]!=b"data" or int.from_bytes(pcm[40:44],"little")!=48000:
            raise ValueError("Unexpected synthetic PCM fixture layout")
        updated = b"\x00\x10"*24000
        if step.startswith("ClearPeakCache-atomic ") or (sys.platform!="win32" and step.startswith("ClearPeakCache ")):
            pending = file.with_suffix(".replacement")
            pending.write_bytes(pcm[:44]+updated+pcm[48044:])
            os.utime(pending,ns=(stamp.st_atime_ns,stamp.st_mtime_ns))
            pending.replace(file)
        else:
            with file.open("r+b") as wave_file:
                wave_file.seek(44)
                wave_file.write(updated)
            os.utime(file,ns=(stamp.st_atime_ns,stamp.st_mtime_ns))
        response.write_text(f"{name}\nchanged\n")
    except (OSError,ValueError) as error:
        response.write_text(f"{name}\n{type(error).__name__}: {error}\n")


def replace_fixture_peak(app, step):
    case, _, mode = step.partition(" ")
    if case != "ClearPeakCache-peak-reader" or mode not in {"call","run"}:
        return
    request = app / "sdk-peak-swap.txt"
    reply = app / "sdk-peak-swap-result.txt"
    try:
        if request.read_text().strip() != mode:
            return
        if reply.is_file() and reply.read_text().splitlines()[:1] == [mode]:
            return
    except (FileNotFoundError, PermissionError):
        return
    cache = app / "peaks" / f"peak-oracle-{mode}.wav.reapeaks"
    replacement = app / f"peak-oracle-{mode}.replacement"
    try:
        stamp = cache.stat()
        if replacement.read_bytes() == cache.read_bytes():
            raise ValueError("Both generated .reapeaks files have the same bytes")
        os.utime(replacement, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        replacement.replace(cache)
        reply.write_text(f"{mode}\nreplaced\n")
    except (OSError, ValueError) as error:
        reply.write_text(f"{mode}\n{type(error).__name__}: {error}\n")


def observe_swell(app, step, events, prompts, file_panel=None):
    snapshot = app / "sdk-swell-ui.json"
    try:
        state = json.loads(snapshot.read_bytes().decode("utf-8", errors="replace"))
    except FileNotFoundError:
        return
    name = step.split(" ", 1)[0]
    paired = name in ("windows-audit-params-CalcMediaSrcLoudness", "windows-audit-params-CrossfadeEditor_OnCommand",
                      "windows-audit-params-DoActionShortcutDialog", "windows-audit-params-EditTempoTimeSigMarker",
                      "windows-audit-params-GR_SelectColor", "windows-audit-params-PitchShiftSubModeMenu",
                      "windows-audit-params-ShowPopupMenu", "windows-audit-params-ShowActionList",
                      "windows-audit-params-ViewPrefs")
    if paired:
        name = name.removeprefix("windows-audit-params-")
    dialogs = [row for row in state["windows"] if row["class"] != "REAPERwnd"]

    def press(row, command, value=None):
        action = app / "sdk-swell-action.txt"
        pending = action.with_suffix(".tmp")
        request = f"{row['token']} {command} {time.monotonic_ns()}\n"
        pending.write_text(request if value is None else request + value + "\n", encoding="utf-8")
        pending.replace(action)

    if name in DISK_ERROR_CASES and step+":writeError" not in events:
        warning = next((row for row in dialogs if re.search(
            r"disk.*(?:full|write error)|error writing", " ".join([row["title"], *row["texts"]]), re.I)), None)
        if warning:
            events[step+":writeError"] = {"title":warning["title"], "texts":[
                text for text in warning["texts"] if text and not text.startswith("<NSImage")]}
            press(warning,1)
    if prompts and dialogs:
        title, body, command, *values = prompts[0]
        current = next((row for row in dialogs if (row["title"] == title or title in row["texts"]) and
                        (body is None or body in [s.replace("\r\n","\n") for s in row["texts"]])), None)
        if current and events.get("lastPrompt") != (current["token"], title, body):
            confirmed = True
            if file_panel and name == "midi-source-save-as-callbacks" and title == "Save Project":
                helper, pid = file_panel
                try:
                    result = subprocess.run([str(helper), str(pid), str(app)], capture_output=True, timeout=2)
                    confirmed = result.returncode == 0
                except subprocess.TimeoutExpired:
                    confirmed = False
            elif file_panel and name.startswith("modal-file-select-"):
                helper, pid = file_panel
                action, names = {
                    "save": ("Save", ["select-new.txt"]), "open": ("Open", ["select-a.txt"]),
                    "multiple": ("Open", ["select-a.txt", "select-b.txt"]),
                    "directory": ("Open", ["select-folder"]), "legacy": ("Open", ["select-legacy.txt"]),
                }[name.removeprefix("modal-file-select-")]
                try:
                    reply = subprocess.run([str(helper), str(pid), title, action, *names],
                                           capture_output=True, text=True, timeout=1.5)
                    confirmed = reply.returncode == 0
                    if not confirmed:
                        (app/"sdk-file-panel-error.txt").write_text(reply.stdout.strip() or str(reply.returncode))
                except subprocess.TimeoutExpired:
                    confirmed = False
            else:
                press(current, command, values[0] if values else None)
            if confirmed:
                events["lastPrompt"] = (current["token"], title, body)
                prompts.pop(0)
        elif not current:
            events.pop("lastPrompt", None)
    if name in RENDER_STATISTICS_CASES and not events.get("renderPreference"):
        preference = next((row for row in dialogs if
            (row["title"]=="REAPER Error" or "REAPER Error" in row["texts"]) and any(
            s.startswith("Render statistics are not available because the preference") for s in row["texts"])), None)
        if preference:
            press(preference, 6)
            events["renderPreference"] = True
    if name in OSC_LEARN_CASES and step not in events:
        shortcut = next((row for row in dialogs if row["title"]=="Keyboard/MIDI/OSC Input" and
                         any("/reaweb-sdk/test-action" in text for text in row["texts"])),None)
        if shortcut:
            press(shortcut,1)
            events[step] = shortcut
    if name=="windows-audit-sdk-script-context":
        for dialog in dialogs:
            lines = [text for text in dialog["texts"] if "SDK audit " in text and "script diagnostic" in text]
            if lines:
                messages = events.setdefault(step+":diagnostics", [])
                messages.extend(text for text in lines if text not in messages)
                press(dialog, 1)
    if name in MODAL_TESTS or (paired and name == "ShowActionList"):
        pattern, operation = MODAL_TESTS.get(name, (r"^actions\b", "close"))
        menu_labels = {"PitchShiftSubModeMenu":"Default settings","ShowPopupMenu":"Pin tracks to top of arrange view"}
        dialog = next((row for row in dialogs if
                       (operation=="menu" and (row["class"]=="__SWELL_MENU" or
                            not row["title"] and menu_labels[name] in row["texts"])) or
                        (name=="APITest" and (row["title"]=="API test" or "API test" in row["texts"]) and
                            "Hello, world!" in row["texts"]) or
                        (name!="APITest" and operation!="menu" and re.search(pattern,row["title"],re.I))), None)
        if paired and not dialog and step in events:
            events[step]["closed"] = True
        # SWELL can reuse the same window token for successive saves in one probe.
        save_request = None
        if dialog and operation == "save-screenset" and name.startswith("windows-audit-published-screenset"):
            try:
                save_request = (app / "sdk-window-events.txt").read_text(encoding="utf-8").partition("\n")[0]
            except FileNotFoundError:
                return
        if dialog and (events.get(step,{}).get("token") != dialog["token"] or
                       save_request and save_request != events.get(step,{}).get("save_request") or
                       paired and events.get(step,{}).get("closed")):
            if name=="custom-menu-named-section":
                mode=step.split()[1]
                choices=dialog.get("menuChoices",[])
                ready=all(any(label in choice for choice in choices) for label in
                          (f"SDK Bridge Named {mode}",f"SDK C++ Named {mode}"))
                if not ready and time.monotonic()-events.setdefault("wait:"+step,time.monotonic())<1.5:
                    return
            command = {"ok":1,"close":0,"save":1,"save-screenset":1,"menu":27}[operation]
            if name in ("DoActionShortcutDialog","EditTempoTimeSigMarker","GR_SelectColor","ViewPrefs"):
                command = 2
            press(dialog,command)
            serial = events.get(step, {}).get("serial", 0) + 1
            events[step] = dict(dialog)
            if save_request:
                events[step]["save_request"] = save_request
            if paired:
                events[step]["serial"] = serial
            if name=="APITest" and not dialog["title"]:
                events[step]["title"]="API test"
            if operation=="menu" and not dialog["class"]:
                events[step]["class"]="Cocoa menu"
    state["events"] = {key:value for key,value in events.items() if key!="lastPrompt"}
    pending = app / "sdk-ui.tmp"
    pending.write_text(json.dumps(state))
    pending.replace(app / "sdk-ui.json")


def observe_midi_output(app, step):
    import ctypes
    from ctypes import wintypes

    if step.split(" ",1)[0] not in ("midi_init","midi_reinit"):
        return
    request = app/"sdk-midi-query.txt"
    response = app/"sdk-midi-reply.txt"
    if not request.is_file():
        return
    token = request.read_text().strip()
    if token not in (step+" before",step+" after"):
        return
    if response.is_file() and response.read_text().splitlines()[0:1]==[token]:
        return

    class OutputCaps(ctypes.Structure):
        _fields_ = [("mid",wintypes.WORD),("pid",wintypes.WORD),("version",wintypes.DWORD),
                    ("name",wintypes.WCHAR*32),("technology",wintypes.WORD),("voices",wintypes.WORD),
                    ("notes",wintypes.WORD),("channels",wintypes.WORD),("support",wintypes.DWORD)]

    midi = ctypes.windll.winmm
    caps = OutputCaps()
    if midi.midiOutGetDevCapsW(0,ctypes.byref(caps),ctypes.sizeof(caps)) or caps.name!="Microsoft GS Wavetable Synth":
        response.write_text(token+"\nsynth-unavailable\n")
        return
    handle = ctypes.c_void_p()
    status = midi.midiOutOpen(ctypes.byref(handle),0,0,0,0)
    if status==0:
        midi.midiOutClose(handle)
    response.write_text(f"{token}\n{status}\n")


LAUNCH = r"""
local function save(name, text)
  local f=assert(io.open(root.."/"..name,"w"))
  f:write(text)
  f:close()
end
local function launch()
  save("App/sdk-host.txt",reaper.GetAppVersion())
  local function openSdkEntry()
    local entry=root.."/App/index.html"
    assert(reaper.ReaWeb_GrantNative(entry,nativeAccess),reaper.ReaWeb_GetLastError())
    local windowId=reaper.ReaWeb_Open(entry)
    assert(windowId>0,reaper.ReaWeb_GetLastError())
    save("App/sdk-window-id.txt",tostring(windowId))
  end
  local function startPreviewMonitor()
    reaper.gmem_attach("ReaWebSDKPreviewMidi")
    local nextRead,envelopeSaved,waveSaved=0,false,{}
    local function watchPreview()
      local now=reaper.time_precise()
      if now>=nextRead then
        nextRead=now+.035
        local rows={reaper.gmem_read(1),reaper.gmem_read(2)}
        for i=0,math.min(reaper.gmem_read(0),probeCcBoundary and 1024 or 128)-1 do
          for j=0,3 do rows[#rows+1]=reaper.gmem_read(8+i*4+j) end
        end
        save("App/sdk-midi-preview.txt",table.concat(rows," "))
        save("App/sdk-midi-preview-audio.txt",string.format("%.0f",reaper.gmem_read(3)))
        if probeSliceClock then
          save("App/sdk-slice-audio.txt",string.format("%.0f %.0f",reaper.gmem_read(4),reaper.gmem_read(5)))
          local pulses={}
          for i=0,math.min(reaper.gmem_read(6),512)-1 do pulses[#pulses+1]=reaper.gmem_read(1024+i) end
          save("App/sdk-slice-pulses.txt",table.concat(pulses," "))
          if probeSliceEnvelope and not envelopeSaved and reaper.file_exists(root.."/App/sdk-slice-envelope-request.txt") then
            local bins={}
            for i=0,math.min(reaper.gmem_read(7),18000)-1 do bins[#bins+1]=reaper.gmem_read(8000+i) end
            save("App/sdk-slice-envelope.txt",table.concat(bins," "))
            envelopeSaved=true
          end
          if probeSliceWave then
            local r=io.open(root.."/App/sdk-slice-wave-request.txt","r")
            if r then
              local slot,first,mark=r:read("*n","*n","*n")
              r:close()
              local anchor,position=nil,nil
              if slot and first and mark and not waveSaved[slot] then
                local count=math.floor(reaper.gmem_read(570000))
                local previous=nil
                for block=math.max(0,count-2048),count-1 do
                  local index=570001+(block%2048)*2
                  local frame,now=reaper.gmem_read(index),reaper.gmem_read(index+1)
                  if frame>=first then
                    if previous and previous<mark and now>=mark then
                      anchor,position=frame,now
                      break
                    end
                    previous=now
                  end
                end
                first=anchor and anchor-4096 or nil
              end
              local n=reaper.gmem_read(5)
              if slot and first and first>=0 and not waveSaved[slot] and n>=first+8192 and n-first<524288 then
                local samples={}
                for i=0,8191 do samples[#samples+1]=math.floor(reaper.gmem_read(40000+(first+i)%524288)) end
                save("App/sdk-slice-wave-"..slot..".txt",table.concat(samples," "))
                if anchor then
                  save("App/sdk-slice-wave-"..slot.."-anchor.txt",string.format("%.0f %.12f",anchor,position))
                end
                waveSaved[slot]=true
              end
            end
          end
        end
      end
      reaper.defer(watchPreview)
    end
    reaper.defer(watchPreview)
  end
  if reopenMidiSource then
    reaper.Main_openProject("noprompt:"..root.."/App/sdk-mutations.rpp")
    if probePreviewMidi then startPreviewMonitor() end
    openSdkEntry()
    return
  end
  if discoverMidi then
    reaper.Audio_Init()
    local result={}
    for _,direction in ipairs({"Input","Output"}) do
      local count=reaper["GetNumMIDI"..direction.."s"]()
      result[#result+1]=direction.." count "..count
      for index=0,count-1 do
        local ok,name=reaper["GetMIDI"..direction.."Name"](index,"")
        if ok and name=="ReaWeb SDK Loopback" then result[#result+1]=direction.." "..index end
        if discoverJack and name~="" and name:sub(1,3)~="N/A" then
          result[#result+1]=direction.." slot "..index.." "..tostring(ok).." "..name
        end
      end
    end
    local open,device=reaper.GetAudioDeviceInfo("MODE","")
    result[#result+1]="Driver "..(open and device or "closed")
    save("App/sdk-midi-discovery.txt",table.concat(result,"\n").."\n")
    return
  end
  reaper.GetSetProjectInfo_String(0,"RECORD_PATH",root.."/App",true)
  for i=0,2 do
    reaper.InsertTrackAtIndex(i,false)
    reaper.GetSetMediaTrackInfo_String(reaper.GetTrack(0,i),"P_NAME",({"Source","Target","Reference"})[i+1],true)
  end
  local first=reaper.GetTrack(0,0)
  local second=reaper.GetTrack(0,1)
  local midi=reaper.CreateNewMIDIItemInProj(first,0,4,false)
  if dirtyCacheCase then reaper.CreateNewMIDIItemInProj(second,0,4,false) end
  local take=reaper.GetActiveTake(midi)
  reaper.GetSetMediaItemTakeInfo_String(take,"P_NAME","GUID and MIDI fixture",true)
  reaper.SetMediaItemSelected(midi,true)
  reaper.SetOnlyTrackSelected(first)
  assert(reaper.TrackFX_AddByName(first,"SDKFocus/tone.jsfx",false,-1)>=0)
  if seedTCP then
    local ok,chunk=reaper.GetTrackStateChunk(first,"",false)
    local shown,n=chunk:gsub("\nWAK ","\nPARM_TCP 0\nWAK ",1)
    assert(ok and n==1 and reaper.SetTrackStateChunk(first,shown,false))
  end
  if hideMixerTrack then
    assert(reaper.SetMediaTrackInfo_Value(second,"B_SHOWINMIXER",0))
    reaper.TrackList_AdjustWindows(false)
  end
  assert(reaper.TakeFX_AddByName(take,"SDKFocus/tone.jsfx",-1)>=0)
  if seedParents then
    assert(reaper.TrackFX_AddByName(first,"SDKFocus/params.jsfx",false,-1)==1)
    assert(reaper.TakeFX_AddByName(take,"SDKFocus/params.jsfx",-1)==1)
    reaper.Main_OnCommand(40406,0)
    reaper.Main_OnCommand(40693,0)
    for fx=0,1 do
      assert(reaper.GetFXEnvelope(first,fx,fx,true))
      assert(reaper.TakeFX_GetEnvelope(take,fx,fx,true))
    end
  end
  assert(reaper.CreateTrackSend(first,second)==0)
  if fileStopFixture then
    reaper.SetMediaItemSelected(midi,false)
    assert(reaper.CreateTrackSend(reaper.GetTrack(0,2),second)==0)
  end
  if pointerPropertyFixture then
    assert(reaper.GetFXEnvelope(first,0,0,true))
    assert(reaper.SetMediaTrackInfo_Value(first,"I_FOLDERDEPTH",1))
    assert(reaper.SetMediaTrackInfo_Value(second,"I_FOLDERDEPTH",-1))
  end
  if probeRunFx then
    reaper.gmem_attach("ReaWebSDKFxAcceptance")
    reaper.gmem_write(0,0)
    assert(reaper.TrackFX_AddByName(reaper.GetTrack(0,2),"SDKFocus/idle_counter.jsfx",false,-1)>=0)
    local nextRead=0
    local function watchFx()
      local now=reaper.time_precise()
      if now>=nextRead then
        nextRead=now+.08
        save("App/sdk-fx-heartbeat.txt",string.format("%d %.6f",reaper.gmem_read(0),now))
      end
      reaper.defer(watchFx)
    end
    reaper.defer(watchFx)
  end
  if probePreviewMidi then
    assert(reaper.TrackFX_AddByName(second,"SDKFocus/midi_preview.jsfx",false,-1)>=0)
    startPreviewMonitor()
  end
  if probeAsioStereoTrack then
    assert(reaper.TrackFX_AddByName(probePairedRex and reaper.GetMasterTrack(0) or second,"SDKFocus/asio_stereo.jsfx",false,-1)>=0)
    reaper.gmem_attach("ReaWebSDKAsioStereo")
    local nextRead=0
    local signedSaved={}
    local function watchStereo()
      local now=reaper.time_precise()
      if nextRead<=now then
        nextRead=now+.06
        local latest=math.floor(reaper.gmem_read(0))
        local rows={}
        for i=math.max(0,latest-256),latest-1 do
          local base=1+(i%256)*7
          rows[#rows+1]=string.format("%.9f %d %d %.9f %.9f %.9f",reaper.gmem_read(base),i,
              reaper.gmem_read(base+1),reaper.gmem_read(base+2),reaper.gmem_read(base+3),reaper.gmem_read(base+4))
        end
        save("App/sdk-asio-track-audio.txt",table.concat(rows,"\n"))
        if probeAsioSigned then
          local req=io.open(root.."/App/sdk-asio-signed-request.txt","r")
          if req then
            local slot,minimum,marker,aperture=req:read("*n","*n","*n","*n")
            req:close()
            if slot and minimum and marker and not signedSaved[slot] then
              aperture=math.max(1536,math.min(24576,math.floor(aperture or 1536)))
              local before=nil
              for i=math.max(minimum+1,latest-256),latest-1 do
                local base=1+(i%256)*7
                local position=reaper.gmem_read(base)
                if before and before<marker and position>=marker then
                  local anchor=math.floor(reaper.gmem_read(base+5))
                  local frames=math.floor(reaper.gmem_read(1800))
                  if frames>=anchor+aperture and anchor>=aperture and frames-anchor<65536-aperture then
                    local wav={string.format("%d %.9f",anchor,position)}
                    for j=anchor-aperture,anchor+aperture-1 do
                      local offset=4096+(j%65536)*2
                      wav[#wav+1]=string.format("%d %d",reaper.gmem_read(offset),reaper.gmem_read(offset+1))
                    end
                    save("App/sdk-asio-signed-"..slot..".txt",table.concat(wav,"\n"))
                    signedSaved[slot]=true
                  end
                  break
                end
                before=position
              end
            end
          end
        end
      end
      reaper.defer(watchStereo)
    end
    reaper.defer(watchStereo)
  end
  reaper.AddProjectMarker2(0,false,3,0,"SDK fixture marker",37,0)
  reaper.AddProjectMarker2(0,true,5,7,"SDK fixture region",38,0)
  if seedModes then
    reaper.AddProjectMarker2(0,false,9,0,"Second marker",13,0)
    reaper.AddProjectMarker2(0,true,10,12,"Second region",14,0)
    assert(reaper.SetTempoTimeSigMarker(0,-1,0,-1,-1,120,4,4,false))
    if seedTimeMap then
      assert(reaper.SetTempoTimeSigMarker(0,-1,2,-1,-1,90,7,8,true))
    else
      assert(reaper.SetTempoTimeSigMarker(0,-1,2,-1,-1,90,3,4,true))
    end
    assert(reaper.SetTempoTimeSigMarker(0,-1,6,-1,-1,150,0,0,false))
    for i=0,3 do
      assert(reaper.MIDI_InsertNote(take,i%2==0,i==2,240*i,240*i+90,i*5,i==0 and 0 or 124+i,i==0 and 1 or 127,false))
    end
    for i=0,6 do
      assert(reaper.MIDI_InsertCC(take,i%2==1,i==3,120*i+20,176,15,11,i==0 and 0 or 127-i))
      if i<6 then assert(reaper.MIDI_SetCCShape(take,i,i,i==5 and -.375 or 0,false)) end
    end
    for i,msg in ipairs({160,192,208,224}) do
      assert(reaper.MIDI_InsertCC(take,true,false,800+10*i,msg,0,64,94))
    end
    for i,kind in ipairs({1,5,-1}) do
      assert(reaper.MIDI_InsertTextSysexEvt(take,i~=2,i==2,100*i,kind,i==3 and string.char(125,1,2) or "Text"))
    end
    reaper.MIDI_Sort(take)
    local wave=reaper.AddMediaItemToTrack(second)
    local audio=reaper.AddTakeToMediaItem(wave)
    local source=assert(reaper.PCM_Source_CreateFromFile(root.."/App/source.wav"))
    assert(reaper.SetMediaItemTake_Source(audio,source))
    reaper.SetMediaItemLength(wave,.5,false)
    reaper.AddMediaItemToTrack(reaper.GetTrack(0,2))
    reaper.SetOnlyTrackSelected(first)
  end
  if seedReads then
    assert(reaper.SetTempoTimeSigMarker(0,-1,0,-1,-1,120,4,4,false))
    assert(reaper.SetTempoTimeSigMarker(0,-1,4,-1,-1,90,3,4,true))
    assert(reaper.SetTempoTimeSigMarker(0,-1,8,-1,-1,150,0,0,false))
    reaper.SetEditCurPos(2.125,false,false)
    reaper.Main_OnCommand(40406,0)
    local env=assert(reaper.GetFXEnvelope(first,0,0,true))
    assert(reaper.TakeFX_GetEnvelope(take,0,0,true))
    for shape=0,5 do
      assert(reaper.InsertEnvelopePoint(env,shape+1,(shape+1)/8,shape,shape==5 and -.375 or 0,shape%2==1,false))
    end
    assert(reaper.InsertEnvelopePoint(env,7,.25,0,0,false,false))
    assert(reaper.SetEnvelopePoint(env,6,6,.75,5,-.375,true,false))
    local ai=reaper.InsertAutomationItem(env,-1,8,2)
    assert(ai==0)
    reaper.GetSetAutomationItemInfo(env,ai,"D_LOOPSRC",1,true)
    for _,time in ipairs({8.25,9.5}) do
      assert(reaper.InsertEnvelopePointEx(env,ai,time,.42,0,0,true,false))
    end
    reaper.GetSetAutomationItemInfo(env,ai,"D_LENGTH",4,true)
    local wave=reaper.AddMediaItemToTrack(second)
    local audio=reaper.AddTakeToMediaItem(wave)
    local source=assert(reaper.PCM_Source_CreateFromFile(root.."/App/source.wav"))
    assert(reaper.SetMediaItemTake_Source(audio,source))
    reaper.SetMediaItemLength(wave,.5,false)
    reaper.GetSetMediaItemTakeInfo_String(audio,"P_NAME","Audio Ω",true)
    reaper.AddMediaItemToTrack(reaper.GetTrack(0,2))
    if seedRouting then
      local ok,chunk=reaper.GetTrackStateChunk(second,"",false)
      local edited,n=chunk:gsub("(\nAUXRECV [^\r\n]+\n)","%1<AUXVOLENV\nACT 1 -1\nVIS 1 1 1\nARM 0\nPT 0 1 0\n>\n",1)
      assert(ok and n==1 and reaper.SetTrackStateChunk(second,edited,false))
      assert(reaper.CreateTrackSend(first,nil)>=0)
      reaper.SetTrackSendInfo_Value(first,0,0,"D_VOL",.375)
      reaper.SetTrackSendInfo_Value(first,0,0,"D_PAN",-.25)
      reaper.SetTrackSendInfo_Value(first,1,0,"D_VOL",.625)
      reaper.SetTrackSendInfo_Value(first,1,0,"D_PAN",.125)
      reaper.SetTrackSendInfo_Value(first,1,0,"B_MUTE",1)
    end
    reaper.SetOnlyTrackSelected(first)
    reaper.TrackList_AdjustWindows(false)
  end
  local toggleScript=root.."/App/sdk-toggle.lua"
  save("App/sdk-toggle.lua", "return true\n")
  save("App/sdk-toggle-id.txt", tostring(assert(reaper.AddRemoveReaScript(true,0,toggleScript,true))))
  if seedTheme then assert(reaper.OpenColorThemeFile(root.."/App/sdk-default.ReaperThemeZip")) end
  if probeHash then
    local item=reaper.AddMediaItemToTrack(second)
    local take=reaper.AddTakeToMediaItem(item)
    local source=assert(reaper.PCM_Source_CreateFromFile(root.."/App/source.wav"))
    assert(reaper.SetMediaItemTake_Source(take,source))
    reaper.SetMediaItemLength(item,.5,false)
    local accessor=assert(reaper.CreateTakeAudioAccessor(take))
    local pcm=reaper.new_array(16)
    local samples=reaper.GetAudioAccessorSamples(accessor,48000,1,.125,16,pcm)
    local hash=reaper.GetAudioAccessorHash(accessor,"")
    save("App/hash-oracle.json",('{"samples":%d,"hashBytes":%d}'):format(samples,#(hash or "")))
    reaper.DestroyAudioAccessor(accessor)
    reaper.DeleteTrackMediaItem(second,item)
  end
  if renderFixture then
    assert(reaper.TrackFX_AddByName(first,"SDKFocus/render-probe.jsfx",false,-1)>=0)
    local lastMode
    local function render()
      local f=io.open(root.."/App/sdk-render-request.txt","r")
      local mode=f and f:read("*a")
      if f then f:close() end
      if (mode=="call" or mode=="run") and mode~=lastMode then
        lastMode=mode
        local function set(key, value) reaper.GetSetProjectInfo(0,key,value,true) end
        local function text(key, value) reaper.GetSetProjectInfo_String(0,key,value,true) end
        set("RENDER_SETTINGS", 0)
        set("RENDER_BOUNDSFLAG", 0)
        set("RENDER_STARTPOS", 0)
        set("RENDER_ENDPOS", 4)
        set("RENDER_CHANNELS", 2)
        set("RENDER_ADDTOPROJ", 0)
        text("RENDER_FILE",root.."/App")
        text("RENDER_PATTERN","render-"..mode)
        text("RENDER_FORMAT","ZXZhdw==")
        reaper.Main_OnCommand(42230,0)
        save("App/sdk-render-done.txt", mode)
      end
      reaper.defer(render)
    end
    reaper.defer(render)
  end
  if probeConfig then
    local function heartbeat() reaper.defer(heartbeat) end
    reaper.defer(heartbeat)
  end
  local function open()
    if pointCases then
      for y=24,1600,11 do
        for x=32,3000,29 do
          if reaper.GetItemFromPoint(x,y,true)==midi then
            save("App/sdk-arrange-point.txt",x.." "..y)
            break
          end
        end
        if reaper.file_exists(root.."/App/sdk-arrange-point.txt") then break end
      end
    end
    openSdkEntry()
  end
  if subprojectSource then
    local child=root.."/App/sdk-299-child.rpp"
    local tracks=reaper.CountTracks(0)
    reaper.Main_SaveProjectEx(0,child,0)
    reaper.defer(function()
      local parent=reaper.EnumProjects(-1,"")
      local inserted=reaper.InsertMedia(child,0)
      save("App/sdk-subproject-insert.txt",("%d %d"):format(inserted,tracks))
      if inserted>0 then
        for i=0,reaper.CountMediaItems(parent)-1 do
          local item=reaper.GetMediaItem(parent,i)
          local take=reaper.GetActiveTake(item)
          local source=take and reaper.GetMediaItemTake_Source(take)
          if source and reaper.GetMediaSourceType(source,"")=="RPP_PROJECT" then
            reaper.SelectAllMediaItems(parent,false)
            reaper.SetMediaItemSelected(item,true)
            reaper.Main_OnCommand(40109,0)
            break
          end
        end
      end
      reaper.defer(function()
        local active,path=reaper.EnumProjects(-1,"")
        save("App/sdk-subproject-open.txt",path)
        if active~=parent then reaper.SelectProjectInstance(parent) end
        local index=0
        while reaper.EnumProjects(index,"") and reaper.EnumProjects(index,"")~=parent do index=index+1 end
        save("App/sdk-subproject-parent.txt",tostring(index))
        reaper.defer(open)
      end)
    end)
    return
  end
  if seedMasterRate then
    local path=root.."/App/master-rate.rpp"
    reaper.Main_SaveProjectEx(0,path,8)
    local file=assert(io.open(path,"rb"))
    local text=file:read("*a"):gsub("\r\n","\n")
    file:close()
    local edited,count=text:gsub("(\n  <MASTERPLAYSPEEDENV\n.-)\n  >",function(block)
      return block:gsub("ACT 0 ","ACT 1 "):gsub("VIS 0 ","VIS 1 ")..
        "\n    PT 0 1 1\n    PT 1 0.625 1\n    PT 3 1.75 1\n  >"
    end,1)
    assert(count==1,"master rate envelope")
    save("App/sdk-rate.rpp",edited)
    reaper.Main_openProject("noprompt:"..root.."/App/sdk-rate.rpp")
    reaper.SetTrackAutomationMode(reaper.GetMasterTrack(0),1)
    reaper.Main_SaveProjectEx(0,root.."/App/actual-rate.rpp",8)
  end
  if midiEditorLifetime or countTabs then
    reaper.defer(function()
      local original=reaper.EnumProjects(-1,"")
      reaper.Main_OnCommand(40859,0)
      assert(reaper.EnumProjects(-1,"")~=original,"new project tab for SDK comparison")
      reaper.SelectProjectInstance(original)
      reaper.defer(open)
    end)
    return
  end
  if previewProjectBinding then
    reaper.defer(function()
      local original=reaper.EnumProjects(-1,"")
      if not probeChaseLifecycle then
        assert(reaper.SetTempoTimeSigMarker(original,-1,0,-1,-1,120,4,4,false))
        assert(reaper.SetTempoTimeSigMarker(original,-1,1.5,-1,-1,60,0,0,false))
      end
      reaper.Main_OnCommand(40859,0)
      local other=reaper.EnumProjects(-1,"")
      assert(other~=original,"new project tab for tempo binding")
      assert(reaper.SetTempoTimeSigMarker(other,-1,0,-1,-1,90,4,4,false))
      assert(reaper.SetTempoTimeSigMarker(other,-1,1.25,-1,-1,150,0,0,false))
      for i=0,1 do reaper.InsertTrackAtIndex(i,false) end
      if not probeSliceClock and not probeChaseLifecycle then
        assert(reaper.TrackFX_AddByName(reaper.GetTrack(other,1),"SDKFocus/midi_preview.jsfx",false,-1)>=0)
      end
      reaper.SelectProjectInstance(original)
      reaper.defer(open)
    end)
    return
  end
  if validateProjectTabs then
    reaper.defer(function()
      local original=reaper.EnumProjects(-1,"")
      reaper.Main_OnCommand(40859,0)
      assert(reaper.EnumProjects(-1,"")~=original,"new project tab for pointer validation")
      reaper.InsertTrackAtIndex(0,false)
      if undoDocumentFixture then
        local background=reaper.EnumProjects(-1,"")
        reaper.SetMediaTrackInfo_Value(reaper.GetTrack(background,0),"D_VOL",0.5625)
        reaper.Undo_OnStateChangeEx2(background,"SDK background fixture",-1,-1)
      end
      reaper.SelectProjectInstance(original)
      if undoDocumentFixture then
        reaper.SetMediaTrackInfo_Value(reaper.GetTrack(original,0),"D_VOL",0.234375)
        reaper.Undo_OnStateChangeEx2(original,"SDK foreground fixture",-1,-1)
      end
      reaper.defer(open)
    end)
    return
  end
  if metronomeConfigFixture then
    local function prepareMetronome()
      local original=reaper.EnumProjects(-1,"")
      local app=root.."/App/"
      local baseline=app.."sdk-metronome-baseline.rpp"
      reaper.Main_SaveProjectEx(original,baseline,8)
      local file=assert(io.open(baseline,"rb"))
      local text=file:read("*a"):gsub("\r\n","\n")
      file:close()
      local first,last=text:find("\n[ \t]*<METRONOME[^\n]*\n.-\n[ \t]*>")
      assert(first,"saved project contains metronome settings")
      local block=text:sub(first,last)
      local variants={
        {"(\n[ \t]*BEATLEN[ \t]+)[^ \t\n]+","23"},
        {"(\n[ \t]*FREQ[ \t]+[^ \t\n]+[ \t]+[^ \t\n]+[ \t]+)[^ \t\n]+","3"},
        {"(\n[ \t]*VOL[ \t]+)[^ \t\n]+","0.5"},
        {"(\n[ \t]*VOL[ \t]+[^ \t\n]+[ \t]+)[^ \t\n]+","0.375"},
      }
      local function openCopy(path)
        local before=reaper.EnumProjects(-1,"")
        reaper.Main_OnCommand(40859,0)
        assert(reaper.EnumProjects(-1,"")~=before,"new metronome fixture tab")
        reaper.Main_openProject("noprompt:"..path)
        local project,opened=reaper.EnumProjects(-1,"")
        assert(project and opened and opened:gsub("\\","/"):lower()==path:lower(),"opened metronome fixture")
        return project
      end
      for index,setting in ipairs(variants) do
        local edited,count=block:gsub(setting[1],function(prefix) return prefix..setting[2] end)
        assert(count==1,"changed one metronome setting per project")
        local input=app.."sdk-metronome-"..index..".rpp"
        local saved=app.."sdk-metronome-"..index.."-saved.rpp"
        save("App/sdk-metronome-"..index..".rpp",text:sub(1,first-1)..edited..text:sub(last+1))
        reaper.Main_SaveProjectEx(openCopy(input),saved,0)
        openCopy(saved)
      end
      reaper.SelectProjectInstance(original)
      open()
    end
    reaper.defer(function()
      local ok,err=xpcall(prepareMetronome,debug.traceback)
      if not ok then save("App/sdk-error.txt",err) end
    end)
    return
  end
  if not projectTabs then
    if dirtyPointCase then
      reaper.GetSet_ArrangeView2(0,true,0,0,0,6)
      reaper.TrackList_AdjustWindows(false)
      reaper.UpdateArrange()
      reaper.defer(open)
    else
      open()
    end
    return
  end
  reaper.defer(function()
    local ok,err=xpcall(function()
      local original=reaper.EnumProjects(-1,"")
      reaper.Main_OnCommand(40859,0)
      local anchor=reaper.EnumProjects(-1,"")
      assert(anchor~=original,"new project tab")
      reaper.InsertTrackAtIndex(0,false)
      reaper.GetSetMediaTrackInfo_String(reaper.GetTrack(0,0),"P_NAME","SDK alternate tab",true)
      local lines={}
      for index=0,8 do
        local project=reaper.EnumProjects(index,"")
        if not project then break end
        local track=reaper.GetTrack(project,0)
        local found,name=false,""
        if track then found,name=reaper.GetTrackName(track,"") end
        if found then lines[#lines+1]=index.." "..(project==anchor and "active " or "other ")..name end
      end
      save("App/sdk-project-tabs.txt",table.concat(lines,"\n"))
      local function watch()
        if reaper.file_exists(root.."/App/sdk-active.json") and reaper.EnumProjects(-1,"")~=anchor then
          local found,name=reaper.GetTrackName(reaper.GetTrack(0,0),"")
          if found then save("App/sdk-project-switch.txt",name) end
        else
          reaper.defer(watch)
        end
      end
      open()
      reaper.defer(watch)
    end,debug.traceback)
    if not ok then save("error.txt",err) end
  end)
end
local ok,err=xpcall(launch,debug.traceback)
if not ok then save("error.txt",err) end
"""


def prepare(args):
    profile = Path(tempfile.mkdtemp(prefix="sdk-cases-", dir=args.work.resolve()))
    plugins = profile / "UserPlugins"
    plugins.mkdir()
    extension = Path(shutil.copy2(args.extension.resolve(), plugins))
    if args.surface:
        shutil.copy2(args.surface,plugins)
    if args.decoder_dll_dir:
        for library in args.decoder_dll_dir.glob("*.dll"):
            shutil.copy2(library, plugins)
    digest = hashlib.sha256(extension.read_bytes()).hexdigest()
    if args.save_runtime_control=="stock":
        extension.unlink()
    if sys.platform == "darwin":
        subprocess.run(["codesign", "--force", "--sign", "-", str(extension)], check=True)
        if args.surface:
            subprocess.run(["codesign", "--force", "--sign", "-", str(plugins/args.surface.name)], check=True)
    elif sys.platform.startswith("linux"):
        for dep in args.extension.resolve().parent.glob("reawebapi-*"):
            (plugins / dep.name).symlink_to(dep, target_is_directory=dep.is_dir())
    for name in ("reaper-license.rk", "reaper-install-rev.txt", "reaper-clap-win64.ini", "reaper-vstplugins64.ini"):
        source = args.seed / name
        if source.is_file():
            shutil.copy2(source, profile)

    ini = ("[reaper]\nloadlastproj=0\nnewprojdo=0\nshowlastproj=0\nsplash=0\nverchk=0\n"
           "errnowarn=5\nhasrecentlyopened=1\nvst_scan=0\n")
    if {"windows-audit-config-master-native", "windows-audit-config-master"}.intersection(args.case):
        ini += ("projmasternch=8\nprojmasterpanlaw=0.75\nprojmasterpanlawflags=2\n"
                "projmasterpanmode=5\nprojmastervuflags=34\n")
    if "windows-audit-params-InsertTrackAtIndex" in args.case:
        ini += "defenvs=1\n"
        (profile / "default.RfxChain").write_text('BYPASS 0 0 0\n<JS "SDKFocus/tone.jsfx" ""\n>\nWAK 0 0\n')
    if args.vst_fixture:
        vst = profile / 'VstFixture'
        vst.mkdir()
        if args.vst_fixture.is_dir():
            shutil.copytree(args.vst_fixture, vst / args.vst_fixture.name)
        else:
            shutil.copy2(args.vst_fixture, vst)
        vst_key = 'vstpath' if sys.platform.startswith('linux') else (
            'vstpath_arm64' if sys.platform == 'darwin' and os.uname().machine == 'arm64' else 'vstpath64')
        ini = ini.replace('vst_scan=0\n', f'vst_scan=1\n{vst_key}={vst}\n')
    if args.midi_chase_fx:
        fx_directory=profile/"ClapFixture"
        fx_directory.mkdir()
        if args.midi_chase_fx.is_dir():
            shutil.copytree(args.midi_chase_fx, fx_directory / args.midi_chase_fx.name)
        else:
            shutil.copy2(args.midi_chase_fx,fx_directory)
        (profile/"reaper-clap-win64.ini").unlink(missing_ok=True)
        ini += f"clap_path={fx_directory}\n"
    if "midi-source-save-callbacks" in args.case:
        ini += "autosaveint=1\nautosavemode=1\nsaveopts=4\n"
    cache_move_cases={"project-media-release-direct", "project-save-media-cache-release", "project-save-media-external-lock",
                      "project-save-media-formats", "project-save-media-section", "project-save-media-retry"}
    if ({"project-save-media-move"}|cache_move_cases).intersection(args.case):
        ini += "undomaxmem=0\n"
    osc_port=None
    if args.osc_pattern_fixture:
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as probe:
            probe.bind(("127.0.0.1",0))
            osc_port=probe.getsockname()[1]
        patterns=profile/"OSC"
        patterns.mkdir()
        (patterns/"SDKFixture.ReaperOSC").write_text("DEVICE_TRACK_COUNT 8\nTRACK_MUTE b/track/@/mute\n")
        ini += f'csurf_cnt=1\ncsurf_0=OSC "ReaWeb SDK OSC fixture" 1 {osc_port} "" 0 1024 0 "SDKFixture"\n'
    if args.lang_pack:
        packs=profile/"LangPack"
        packs.mkdir()
        shutil.copy2(args.lang_pack,packs/args.lang_pack.name)
        ini += f"langpack={args.lang_pack.name}\n"
    elif "windows-audit-evidence-localize-formats" in args.case:
        packs=profile/"LangPack"
        packs.mkdir()
        pack=packs/"SDK-Audit.ReaperLangPack"
        rows=["#NAME:SDK Audit","[reaweb_sdk_audit]"]
        for source,translated in (("SDK name %s","SDK localized %s"),("SDK number %d","SDK incompatible %s")):
            key=0xCBF29CE484222325
            for byte in source.encode("ascii")+b"\0":
                key=((key*0x100000001B3)&0xffffffffffffffff)^byte
            rows.append(f"{key:016X}={translated}")
        pack.write_text("\n".join(rows)+"\n",encoding="ascii")
        ini += f"langpack={pack.name}\n"
    probe_run_fx = any(name.removeprefix("windows-audit-params-") == "PluginWantsAlwaysRunFx" for name in args.case)
    probe_preview_midi = bool({"source-midi-preview-direct","source-midi-preview-bridge","windows-audit-native-tempo-midi-preview",
                               "source-midi-editor-audition","source-midi-editor-matched-audition",
                               "source-midi-editor-route","source-midi-tempo-follow","source-midi-tempo-context",
                               "source-midi-tempo-take-context","source-midi-audition-secondary",
                               "source-midi-audition-file","source-midi-tempo-file-context","source-midi-file-stop",
                               "source-midi-editor-insert-route","source-midi-editor-drag-route",
                               "source-midi-editor-drag-stock","source-midi-editor-show-direct",
                               "source-midi-watch-main","source-midi-watch-file",
                               "source-midi-submit-main","source-midi-submit-file",
                               "source-midi-editor-drag-native-trace","source-midi-editor-drag-render-trace","source-midi-editor-output-route",
                               "source-media-explorer-midi-clock",
                               "source-media-explorer-midi-late","source-slice-preview-clock","source-slice-clock-live","source-slice-audio-clock-epochs","source-slice-clap-transport-probe","source-slice-clap-bound-instances","source-slice-clap-lifecycle-seek","source-slice-tempo-marker-block","source-slice-position-confirmation-controls","source-slice-position-rate-controls","source-slice-tempo-marker-rate-seek","source-slice-tempo-marker-single-block","source-slice-tempo-marker-explicit-control","source-slice-tempo-marker-audio-compare","source-slice-tempo-marker-audio-envelope","source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave","source-slice-source-position-native","source-midi-show-owned-preview","source-midi-show-retained-preview","source-midi-show-completed-preview","source-midi-show-background-completion","source-midi-show-stop-completion-race","source-midi-show-concurrent-documents","source-midi-show-project-invalidation","source-midi-show-background-close","source-midi-show-retained-close",
                               "source-midi-cycle-retrigger-playback","source-midi-cycle-held-stock","source-midi-cycle-held-resize",
                               "source-midi-show-list-lifetime","source-midi-show-list-pair","source-midi-cc-boundary-reference",
                               "source-midi-curve-candidates","source-midi-paired-cc-reference","source-midi-cycle-decode-compare",
                               "source-midi-cycle-wrapped-off","source-midi-cycle-raw-wrapped","source-midi-raw-wrap-backseek",
                               "source-midi-sampled-cc-reference","source-midi-interpolate-14-reference",
                               "source-midi-interpolate-group-reference","source-midi-bezier-independent-fit","source-midi-bezier-multi-fit",
                               "source-midi-bezier-adaptive-fit","source-midi-bezier-adaptive-bridge",
                               "source-midi-bezier-multi-write","source-midi-bezier-overlap-write","source-midi-bezier-multi-segment",
                               "source-midi-bezier-14-reference","source-midi-bezier-14-reopened",
                               "source-midi-bezier-14-managed","source-midi-bezier-14-mixed",
                               "source-midi-bezier-14-adjusted","source-midi-bezier-14-adjacent",
                               "source-midi-bezier-14-priority","source-midi-bezier-14-budget","source-midi-bezier-14-seam",
                               "source-midi-bezier-14-multi-cycle","source-midi-bezier-14-late-window","source-midi-bezier-14-late-pairs","source-midi-bezier-14-regions","source-midi-bezier-14-sparse-cycles","source-midi-bezier-14-multi-window","source-midi-bezier-14-window-budget","source-midi-bezier-block-compaction","source-midi-bezier-earlier-compaction","source-midi-bezier-mixed-compaction","source-midi-bezier-explicit-tail","source-midi-bezier-fragmented","source-midi-bezier-fractional-compaction","source-midi-bezier-subframe-seam","source-midi-notes-subframe-seam","source-midi-retrigger-subframe","source-midi-retrigger-subframe-stop","source-midi-mixed-subframe","source-midi-mixed-subframe-two-channels","source-midi-retrigger-mixed-subframe","source-midi-retrigger-mixed-subframe-prepared","source-midi-mixed-subframe-prepared","source-midi-retrigger-cc-prepared-blocks","source-midi-retrigger-mixed-stop","source-midi-retrigger-overlap","source-midi-retrigger-overlap-reopened","source-midi-retrigger-overlap-stop-reference","source-midi-bezier-gap-compaction","source-midi-bezier-offgrid-compaction","source-midi-bezier-ordered-overlap-compaction","source-midi-bezier-fragmented-bounds","source-midi-bezier-unanchored-both","source-midi-bezier-unanchored-both-reopened","source-midi-bezier-window-join","source-midi-bezier-extended-budget","source-midi-bezier-upper-budget","source-midi-bezier-prepared-full","source-midi-prepare-window-capacity","source-midi-prepare-window-limit","source-midi-prepare-window-timing","source-midi-prepare-controller-resume","source-midi-prepare-trace-short","source-midi-prepare-trace-long","source-midi-prepare-trace-profile","source-midi-prepare-phase-profile","source-midi-prepare-decoder-reuse","source-midi-prepare-shared-reference","source-midi-prepare-shared-reference-invalid","source-midi-prepare-shared-prefix","source-midi-prepare-shared-prefix-partial","source-midi-bezier-prepared-late-tolerance","source-midi-bezier-seam-native","source-midi-bezier-seam-unanchored-control","source-midi-bezier-seam-anchored","source-midi-bezier-seam-reset","source-midi-bezier-seam-overlap",
                               "source-midi-managed-hold-reference","source-midi-managed-hold-bridge","source-slice-clock-reuse",
                               "source-midi-cc-seam-reference",
                               "source-midi-controlled-chase","source-midi-stock-chase","source-midi-clap-chase",
                               "source-midi-clap-release","source-midi-clap-drain","source-midi-clap-external-release",
                               "source-midi-clap-managed-release","source-midi-clap-managed-disconnect","source-midi-clap-managed-update",
                               "source-midi-clap-managed-reconnect","source-midi-clap-managed-endpoint","source-midi-clap-managed-endpoint-channels","source-midi-clap-managed-group","source-midi-clap-pinned-reconnect","source-midi-clap-reconnect-retire","source-midi-clap-reconnect-partial","source-midi-clap-late-stop-receipt","source-midi-clap-managed-batch-publication","source-midi-clap-managed-generation-replace","source-midi-clap-managed-topology","source-midi-clap-managed-topology-confirm","source-midi-clap-managed-topology-destination","source-midi-clap-managed-topology-direct","source-midi-clap-publication-race","source-midi-clap-container-release","source-midi-clap-container-move","source-midi-clap-cross-track","source-midi-clap-cross-track-handoff","source-midi-clap-cross-track-postcommit","source-midi-clap-cross-track-cancel","source-midi-clap-cross-track-contend","source-midi-clap-provider-voices","source-midi-clap-managed-topology-instance","source-midi-clap-provider-reused-voice","source-midi-clap-managed-controls","source-midi-clap-managed-confirm","source-midi-clap-managed-stop","source-midi-clap-managed-batch",
                               "source-slice-clock-project-handoff","source-slice-clock-source-handoff",
                               "source-slice-clock-delayed-handoff","source-slice-clock-recovery","source-slice-tempo-bridge",
                               "source-slice-tempo-managed","source-slice-tempo-loop","source-slice-tempo-schedule",
                               "source-slice-tempo-project-map","source-slice-tempo-project-failure","source-slice-tempo-live-map","source-slice-tempo-live-invalid",
            "source-slice-tempo-ramp-control","source-slice-tempo-ramp-map","source-slice-tempo-ramp-tolerance","source-slice-tempo-ramp-live","source-slice-tempo-long-seek","source-slice-tempo-explicit-long","source-slice-tempo-explicit-recovery","source-slice-tempo-map-recovery","source-slice-tempo-coalesce","source-slice-tempo-coalesce-close","source-slice-tempo-rolling-capacity","source-slice-tempo-wait-append","source-slice-tempo-forward-explicit","source-slice-tempo-explicit-rewind","source-slice-tempo-explicit-short-clock","source-slice-audio-clock-epochs","source-slice-clap-transport-probe","source-slice-clap-bound-instances","source-slice-clap-lifecycle-seek","source-slice-tempo-marker-block","source-slice-position-confirmation-controls","source-slice-position-rate-controls","source-slice-tempo-marker-rate-seek","source-slice-tempo-marker-single-block","source-slice-tempo-marker-explicit-control","source-slice-tempo-marker-audio-compare","source-slice-tempo-marker-audio-envelope","source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave","source-slice-source-position-native","source-midi-show-owned-preview","source-midi-show-retained-preview","source-midi-show-completed-preview","source-midi-show-background-completion","source-midi-show-stop-completion-race","source-midi-show-concurrent-documents","source-midi-show-project-invalidation","source-midi-show-background-close","source-midi-show-retained-close","source-slice-tempo-append","source-slice-tempo-native-density","source-slice-tempo-native-density-stock","source-slice-tempo-dense-loop-stress","source-slice-short-seek-repeat-position",
                               "source-slice-clock-seek","source-slice-clock-notify",
                               "source-midi-overlap-raw","source-midi-preview-paired","source-midi-preview-project-binding",
                               "source-midi-preview-native-clock","source-midi-preview-context-trace"}.intersection(args.case))
    if probe_run_fx:
        ini += "runallonstop=0\nrunafterstop=0\n"
    if probe_preview_midi:
        ini += "runallonstop=1\n"
    if any(case.startswith("source-midi-pool-literal-") for case in args.case):
        ini += "midiccenv=21\n"
    record_input = json.loads(args.midi_record_input.read_bytes()) if args.midi_record_input else None
    if "source-midi-calibrated-input-delay" in args.case:
        folder = profile / "Effects"
        folder.mkdir(exist_ok=True)
        (folder / "ReaWebSDKInputDelay").write_text(
            "desc:ReaWeb SDK Input Delay\n"
            "slider1:4800<0,4800,2400>Reported delay in samples\n"
            "@block\npdc_delay=slider1; pdc_bot_ch=0; pdc_top_ch=2; pdc_midi=1;\n"
        )
    if record_input:
        ini += f"midiins={1 << record_input['index']}\nmidiouts=0\n"
    elif args.midi_loopback:
        output_mask = 0 if args.midi_output_index is None or args.midi_enable_on_demand else 1<<args.midi_output_index
        if args.midi_destination_ready:
            output_mask |= 1<<json.loads(args.midi_destination_ready.read_bytes())["index"]
        ini += f"midiins=0\nmidiouts={output_mask}\n"
    elif sys.platform=="win32" and any(case in ("midi_init","midi_reinit") for case in args.case):
        ini += "midiins=0\nmidiouts=1\n"
    if sys.platform == "darwin":
        ini += "\n".join(line for line in (args.seed / "reaper.ini").read_text().splitlines() if line.startswith("coreaudio"))
    elif args.waveout_output is not None:
        ini += (f"[audioconfig]\nmode=0\nwaveout_srate=44100\nwaveout_bps=16\n"
                f"waveout_devicein=-1\nwaveout_deviceout={args.waveout_output}\nwaveout_bs=512\n"
                "waveout_numblocks=8\nwaveout_nch_in=0\nwaveout_nch_out=2\n")
    elif args.asio_128:
        seed_ini = (args.seed / "reaper.ini").read_text(encoding="utf-8",errors="replace")
        configured = re.search(r"^\[audioconfig\]\s*\n([^\[]+)",seed_ini,re.M)
        settings = dict(re.findall(r"^(asio_driver(?:_name)?)=(.+)$",configured.group(1),re.M)) if configured else {}
        if not {"asio_driver", "asio_driver_name"} <= settings.keys():
            raise RuntimeError("The ASIO fixture needs a configured driver in the seed REAPER ini")
        ini += (f"[audioconfig]\nmode=3\nasio_driver={settings['asio_driver']}\n"
                f"asio_driver_name={settings['asio_driver_name']}\nasio_bsize=128\nasio_bsize_use=1\n"
                "asio_srate=48000\nasio_srate_use=1\nasio_input0=-1\nasio_input1=-1\nasio_output0=0\nasio_output1=1\n")
    elif args.wasapi_loopback is not None:
        ini += (f"[audioconfig]\nmode=5\nwasapi_mode={args.wasapi_loopback}\nwasapi_srate=48000\n"
                f"wasapi_bps=16\nwasapi_devin=-1\nwasapi_devout=-1\nwasapi_bs={args.wasapi_buffer_size}\n"
                f"wasapi_nch_in={0 if args.wasapi_loopback == 0 else 2}\nwasapi_nch_out=2\n")
    else:
        driver = 3 if args.jack_fixture is None else args.jack_fixture
        ini += f"linux_audio_mode={driver}\nlinux_audio_srate=48000\nlinux_audio_bsize=512\nlinux_audio_nch_out=2\n"
        if args.jack_fixture==0:
            ini += "jack_midiins=1\njack_midiouts=1\n"
        ini += "[audioconfig]\nmode=4\n"
    (profile / "reaper.ini").write_text(ini + "\n")
    if "windows-audit-evidence-midi-aliases" in args.case and sys.platform != "win32":
        core_midi = sys.platform == "darwin"
        device = "ReaWeb SDK Loopback" if core_midi else "virtual"
        cache = profile / ("reaper-midihw.ini" if core_midi else "reaper-midihw-alsa.ini")
        with cache.open("w", encoding="utf-8") as stream:
            stream.write("[mididevcache]\n")
            for prefix, label in (("i", "Input"), ("o", "Output")):
                stream.write(f"{prefix}t0=1\n{prefix}n0={device}\n{prefix}a0=SDK Audit {label} Alias\n")
                if core_midi:
                    stream.write(f"{prefix}x0={device}\n")
    if {"kbd_OnMidiEvent","kbd_OnMidiList","kbd_processMidiEventActionEx","midi-control-binding",
        "windows-audit-evidence-midi-event-device","windows-audit-evidence-midi-list-device",
        "windows-audit-evidence-midi-action-window","windows-audit-params-kbd_OnMidiList",
        "windows-audit-params-kbd_OnMidiEvent","windows-audit-params-kbd_processMidiEventActionEx"}.intersection(args.case):
        (profile/"reaper-kb.ini").write_text("KEY 144 94 40297 0\n")
    menus = []
    if "windows-audit-evidence-menu-hash-snapshot" in args.case:
        menus.append("[Main file]\nitem_0=40001 SDK audit insert track\nitem_1=40859 SDK audit new project tab\n")
    if any(case.removeprefix("windows-audit-params-") in ("RefreshToolbar","RefreshToolbar2") for case in args.case):
        menus.append("[Main toolbar]\nitem_0=_REAWEBSDKFIXTUREACTION SDK toggle\nicon_0=text_wide\n")
    if "windows-audit-toolbar-icon-map" in args.case:
        import zlib
        menus.append("[Floating toolbar 1]\nitem_0=_REAWEBSDKFIXTUREACTION SDK icon\n"
                     "item_1=40001 SDK paint control\nicon_1=toolbar_sdk_audit_base.png\n")
        icons = profile / "Data" / "toolbar_icons"
        icons.mkdir(parents=True, exist_ok=True)
        def png_chunk(tag, payload):
            return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload))
        for name, rgb in (("base", (211, 19, 176)), ("mapped", (23, 219, 93))):
            pixels = (b"\0" + bytes(rgb) * 90) * 30
            png = (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">2I5B",90,30,8,2,0,0,0))
                   + png_chunk(b"IDAT", zlib.compress(pixels)) + png_chunk(b"IEND", b""))
            (icons / f"toolbar_sdk_audit_{name}.png").write_bytes(png)
    if "kbd_ProcessActionsMenu" in args.case:
        menus.append("[Track control panel context]\nitem_0=_REAWEBSDKFIXTUREACTION SDK toggle\n")
    if "windows-audit-sdk-custom-context-use" in args.case:
        entry = profile/"App/index.html"
        prefixes = {"ReaWebNative_"+hashlib.sha256(value.encode()).hexdigest()
                    for value in (str(entry),entry.as_posix())}
        ids = [f"sdk-audit-context-native-{mode}" for mode in ("call","run")]
        ids.extend(f"{prefix}_audit-context-{mode}" for prefix in sorted(prefixes) for mode in ("call","run"))
        menus.extend(f"[{ident}]\nitem_0=40001 SDK audit customized command\n" for ident in ids)
    if menus:
        (profile/"reaper-menu.ini").write_text("\n".join(menus))
    effect = profile / "Effects" / "SDKFocus"
    effect.mkdir(parents=True)
    (effect/"tone.jsfx").write_text("desc:SDK case tone\nslider1:0.5<0,1,0.01>Gain\n@sample\nspl0*=slider1; spl1*=slider1;\n")
    if any(n.startswith("windows-audit-params-Envelope_GetParent") for n in args.case):
        (effect/"params.jsfx").write_text("desc:SDK indices\nslider1:0<0,1>One\nslider2:0<0,1>Two\n@sample\nspl0*=slider2;\n")
    if "source-midi-controlled-chase" in args.case:
        (effect/"cycle_chase.jsfx").write_text("""desc:SDK isolated cycle chase
@init
ext_noinit=1;
@block
playing=(play_state&1)!=0;
discontinuity=playing && (!previously_playing || abs(beat_position-expected)>.10);
expected=beat_position+samplesblock*tempo/(60*srate);
phase=beat_position-4*floor(beat_position/4);
within=beat_position>=3.5 && (phase>=3.5 || phase<1.5);
count=0; origin_on=0;
while(midirecv(offset,status,key,vel)) (
  key==73 && status==144 && vel>0 && offset==0 ? origin_on=1;
  count<256 ? (
    p=count*4;
    p[0]=offset; p[1]=status; p[2]=key; p[3]=vel;
    count+=1;
  ) : midisend(offset,status,key,vel);
);
active && (discontinuity || !playing) ? (midisend(0,128,73,0); active=0;);
injected=discontinuity && within && !origin_on;
injected ? (midisend(0,144,73,96); active=1;);
i=0;
loop(count,
  p=i*4; offset=p[0]; status=p[1]; key=p[2]; vel=p[3];
  key==73 && (status==128 || status==144) ? (
    status==144 && vel>0 ? (
      !active ? (midisend(offset,status,key,vel); active=1;);
    ) : (
      active && !(injected && offset==0) ? (midisend(offset,status,key,vel); active=0;);
    );
  ) : midisend(offset,status,key,vel);
  i+=1;
);
previously_playing=playing;
""")
    if probe_run_fx:
        (effect/"idle_counter.jsfx").write_text(
            "desc:SDK idle block counter\noptions:gmem=ReaWebSDKFxAcceptance\n@block\ngmem[0]+=1;\n")
    if probe_preview_midi:
        monitor="""desc:SDK MIDI preview monitor
options:gmem=ReaWebSDKPreviewMidi
@block
gmem[1]+=1;
gmem[2]=srate;
while (midirecv(ofs, status, key, vel)) (
  kind=status&240;
  kind==144 && vel>0 ? held=key+1;
  (kind==128 || (kind==144 && vel==0)) && held==key+1 ? held=0;
  kind==176 && (key==120 || key==123) ? held=0;
  ix=gmem[0];
  ix<128 ? (
    base=8+ix*4;
    gmem[base]=frames+ofs;
    gmem[base+1]=status;
    gmem[base+2]=key;
    gmem[base+3]=vel;
    gmem[0]=ix+1;
  );
);
frames+=samplesblock;
@sample
max(abs(spl0),abs(spl1))>0.00001 ? gmem[4]+=1;
gmem[5]+=1;
held ? (
  phase+=440/srate;
  phase-=floor(phase);
  abs(sin(phase*2*$pi)*0.1)>0.02 ? gmem[3]+=1;
);
spl0=0;
spl1=0;
"""
        if {"source-midi-controlled-chase","source-midi-stock-chase","source-midi-clap-chase","source-midi-clap-release",
            "source-midi-clap-drain","source-slice-clock-project-handoff",
            "source-slice-clock-source-handoff","source-slice-clock-delayed-handoff","source-slice-clock-recovery",
            "source-slice-tempo-bridge","source-slice-tempo-managed","source-slice-tempo-loop",
            "source-slice-tempo-schedule","source-slice-tempo-project-map","source-slice-tempo-project-failure","source-slice-tempo-live-map","source-slice-tempo-live-invalid",
            "source-slice-tempo-ramp-control","source-slice-tempo-ramp-map","source-slice-tempo-ramp-tolerance","source-slice-tempo-ramp-live","source-slice-tempo-long-seek","source-slice-tempo-explicit-long","source-slice-tempo-explicit-recovery","source-slice-tempo-map-recovery","source-slice-tempo-coalesce","source-slice-tempo-coalesce-close","source-slice-tempo-rolling-capacity","source-slice-tempo-wait-append","source-slice-tempo-forward-explicit","source-slice-tempo-explicit-rewind","source-slice-tempo-explicit-short-clock","source-slice-audio-clock-epochs","source-slice-clap-transport-probe","source-slice-clap-bound-instances","source-slice-clap-lifecycle-seek","source-slice-tempo-marker-block","source-slice-position-confirmation-controls","source-slice-position-rate-controls","source-slice-tempo-marker-rate-seek","source-slice-tempo-marker-single-block","source-slice-tempo-marker-explicit-control","source-slice-tempo-marker-audio-compare","source-slice-tempo-marker-audio-envelope","source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave","source-slice-source-position-native","source-midi-show-owned-preview","source-midi-show-retained-preview","source-midi-show-completed-preview","source-midi-show-background-completion","source-midi-show-stop-completion-race","source-midi-show-concurrent-documents","source-midi-show-project-invalidation","source-midi-show-background-close","source-midi-show-retained-close","source-slice-tempo-append","source-slice-tempo-native-density","source-slice-tempo-native-density-stock","source-slice-tempo-dense-loop-stress","source-slice-short-seek-repeat-position"}.intersection(args.case):
            monitor=monitor.replace("@block", "@init\next_noinit=1;\n@block", 1)
        if {"source-midi-editor-output-route","source-midi-show-list-pair","source-midi-clap-external-release",
            "source-midi-clap-managed-release","source-midi-clap-managed-disconnect","source-midi-clap-managed-update",
            "source-midi-clap-managed-reconnect","source-midi-clap-managed-endpoint","source-midi-clap-managed-endpoint-channels","source-midi-clap-managed-group","source-midi-clap-pinned-reconnect","source-midi-clap-reconnect-retire","source-midi-clap-reconnect-partial","source-midi-clap-late-stop-receipt","source-midi-clap-managed-batch-publication","source-midi-clap-managed-generation-replace","source-midi-clap-managed-topology","source-midi-clap-managed-topology-confirm","source-midi-clap-managed-topology-destination","source-midi-clap-managed-topology-direct","source-midi-clap-publication-race","source-midi-clap-container-release","source-midi-clap-container-move","source-midi-clap-cross-track","source-midi-clap-cross-track-handoff","source-midi-clap-cross-track-postcommit","source-midi-clap-cross-track-cancel","source-midi-clap-cross-track-contend","source-midi-clap-provider-voices","source-midi-clap-managed-topology-instance","source-midi-clap-provider-reused-voice","source-midi-clap-managed-controls","source-midi-clap-managed-confirm","source-midi-clap-managed-stop","source-midi-clap-managed-batch"}.intersection(args.case):
            monitor=monitor.replace("  kind=status&240;", "  midisend(ofs,status,key,vel);\n  kind=status&240;")
        if {"source-midi-cc-boundary-reference","source-midi-curve-candidates","source-midi-paired-cc-reference",
            "source-midi-sampled-cc-reference","source-midi-interpolate-14-reference","source-midi-bezier-independent-fit",
            "source-midi-bezier-multi-fit","source-midi-bezier-adaptive-fit","source-midi-bezier-adaptive-bridge",
            "source-midi-bezier-multi-write","source-midi-bezier-overlap-write","source-midi-bezier-multi-segment",
            "source-midi-bezier-14-managed","source-midi-bezier-14-mixed",
            "source-midi-bezier-14-adjusted","source-midi-bezier-14-adjacent",
            "source-midi-bezier-14-priority","source-midi-bezier-14-budget","source-midi-bezier-14-seam",
            "source-midi-bezier-14-multi-cycle","source-midi-bezier-14-late-window","source-midi-bezier-14-late-pairs","source-midi-bezier-14-regions","source-midi-bezier-14-sparse-cycles","source-midi-bezier-14-multi-window","source-midi-bezier-14-window-budget","source-midi-bezier-block-compaction","source-midi-bezier-earlier-compaction","source-midi-bezier-mixed-compaction","source-midi-bezier-explicit-tail","source-midi-bezier-fragmented","source-midi-bezier-fractional-compaction","source-midi-bezier-subframe-seam","source-midi-notes-subframe-seam","source-midi-retrigger-subframe","source-midi-retrigger-subframe-stop","source-midi-mixed-subframe","source-midi-mixed-subframe-two-channels","source-midi-retrigger-mixed-subframe","source-midi-retrigger-mixed-subframe-prepared","source-midi-mixed-subframe-prepared","source-midi-retrigger-cc-prepared-blocks","source-midi-retrigger-mixed-stop","source-midi-retrigger-overlap","source-midi-retrigger-overlap-reopened","source-midi-retrigger-overlap-stop-reference","source-midi-bezier-gap-compaction","source-midi-bezier-offgrid-compaction","source-midi-bezier-ordered-overlap-compaction","source-midi-bezier-fragmented-bounds","source-midi-bezier-unanchored-both","source-midi-bezier-unanchored-both-reopened","source-midi-bezier-window-join","source-midi-bezier-extended-budget","source-midi-bezier-upper-budget","source-midi-bezier-prepared-full","source-midi-prepare-window-capacity","source-midi-prepare-window-limit","source-midi-prepare-window-timing","source-midi-prepare-controller-resume","source-midi-prepare-trace-short","source-midi-prepare-trace-long","source-midi-prepare-trace-profile","source-midi-prepare-phase-profile","source-midi-prepare-decoder-reuse","source-midi-prepare-shared-reference","source-midi-prepare-shared-reference-invalid","source-midi-prepare-shared-prefix","source-midi-prepare-shared-prefix-partial","source-midi-bezier-prepared-late-tolerance","source-midi-bezier-seam-native","source-midi-bezier-seam-unanchored-control","source-midi-bezier-seam-anchored","source-midi-bezier-seam-reset","source-midi-bezier-seam-overlap"}.intersection(args.case):
            monitor=monitor.replace("ix<128", "ix<1024")
        if {"source-slice-clock-live","source-slice-audio-clock-epochs","source-slice-clap-transport-probe","source-slice-clap-bound-instances","source-slice-clap-lifecycle-seek","source-slice-tempo-marker-block","source-slice-position-confirmation-controls","source-slice-position-rate-controls","source-slice-tempo-marker-rate-seek","source-slice-tempo-marker-single-block","source-slice-tempo-marker-explicit-control","source-slice-tempo-marker-audio-compare","source-slice-tempo-marker-audio-envelope","source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave","source-slice-source-position-native","source-midi-show-owned-preview","source-midi-show-retained-preview","source-midi-show-completed-preview","source-midi-show-background-completion","source-midi-show-stop-completion-race","source-midi-show-concurrent-documents","source-midi-show-project-invalidation","source-midi-show-background-close","source-midi-show-retained-close","source-slice-clock-seek","source-slice-clock-notify","source-slice-clock-reuse",
            "source-slice-clock-project-handoff","source-slice-clock-source-handoff","source-slice-clock-delayed-handoff",
            "source-slice-clock-recovery","source-slice-tempo-bridge","source-slice-tempo-managed","source-slice-tempo-loop",
            "source-slice-tempo-schedule","source-slice-tempo-project-map","source-slice-tempo-project-failure","source-slice-tempo-live-map","source-slice-tempo-live-invalid",
            "source-slice-tempo-ramp-control","source-slice-tempo-ramp-map","source-slice-tempo-ramp-tolerance","source-slice-tempo-ramp-live","source-slice-tempo-long-seek","source-slice-tempo-explicit-long","source-slice-tempo-explicit-recovery","source-slice-tempo-map-recovery","source-slice-tempo-coalesce","source-slice-tempo-coalesce-close","source-slice-tempo-rolling-capacity","source-slice-tempo-wait-append","source-slice-tempo-forward-explicit","source-slice-tempo-explicit-rewind","source-slice-tempo-explicit-short-clock","source-slice-audio-clock-epochs","source-slice-clap-transport-probe","source-slice-clap-bound-instances","source-slice-clap-lifecycle-seek","source-slice-tempo-marker-block","source-slice-position-confirmation-controls","source-slice-position-rate-controls","source-slice-tempo-marker-rate-seek","source-slice-tempo-marker-single-block","source-slice-tempo-marker-explicit-control","source-slice-tempo-marker-audio-compare","source-slice-tempo-marker-audio-envelope","source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave","source-slice-source-position-native","source-midi-show-owned-preview","source-midi-show-retained-preview","source-midi-show-completed-preview","source-midi-show-background-completion","source-midi-show-stop-completion-race","source-midi-show-concurrent-documents","source-midi-show-project-invalidation","source-midi-show-background-close","source-midi-show-retained-close","source-slice-tempo-append","source-slice-tempo-native-density","source-slice-tempo-native-density-stock","source-slice-tempo-dense-loop-stress","source-slice-short-seek-repeat-position"}.intersection(args.case):
            monitor=monitor.replace("@sample\n", """@init
last_pulse=-1000000;
@sample
max(abs(spl0),abs(spl1))>.03 && gmem[5]-last_pulse>srate*.14 ? (
  last_pulse=gmem[5];
  pulse_count=gmem[6];
  pulse_count<512 ? (gmem[1024+pulse_count]=last_pulse; gmem[6]=pulse_count+1;);
);
""")
        if {"source-slice-clock-source-handoff","source-slice-clock-delayed-handoff","source-slice-clock-recovery",
            "source-slice-tempo-marker-audio-envelope"}.intersection(args.case):
            monitor=monitor.replace("gmem[5]+=1;", """bin_peak=max(bin_peak,max(abs(spl0),abs(spl1)));
gmem[5]+=1;
bin_frames+=1;
bin_frames>=floor(srate/1000+.5) ? (
  bin=gmem[7];
  bin<18000 ? (
    gmem[8000+bin]=floor(min(1,bin_peak)*32767+.5);
    gmem[7]=bin+1;
  );
  bin_frames=0; bin_peak=0;
);
""")
        if {"source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave"}.intersection(args.case):
            monitor=monitor.replace("gmem[5]+=1;", """gmem[40000+(gmem[5]%524288)]=floor(min(1,max(-1,spl0))*32767+.5);
gmem[5]+=1;""")
        if {"source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave"}.intersection(args.case):
            monitor=monitor.replace("@block\n", """@block
wave_block=gmem[570000];
wave_base=570001+(wave_block%2048)*2;
gmem[wave_base]=gmem[5];
gmem[wave_base+1]=play_position;
gmem[570000]=wave_block+1;
""")
        (effect/"midi_preview.jsfx").write_text(monitor)
    if "enum-rendering-project" in args.case:
        (effect/"render-probe.jsfx").write_text(
            "desc:SDK rendering probe\n@sample\nacc=0; loop(1200, phase+=0.00003; acc+=sin(phase)); spl0=spl1=acc*0.00001;\n")
    if ASIO_STEREO_CASES.intersection(args.case):
        stereo_fx = """desc:SDK stereo track audio probe
options:gmem=ReaWebSDKAsioStereo
@init
ext_noinit=1;
@block
frames > 0 ? (
  seq=gmem[0]; base=1+(seq%256)*7;
  gmem[base]=position; gmem[base+1]=frames;
  gmem[base+2]=left; gmem[base+3]=right; gmem[base+4]=difference;
  gmem[base+5]=frame_start;
  gmem[0]=seq+1;
);
position=play_position;
frame_start=gmem[1800];
frames=0; left=0; right=0; difference=0;
@sample
left+=spl0*spl0; right+=spl1*spl1; difference+=(spl0-spl1)*(spl0-spl1);
frames+=1;
"""
        if ASIO_SIGNED_CASES.intersection(args.case):
            stereo_fx += """frame_index=gmem[1800]; offset=4096+(frame_index%65536)*2;
gmem[offset]=floor(min(1,max(-1,spl0))*32767+.5);
gmem[offset+1]=floor(min(1,max(-1,spl1))*32767+.5);
gmem[1800]=frame_index+1;
"""
        (effect/"asio_stereo.jsfx").write_text(stereo_fx)
    app = profile / "App"
    app.mkdir()
    if {"peak-bitmap-source-lossy-snapshot", "peak-bitmap-source-wavpack-snapshot", "windows-audit-evidence-peak-file-modes"}.intersection(args.case):
        ffmpeg = os.environ.get("REAWEB_SDK_FFMPEG") or shutil.which("ffmpeg")
        if not ffmpeg:
            raise RuntimeError("The lossy PCM fixture requires REAWEB_SDK_FFMPEG or ffmpeg on PATH")
        codecs=(("wv","wavpack"),) if "peak-bitmap-source-wavpack-snapshot" in args.case else (("mp3","libmp3lame"),("ogg","libvorbis"))
        for suffix, codec in codecs:
            encoder = ["-c:a", codec]
            if codec == "libvorbis":
                available = subprocess.check_output([ffmpeg, "-hide_banner", "-encoders"], text=True, timeout=10)
                if "libvorbis" not in available and " vorbis " in available:
                    encoder = ["-c:a", "vorbis", "-strict", "experimental"]
            subprocess.run([ffmpeg,"-hide_banner","-loglevel","error","-nostdin","-f","lavfi","-i",
                "aevalsrc=0.37*sin(2*PI*(223+18*t)*t)|0.24*cos(2*PI*(103+47*t)*t):s=48000:d=6:c=stereo",
                *encoder,str(app/f"sdk-peak-lossy.{suffix}")],check=True,timeout=25)
    if PEAK_SNAPSHOT_FILE_CASES.intersection(args.case):
        first = struct.pack("<8h", *[-4000 + 240*i for i in range(8)])
        second = struct.pack("<8h", *[4000 - 240*i for i in range(8)])
        with wave.open(str(app/"sdk-peak-snapshot-ref.wav"),"wb") as audio:
            audio.setparams((8,2,48000,0,"NONE","not compressed"))
            for _ in range(24):
                audio.writeframesraw(first*24000 + second*24000)
        file = app/"sdk-peak-snapshot-editable.wav"
        shutil.copyfile(app/"sdk-peak-snapshot-ref.wav",file)
        expanded = "peak-bitmap-source-expanded-snapshot" in args.case
        size = file.stat().st_size if "peak-bitmap-source-disk-fault" in args.case else (
            PEAK_DISK_FULL_SIZE if "peak-bitmap-source-disk-full" in args.case else (1024 if expanded else 256) * 1024 * 1024 - 4)
        with file.open("r+b") as audio:
            audio.truncate(size)
            audio.seek(4)
            audio.write(struct.pack("<I",size-8))
            audio.seek(40)
            audio.write(struct.pack("<I",size-44))
        if expanded:
            ffmpeg = os.environ.get("REAWEB_SDK_FFMPEG") or shutil.which("ffmpeg")
            if not ffmpeg:
                raise RuntimeError("The expanded PCM fixture requires REAWEB_SDK_FFMPEG or ffmpeg on PATH")
            subprocess.run([ffmpeg,"-hide_banner","-loglevel","error","-nostdin","-i",
                str(app/"sdk-peak-snapshot-ref.wav"),"-c:a","flac",str(app/"sdk-peak-snapshot-ref.flac")],
                check=True,timeout=25)
    if "peak-bitmap-source-file-snapshot" in args.case:
        first = struct.pack("<8h", *[-4000 + 240*i for i in range(8)])
        second = struct.pack("<8h", *[4000 - 240*i for i in range(8)])
        chunk = first*24000 + second*24000
        with wave.open(str(app/"sdk-peak-snapshot.wav"),"wb") as audio:
            audio.setparams((8,2,48000,0,"NONE","not compressed"))
            for _ in range(24):
                audio.writeframesraw(chunk)
        shutil.copyfile(app/"sdk-peak-snapshot.wav",app/"sdk-peak-snapshot-ref.wav")
        shutil.copyfile(app/"sdk-peak-snapshot.wav",app/"sdk-peak-snapshot-editable.wav")
        pcm=struct.pack(">hh",-9000,13000)*24000
        comm=struct.pack(">hIh",1,48000,16)+bytes.fromhex("400ebb80000000000000")
        sound=struct.pack(">II",0,0)+pcm
        form=b"AIFF"+b"COMM"+struct.pack(">I",len(comm))+comm+b"SSND"+struct.pack(">I",len(sound))+sound
        (app/"sdk-peak-snapshot.aiff").write_bytes(b"FORM"+struct.pack(">I",len(form))+form)

    if "peak-bitmap-source-paged" in args.case:
        with wave.open(str(app/"sdk-peak-paged.wav"),"wb") as audio:
            audio.setparams((6,2,48000,0,"NONE","not compressed"))
            audio.writeframes(b"".join(struct.pack("<6h",-22000+i%211*53,
                *(((i*(7+ch*5))%4001-2000)*(3+ch) for ch in range(5))) for i in range(33007)))
    if "peak-bitmap-source-decoded" in args.case:
        with wave.open(str(app/"sdk-peak-decoded.wav"),"wb") as audio:
            audio.setparams((2,2,48000,0,"NONE","not compressed"))
            audio.writeframes(b"".join(struct.pack("<hh",
                -26000 + (i%157)*117 if i<1351 else (i%239)*211-24200,
                (i%71)*271+2200 if i<2002 else 27000-(i%193)*276) for i in range(2507)))
    if {"peak-bitmap-source-audio", "peak-bitmap-source-resampled"}.intersection(args.case):
        with wave.open(str(app / "sdk-peak-pulses.wav"), "wb") as audio:
            audio.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
            audio.writeframes(b"".join(struct.pack("<hh",
                -32700 if i == 24960 else -24576 if i % 3600 == 350 else 4096 if i % 3600 == 880 else 0,
                32500 if i == 25050 else 21504 if i % 4800 == 2600 else -8192 if i % 4800 == 3900 else 0)
                for i in range(25440)))
    if args.midi_source_project:
        shutil.copyfile(args.midi_source_project, app/"sdk-mutations.rpp")
    if {"sink-derived-source", "sink-finish", "sink-quantization", "sink-track-hint", "sink-track-hint-borrowed",
        "windows-audit-published-sink-config", "windows-audit-published-sink-profile-low", "windows-audit-published-sink-profile-wide",
        "windows-audit-evidence-render-sink-context", "windows-audit-evidence-render-section-diagnostic",
        "windows-audit-sdk-render-context"}.intersection(args.case):
        (app/"sdk-derived-sink.txt").touch()
    if (PEAK_SNAPSHOT_FILE_CASES | {"midi-second-slot-provider","source-lapping","peak-bitmap-source-mirror","source-midi-show-owned-preview","source-midi-show-retained-preview","source-midi-show-completed-preview","source-midi-show-background-completion","source-midi-show-stop-completion-race","source-midi-show-concurrent-documents","source-midi-show-project-invalidation","source-midi-show-background-close","source-midi-show-retained-close","peak-bitmap-source-revision","peak-bitmap-source-aba","peak-bitmap-source-segmented","peak-bitmap-source-segmented-tail","peak-bitmap-source-segmented-three","peak-bitmap-source-file-snapshot","source-label-typed","midi-source-editor-provider",
        "midi-source-context-fixture","midi-source-context-sync","source-remaining-direct","source-remaining-bridge",
        "source-slice-decoder-direct","source-slice-decoder-bridge"}).intersection(args.case):
        (app/"sdk-peak-source.txt").touch()
    if {"midi-source-save-callbacks","midi-source-save-as-callbacks"}.intersection(args.case):
        (app/"sdk-save-callbacks.txt").touch()
    if "custom-menu-named-section" in args.case:
        (app/"sdk-named-section.txt").touch()
    if CACHE_STATE_CASES.intersection(args.case):
        (app / "sdk-cache-state-check.txt").touch()
    if "UpdateTimeline-update-hook" in args.case:
        (app / "sdk-update-hook-check.txt").touch()
    if args.observe_ui and sys.platform != "win32":
        (app / "sdk-swell-observe.txt").touch()
        if args.mac_foreground_helper:
            (app / "sdk-foreground-input.txt").touch()
        if sys.platform=="darwin":
            focus_cases = {"DockWindowRefresh", "GetTouchedOrFocusedFX", "UpdateTimeline", "context-focus",
                           "windows-audit-params-screenset_updateLastFocus",
                           "screenset_updateLastFocus", "GetFocusedFX", "GetFocusedFX2", "mac-live-cursor-context",
                           "DockWindowRefresh-cocoa", "midi-source-native-save-actions", "midi-source-lower-clef-save",
                           "midi-source-save-as-callbacks", "midi-source-save-callbacks",
                           "midi-source-editor-setfocus-floating", "midi-source-editor-setfocus-docked",
                           "midi-source-managed-activation-floating"}
            file_selection = any(name.startswith("modal-file-select-") for name in args.case)
            if focus_cases.intersection(args.case) or file_selection:
                (app / "sdk-dismiss-evaluation.txt").touch()
            if (focus_cases | {"APITest", "UpdateTimeline-update-hook", "screenset-registered-focus"}).intersection(args.case) or file_selection:
                (app / "sdk-activate-fixture.txt").touch()
    if OSC_LEARN_CASES.intersection(args.case):
        (app/"sdk-osc-observer.txt").write_text("learn fixture OSC shortcut\n")
    if "kbd_ProcessActionsMenu" in args.case:
        (app/"sdk-menu-observer.txt").write_text("observe native action queries\n")
    samples = b"\x00\x20" * 24000
    with wave.open(str(app / "source.wav"),"wb") as source:
        source.setparams((1,2,48000,24000,"NONE",""))
        source.writeframes(samples)
    if any(name.startswith("windows-audit-project-file-reference-") for name in args.case):
        directory = app / "sdk-file-reference"
        directory.mkdir()
        for filename in ("sdk-registered.wav", "sdk-unused-control.wav"):
            shutil.copyfile(app / "source.wav", directory / filename)
        if any(name.startswith("windows-audit-project-file-reference-extended-") for name in args.case):
            (directory / "linked").mkdir()
            (directory / "unlinked").mkdir()
    direct_deep_peaks = any(name.startswith(("windows-audit-borrowed-peaks-direct-depth-",
                                             "windows-audit-evidence-borrowed-peak-section-21",
                                             "windows-audit-evidence-borrowed-peak-section-22")) for name in args.case)
    if {"windows-audit-evidence-borrowed-peak-section", "windows-audit-evidence-borrowed-peak-section-reverse",
        "windows-audit-evidence-borrowed-peak-section-nested", "windows-audit-evidence-borrowed-peak-section-deep",
        "windows-audit-evidence-borrowed-peak-section-nine", "windows-audit-evidence-borrowed-peak-section-twelve",
        "windows-audit-evidence-borrowed-peak-section-thirteen", "windows-audit-evidence-borrowed-peak-section-sixteen",
        "windows-audit-evidence-borrowed-peak-section-seventeen", "windows-audit-evidence-borrowed-peak-section-seventeen-release",
        "windows-audit-evidence-borrowed-peak-section-eighteen", "windows-audit-evidence-borrowed-peak-section-eighteen-release",
        "windows-audit-evidence-borrowed-peak-section-nineteen", "windows-audit-evidence-borrowed-peak-section-nineteen-release",
        "windows-audit-evidence-borrowed-peak-section-twenty", "windows-audit-evidence-borrowed-peak-section-twenty-release",
        "windows-audit-evidence-borrowed-peak-section-overdepth",
        "windows-audit-evidence-borrowed-peak-section-state-write"}.intersection(args.case) or direct_deep_peaks:
        deep_section_bounds = {
            "windows-audit-evidence-borrowed-peak-section-twenty",
            "windows-audit-evidence-borrowed-peak-section-twenty-release",
            "windows-audit-evidence-borrowed-peak-section-overdepth",
        }
        rate = 8000 if deep_section_bounds.intersection(args.case) or direct_deep_peaks else 48000
        with wave.open(str(app / "sdk-peak-section.wav"),"wb") as source:
            source.setparams((1,2,rate,rate//2,"NONE",""))
            source.writeframes(b"".join(struct.pack("<h",level)*(rate//8) for level in (2048,4096,12288,16384)))
    if {"windows-audit-sdk-preview-fade-nonloop", "windows-audit-evidence-background-track-preview",
        "windows-audit-preview-inactive-ex", "windows-audit-params-StopTrackPreview",
        "windows-audit-params-StopTrackPreview2-background",
        "windows-audit-evidence-preview-hardware-mono", "windows-audit-evidence-preview-legacy-track",
        "windows-audit-evidence-preview-alignment", "windows-audit-evidence-preview-fade-in",
        "windows-audit-evidence-preview-align-large", "windows-audit-evidence-track-preview-align-large",
        "windows-audit-evidence-preview-fade-long"}.intersection(args.case) or any(
            name.startswith(("windows-audit-track-preview-short-measures-", "windows-audit-bound-align-", "windows-audit-bound-tabs-align-")) for name in args.case):
        with wave.open(str(app / "sdk-audit-sustained.wav"),"wb") as source:
            source.setparams((1,2,48000,480000,"NONE",""))
            period = struct.pack("<120h",*(int(8192*math.sin(i*math.tau/120)) for i in range(120)))
            source.writeframes(period*4000)
    wav_path = app / "source.wav"
    if {"windows-audit-peak-source-copy-base", "windows-audit-peak-source-copy-extended",
        "windows-audit-peak-source-copy-integer"}.intersection(args.case):
        filenames = ("sdk-peak-direct.wav", "sdk-peak-direct-ex.wav",
                     *(f"sdk-peak-bridge-{variant}-{mode}.wav" for variant in ("base", "extended", "integer") for mode in ("call", "run")))
        for filename in filenames:
            shutil.copy2(wav_path, app / filename)
    if {"windows-audit-accessor-stereo", "windows-audit-accessor-wide", "windows-audit-take-peaks-wide", "windows-audit-audio-buffer-wide", "windows-audit-source-peaks-wide"}.intersection(args.case):
        with wave.open(str(app / "sdk-audit-stereo.wav"),"wb") as source:
            source.setparams((2,2,48000,24000,"NONE",""))
            source.writeframes(struct.pack("<hh",8192,-16384)*24000)
    normalization_cases = {"windows-audit-normalization-ranges", "windows-audit-normalization-empty",
                           "windows-audit-normalization-memory", "windows-audit-entry-long-normalization",
                           "windows-audit-entry-chunked-wave", "windows-audit-entry-wave-formats"}
    if "windows-audit-entry-wave-formats" in args.case:
        def chunk(tag, body):
            return tag+struct.pack("<I",len(body))+body+(b"\0" if len(body)%2 else b"")
        for name, code, channels, bits, tag in (("pcm8","B",1,8,1), ("float32","f",2,32,3),
                ("float64","d",1,64,3), ("extensible","f",6,32,0xfffe), ("nan","f",1,32,3)):
            frames=192001 if bits==8 else 192000
            align=channels*bits//8
            fmt=struct.pack("<HHIIHH",tag,channels,48000,48000*align,align,bits)
            if tag==0xfffe:
                fmt+=struct.pack("<HHI",22,bits,0x3f)+bytes.fromhex("0300000000001000800000aa00389b71")
            elif tag==3:
                fmt+=b"\0\0"
            wave_period=[math.sin(i*math.tau/120) for i in range(120)]
            if bits==8:
                samples=bytes(round(128+48*sample) for sample in wave_period)*1600+b"\x80"
            else:
                block=[sample/(3+channel) for sample in wave_period for channel in range(channels)]
                if name=="nan":
                    block[0]=math.nan
                samples=struct.pack("<"+code*len(block),*block)*1600
            fact=chunk(b"fact",struct.pack("<I",frames)) if tag!=1 else b""
            wav=b"WAVE"+chunk(b"JUNK",b"metadata!")+chunk(b"fmt ",fmt)+fact+chunk(b"data",samples)
            (app/f"sdk-normalization-{name}.wav").write_bytes(b"RIFF"+struct.pack("<I",len(wav))+wav)
    if {"windows-audit-entry-long-normalization", "windows-audit-entry-chunked-wave"}.intersection(args.case):
        with wave.open(str(app / "sdk-audit-long.wav"),"wb") as source:
            source.setparams((1,2,96000,1152000,"NONE",""))
            source.writeframes(struct.pack("<h",4096)*576000 + struct.pack("<h",16384)*576000)
        if "windows-audit-entry-chunked-wave" in args.case:
            file = app / "sdk-audit-long.wav"
            wav = file.read_bytes()
            def chunk(tag, body):
                return tag + struct.pack("<I",len(body)) + body + (b"\0" if len(body)%2 else b"")
            body = (b"WAVE" + chunk(b"JUNK",b"before fmt") + chunk(b"fmt ",wav[20:36]+b"\0\0")
                    + chunk(b"data",wav[44:]) + chunk(b"JUNK",b"after"))
            file.write_bytes(b"RIFF"+struct.pack("<I",len(body))+body)
    if normalization_cases.intersection(args.case):
        with wave.open(str(app / "sdk-normalization.wav"),"wb") as source:
            source.setparams((1,2,48000,24000,"NONE",""))
            source.writeframes(b"".join(struct.pack("<h",level)*6000 for level in (1024,8192,4096,16384)))
    if ({"project-save-media-copy","project-save-media-move"}|cache_move_cases).intersection(args.case):
        shutil.copy2(wav_path,app/"sdk-relocate.wav")
        pcm=b"\x20\x00"*24000
        fmt=struct.pack(">HIH",1,24000,16)+bytes.fromhex("40 0e bb 80 00 00 00 00 00 00")
        body=b"AIFFCOMM"+struct.pack(">I",len(fmt))+fmt+b"SSND"+struct.pack(">III",len(pcm)+8,0,0)+pcm
        (app/"sdk-relocate.aiff").write_bytes(b"FORM"+struct.pack(">I",len(body))+body)
        if os.name == "posix" and {"project-save-media-retry","project-save-media-external-lock"}.intersection(args.case):
            retry_dir = app/"sdk-retry"
            retry_dir.mkdir(mode=0o700)
            for ext in ("wav", "aiff"):
                shutil.copy2(app/f"sdk-relocate.{ext}", retry_dir)
    if "project-save-media-section" in args.case:
        with wave.open(str(app/"sdk-section.wav"),"wb") as source:
            source.setparams((1,2,48000,24000,"NONE",""))
            source.writeframes(b"".join(struct.pack("<h",int(12000*math.sin(2*math.pi*(220+i/200)*i/48000)))
                for i in range(24000)))
    if "midi-source-format1-second-slot" in args.case:
        tracks=[bytes.fromhex("00 ff 51 03 07 a1 20 00 ff 2f 00")]
        for channel, note, text in ((0, 60, b"SDKAlpha"), (1, 72, b"SDKBeta")):
            event_type=1 if channel==0 else 5
            tracks.append(bytes([0,0xff,event_type,len(text)])+text+bytes([0,0x90+channel,note,100,
                          0x81,0x70,0x80+channel,note,0,0,0xff,0x2f,0]))
        (app/"sdk-slot2-multitrack.mid").write_bytes(b"MThd"+struct.pack(">IHHH",6,1,len(tracks),480)+
            b"".join(b"MTrk"+struct.pack(">I",len(track))+track for track in tracks))
    if "simple-wav-decoder" in args.case:
        with wave.open(str(app / "simple-24.wav"), "wb") as output:
            output.setparams((2,3,48000,0,"NONE",""))
            output.writeframes(b"\x00\x00\x20\x00\x00\xc0" * 12000)
    if "simple-float-wav-decoder" in args.case:
        for bits, code, first in ((32, "f", .625), (64, "d", .625), (32, "f", math.nan)):
            name = f"simple-float-{bits}" if math.isfinite(first) else "simple-float-nan"
            align = 2*bits//8
            format_chunk = struct.pack("<HHIIHHH",3,2,48000,48000*align,align,bits,0)
            samples = struct.pack("<"+code*2,first,-.75)*12000
            body = (b"WAVEfmt "+struct.pack("<I",len(format_chunk))+format_chunk+
                    b"fact"+struct.pack("<II",4,12000)+b"data"+struct.pack("<I",len(samples))+samples)
            (app/f"{name}.wav").write_bytes(b"RIFF"+struct.pack("<I",len(body))+body)
    if {"preview-update", "borrowed-wave-preview"}.intersection(args.case):
        with wave.open(str(app / "preview-silent.wav"), "wb") as output:
            output.setparams((1,2,48000,0,"NONE",""))
            output.writeframes(b"\x00\x00" * 48000)
    if "bulk-sample-limit" in args.case:
        with wave.open(str(app / "bulk-limit.wav"), "wb") as output:
            output.setparams((1,2,48000,0,"NONE",""))
            output.writeframes(b"\x00\x20" * (48000*3))
    if {"spectral-peak-output", "structured-spectral-output", "hires-spectral-parity", "peak-extra-pair",
        "windows-audit-evidence-hires-extra-slots",
        "peak-native-waveform", "peak-waveform-bitmap", "peak-native-new-combos", "peak-waveform-mode",
        "peak-extra-spectrogram", "peak-extra-loudness", "peak-bitmap-wide-native"}.intersection(args.case):
        tone = b"".join(struct.pack("<h",round(16384*math.sin(2*math.pi*i*frequency/48000)))
                        for frequency in (500,1500) for i in range(48000))
        with wave.open(str(app / "spectral.wav"), "wb") as output:
            output.setparams((1,2,48000,0,"NONE",""))
            output.writeframes(tone)
    if {"peak-native-multichannel", "peak-managed-multichannel", "peak-slot-recheck", "peak-standalone-g"}.intersection(args.case):
        for frequencies in ((500, 1500), (1500, 500), (500, 1500, 2500, 3500)):
            channels = len(frequencies)
            filename = "spectrogram-" + "-".join(map(str, frequencies)) + ".wav"
            frames = (round(12000*math.sin(2*math.pi*i*frequency/48000))
                      for i in range(48000*2) for frequency in frequencies)
            with wave.open(str(app / filename), "wb") as output:
                output.setparams((channels,2,48000,0,"NONE",""))
                output.writeframes(b"".join(struct.pack("<h",sample) for sample in frames))
    midi_text_fixtures = {
        "peak-text.mid": {"peak-slot-recheck","midi-slot-channel-recheck"},
        "sdk-independent.mid": {"midi-source-clone-editor","midi-source-independent-file","midi-source-independent-file-peaks",
                                "windows-audit-params-PCM_Source_CreateFromFile", "windows-audit-params-PCM_Source_CreateFromFileEx",
                                "windows-audit-params-PCM_Source_Destroy",
                                "midi-source-temporary-file-take","midi-source-temporary-file-take-bridge",
                                "midi-source-managed-file","midi-source-managed-file-project","midi-source-managed-file-close",
                                "midi-source-managed-save","midi-source-save-callbacks","midi-source-save-as-callbacks",
                                "midi-source-independent-implicit","midi-source-independent-openeditor",
                                "midi-source-own-explicit","midi-source-own-implicit","midi-source-own-open",
                                "midi-source-native-save-actions"},
        "sdk-alternate.mid": {"midi-source-managed-save"},
    }
    for name, cases in midi_text_fixtures.items():
        if cases.intersection(args.case):
            track = b"\x78\xff\x01\x05Alpha\x83\x60\xff\x01\x04Beta\x83\x60\xff\x2f\x00"
            (app/name).write_bytes(b"MThd"+struct.pack(">IHHH",6,0,1,480)+
                                   b"MTrk"+struct.pack(">I",len(track))+track)
    if {"peak-native-waveform", "borrowed-compressed-preview"}.intersection(args.case):
        mono = b"".join(struct.pack(">h",round(16384*math.sin(2*math.pi*i*frequency/48000)))
                        for frequency in (500,1500) for i in range(48000))
        fmt = struct.pack(">HIH",1,96000,16)+bytes.fromhex("40 0e bb 80 00 00 00 00 00 00")
        body = b"AIFFCOMM"+struct.pack(">I",len(fmt))+fmt+b"SSND"+struct.pack(">III",len(mono)+8,0,0)+mono
        (app/"spectral.aiff").write_bytes(b"FORM"+struct.pack(">I",len(body))+body)
    decoder_cases={"borrowed-mp3-ogg-preview","owned-decoder-build-peaks","source-typed-optional","project-save-media-formats"}
    decoder_cases.update("windows-audit-evidence-borrowed-peak-"+codec for codec in ("aiff","flac","mp3","ogg"))
    audio_fixtures=decoder_cases.intersection(args.case)
    wavpack_peaks="windows-audit-evidence-borrowed-peak-wavpack" in args.case
    aac_fixtures={"windows-audit-borrowed-aac-peaks-native","windows-audit-borrowed-aac-peaks",
                  "windows-audit-borrowed-aac-preview-native","windows-audit-borrowed-aac-preview"}.intersection(args.case)
    metadata_fixtures={"source-metadata-save","source-metadata-save-replace","source-metadata-in-place-direct",
                       "source-metadata-in-place-variants","source-metadata-in-place-codecs","source-named-formats",
                       "source-metadata-in-place-wavpack"}.intersection(args.case)
    if ((audio_fixtures or wavpack_peaks) and not args.decoder_fixtures) or metadata_fixtures or aac_fixtures or {"source-metadata-in-place-flac-padding","source-image-aac","source-metadata-in-place-mp3-padding","image-copy-sdk","image-owner-sdk","image-managed-copy","source-video-containers","source-dshow-graph","source-dshow-h264-avi",
                         "audio-cache-minima"}.intersection(args.case) or "source-video-h264" in args.case and not args.video_fixtures:
        ffmpeg = os.environ.get("REAWEB_SDK_FFMPEG") or shutil.which("ffmpeg")
        if not ffmpeg:
            raise RuntimeError("Set REAWEB_SDK_FFMPEG or put FFmpeg on PATH to generate the H.264 fixture")
        quiet = [ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin"]
    if {"source-image-aac","image-copy-sdk","image-owner-sdk","image-managed-copy"}.intersection(args.case):
        png = app/"sdk-still.png"
        subprocess.run(quiet+["-f","lavfi","-i","testsrc2=size=160x96:rate=1:duration=1",
            "-frames:v","1","-threads","1",str(png)],check=True,timeout=25)
        subprocess.run(quiet+["-i",str(png),"-frames:v","1","-q:v","2",str(app/"sdk-still.jpg")],check=True,timeout=25)
    if "source-image-aac" in args.case or aac_fixtures:
        subprocess.run(quiet+["-f","lavfi","-i","sine=f=500:r=48000:d=1","-vn","-c:a","aac",
            str(app/"sdk-aac-only.mp4")],check=True,timeout=25)
    if "windows-audit-borrowed-aac-preview" in args.case:
        subprocess.run(quiet+["-f","lavfi","-i","testsrc2=size=160x96:rate=25:duration=1",
            "-i",str(app/"sdk-aac-only.mp4"),"-map","0:v:0","-map","1:a:0","-c:v","libx264","-threads","1",
            "-c:a","copy","-shortest",str(app/"sdk-aac-with-video.mp4")],check=True,timeout=25)
    if {"source-video-containers","source-dshow-graph"}.intersection(args.case):
        if not args.video_fixtures:
            raise ValueError("--video-fixtures is required for the MOV and MKV comparison")
        for suffix in ("mov","mkv"):
            subprocess.run(quiet+["-i",str(args.video_fixtures/"sdk-video-no-audio.mp4"),"-map","0:v:0",
                "-c:v","copy","-an",str(app/f"sdk-silent.{suffix}")],check=True,timeout=25)
        if args.video_decoder=="dshow" or "source-dshow-graph" in args.case:
            shutil.copyfile(args.video_fixtures/"sdk-video-no-audio.mp4",app/"sdk-silent.mp4")
            subprocess.run(quiet+["-f","lavfi","-i","testsrc2=size=160x96:rate=25:duration=1",
                "-an","-c:v","rawvideo","-pix_fmt","bgr24","-threads","1",str(app/"sdk-dshow-control.avi")],check=True,timeout=25)
    if "source-dshow-h264-avi" in args.case:
        if not args.video_fixtures:
            raise ValueError("--video-fixtures is required for the H.264 AVI comparison")
        subprocess.run(quiet+["-i",str(args.video_fixtures/"sdk-video-no-audio.mp4"),"-map","0:v:0",
            "-c:v","copy","-bsf:v","h264_mp4toannexb","-vtag","H264","-an",str(app/"sdk-silent-h264.avi")],check=True,timeout=25)
    if metadata_fixtures:
        codecs=(("wv","wavpack"),) if "source-metadata-in-place-wavpack" in args.case else (
            (("mp3","libmp3lame"),("ogg","libvorbis")) if "source-metadata-in-place-codecs" in args.case else (("flac","flac"),("wav","pcm_s16le")))
        for suffix,codec in codecs:
            fixture=app/f"sdk-tagged.{suffix}"
            prebuilt=args.decoder_fixtures/fixture.name if args.decoder_fixtures else None
            if prebuilt and prebuilt.is_file():
                shutil.copyfile(prebuilt,fixture)
                continue
            subprocess.run(quiet+["-i",str(app/"source.wav"),"-c:a",codec,
                "-metadata","title=SDK original internal title","-metadata","artist=SDK retained artist",
                str(app/f"sdk-tagged.{suffix}")],check=True,timeout=25)
    if {"source-metadata-codec-flags","source-metadata-codec-paths","source-metadata-mp3-title"}.intersection(args.case):
        for suffix,codec in (("mp3","libmp3lame"),("ogg","libvorbis"),("wav","pcm_s16le")):
            if suffix!="mp3" and "source-metadata-mp3-title" in args.case:
                continue
            fixture=app/f"sdk-tagged.{suffix}"
            prebuilt=args.decoder_fixtures/fixture.name if args.decoder_fixtures else None
            if prebuilt and prebuilt.is_file():
                shutil.copyfile(prebuilt,fixture)
            elif suffix=="wav":
                shutil.copyfile(app/"source.wav",fixture)
            else:
                ffmpeg=os.environ.get("REAWEB_SDK_FFMPEG") or shutil.which("ffmpeg")
                if not ffmpeg:
                    raise RuntimeError("Metadata comparison needs tagged MP3 and Ogg fixtures or FFmpeg")
                subprocess.run([ffmpeg,"-loglevel","error","-nostdin","-i",str(app/"source.wav"),"-c:a",codec,
                    "-metadata","title=SDK original internal title","-metadata","artist=SDK retained artist",
                    str(fixture)],check=True,timeout=25)
            for flag in (0,1):
                shutil.copyfile(fixture,app/f"sdk-bridge-{flag}.{suffix}")
    if {"source-metadata-in-place-padded","source-metadata-codec-paths"}.intersection(args.case):
        def riff_chunk(kind, data):
            return kind+struct.pack("<I",len(data))+data+(b"\0" if len(data)%2 else b"")
        wave_data=(app/"source.wav").read_bytes()
        info=b"INFO"+riff_chunk(b"INAM",b"Reserved title".ljust(1024,b"\0"))
        info+=riff_chunk(b"IART",b"SDK retained artist\0")
        contents=wave_data[8:]+riff_chunk(b"LIST",info)+riff_chunk(b"JUNK",b"\0"*16384)
        (app/"sdk-tagged.wav").write_bytes(b"RIFF"+struct.pack("<I",len(contents))+contents)
        if "source-metadata-codec-paths" in args.case:
            for flag in (0,1):
                shutil.copyfile(app/"sdk-tagged.wav",app/f"sdk-bridge-{flag}.wav")
            shutil.copyfile(app/"sdk-tagged.wav",profile/"outside.wav")
            os.link(profile/"outside.wav",app/"linked.wav")
            shutil.copyfile(app/"sdk-tagged.wav",profile/"outside-single.wav")
    if "source-metadata-in-place-mp3-padding" in args.case:
        fixture=app/"sdk-tagged.mp3"
        subprocess.run(quiet+["-i",str(app/"source.wav"),"-ar","48000","-c:a","libmp3lame","-id3v2_version","3",
            "-metadata","title=SDK original internal title","-metadata","artist=SDK retained artist",str(fixture)],
            check=True,timeout=25)
        data=fixture.read_bytes()
        assert data[:4]==b"ID3\x03" and data[5]==0
        old_size=sum(data[i]<<(7*(9-i)) for i in range(6,10))
        size=old_size+65536
        encoded=bytes((size>>shift)&127 for shift in (21,14,7,0))
        fixture.write_bytes(data[:6]+encoded+data[10:10+old_size]+bytes(65536)+data[10+old_size:])
    if "source-metadata-in-place-flac-padding" in args.case:
        fixture=app/"sdk-tagged.flac"
        subprocess.run(quiet+["-i",str(app/"source.wav"),"-ar","48000","-c:a","flac",
            "-metadata","title=SDK original internal title","-metadata","artist=SDK retained artist",str(fixture)],
            check=True,timeout=25)
        data=fixture.read_bytes()
        assert data[:4]==b"fLaC"
        offset=4
        blocks=[]
        while True:
            tag=data[offset]
            size=int.from_bytes(data[offset+1:offset+4],"big")
            end=offset+4+size
            if tag&127!=1:
                blocks.append(bytes([tag&127])+data[offset+1:end])
            offset=end
            if tag&128:
                break
        padding=65536
        blocks.append(bytes([129])+padding.to_bytes(3,"big")+bytes(padding))
        fixture.write_bytes(b"fLaC"+b"".join(blocks)+data[offset:])
    if {"source-named-formats","older-midi-second-slot"}.intersection(args.case):
        events=bytearray()
        for kind,value in ((3,b"Named karaoke track"),(1,b"@TKaraoke title"),(5,b"Karaoke lyric")):
            events+=bytes((0,255,kind,len(value)))+value
        events+=b"\x00\x90\x3c\x64\x83\x60\x80\x3c\x00\x00\xff\x2f\x00"
        midi=b"MThd"+struct.pack(">IHHH",6,0,1,480)+b"MTrk"+struct.pack(">I",len(events))+events
        (app/"sdk-named.kar").write_bytes(midi)
        (app/"sdk-named.mid").write_bytes(midi)
    if "source-named-formats" in args.case:
        (app/"sdk-named.musicxml").write_text('''<?xml version="1.0" encoding="UTF-8"?>
<score-partwise version="3.1"><work><work-title>Named score</work-title></work>
<part-list><score-part id="P1"><part-name>Named clarinet part</part-name></score-part></part-list>
<part id="P1"><measure number="1"><attributes><divisions>480</divisions>
<key><fifths>0</fifths></key><time><beats>4</beats><beat-type>4</beat-type></time>
<clef><sign>G</sign><line>2</line></clef><transpose><chromatic>-2</chromatic></transpose></attributes>
<note><pitch><step>C</step><octave>4</octave></pitch><duration>1920</duration><type>whole</type>
<lyric number="1"><syllabic>single</syllabic><text>Score lyric</text></lyric></note></measure></part></score-partwise>
''',encoding="utf-8")
    if {"notation-layout-sdk","notation-layout-source","notation-outputs-sdk","notation-outputs-bridge"}.intersection(args.case):
        def notation_score(keys, clefs):
            parts = ['<?xml version="1.0" encoding="UTF-8"?><score-partwise version="3.1">',
                     '<part-list><score-part id="P1"><part-name>Notation fixture</part-name></score-part></part-list><part id="P1">']
            for index, fifths in enumerate(keys, 1):
                parts.append(f'<measure number="{index}"><attributes>')
                if index == 1:
                    parts.append('<divisions>480</divisions>')
                parts.append(f'<key><fifths>{fifths}</fifths><mode>{"minor" if index%2==0 else "major"}</mode></key>')
                if index == 1:
                    parts.append('<time><beats>4</beats><beat-type>4</beat-type></time><staves>2</staves>')
                    for staff,(sign,line,octave) in enumerate(clefs,1):
                        parts.append(f'<clef number="{staff}"><sign>{sign}</sign><line>{line}</line>')
                        if octave:
                            parts.append(f'<clef-octave-change>{octave}</clef-octave-change>')
                        parts.append('</clef>')
                parts.append('</attributes>')
                for staff,octave in ((1,5),(2,3)):
                    if staff == 2:
                        parts.append('<backup><duration>1920</duration></backup>')
                    parts.append(f'<note><pitch><step>C</step><octave>{octave}</octave></pitch><duration>1920</duration>'
                                 f'<voice>{staff}</voice><type>whole</type><staff>{staff}</staff></note>')
                parts.append('</measure>')
            parts.append('</part></score-partwise>')
            return '\n'.join(parts)
        (app/"sdk-notation.musicxml").write_text(notation_score([2,-3,4,0],[("G",2,0),("F",4,0)]),encoding="utf-8")
        (app/"sdk-notation-variant.musicxml").write_text(notation_score([0,1,-2,3,-4,5,-6,7,-7,0],
             [("C",3,0),("F",4,-1)]),encoding="utf-8")
    if "audio-cache-minima" in args.case:
        subprocess.run(quiet+["-f","lavfi","-i","sine=f=733:r=96000:d=2","-c:a","flac","-sample_fmt","s32",
            str(app/"sdk-spectral-96k.flac")],check=True,timeout=25)
    if "source-video-h264" in args.case:
        without_audio = app/"sdk-video-no-audio.mp4"
        with_audio = app/"sdk-video-with-audio.mp4"
        if args.video_fixtures:
            for path in (without_audio,with_audio):
                shutil.copyfile(args.video_fixtures/path.name,path)
        else:
            subprocess.run(quiet+["-f","lavfi","-i","testsrc2=size=160x96:rate=25:duration=1",
                "-an","-c:v","libx264","-pix_fmt","yuv420p","-profile:v","baseline",
                "-movflags","+faststart",str(without_audio)],check=True,timeout=25)
            subprocess.run(quiet+["-i",str(without_audio),"-f","lavfi","-i","anullsrc=r=48000:cl=stereo",
                "-map","0:v:0","-map","1:a:0","-c:v","copy","-c:a","aac","-t","1",
                "-movflags","+faststart",str(with_audio)],check=True,timeout=25)
    if "source-video-aac-peaks" in args.case:
        if not args.video_fixtures:
            raise ValueError("--video-fixtures is required for the H.264/AAC peak comparison")
        filename = "sdk-video-audio-tone.mp4"
        shutil.copyfile(args.video_fixtures/filename, app/filename)
    if any(n.startswith(("windows-audit-borrowed-video-peaks", "windows-audit-bound-video-")) for n in args.case):
        if not args.video_fixtures:
            raise ValueError("--video-fixtures is required for the borrowed video peak comparison")
        for filename in ("sdk-video-audio-tone.mp4", "sdk-video-no-audio.mp4"):
            shutil.copyfile(args.video_fixtures/filename, app/filename)
    if audio_fixtures:
        for suffix, codec in (("mp3","libmp3lame"),("ogg","libvorbis"),("flac","flac"),("aiff","pcm_s16be")):
            filename=f"sdk-decoder.{suffix}"
            if args.decoder_fixtures:
                shutil.copyfile(args.decoder_fixtures/filename,app/filename)
            else:
                subprocess.run(quiet+["-f","lavfi","-i","sine=f=500:r=48000:d=1","-c:a",codec,
                    str(app/filename)],check=True,timeout=25)
    if wavpack_peaks:
        filename="sdk-decoder.wv"
        if args.decoder_fixtures:
            shutil.copyfile(args.decoder_fixtures/filename,app/filename)
        else:
            subprocess.run(quiet+["-f","lavfi","-i","sine=f=500:r=48000:d=1","-c:a","wavpack",
                str(app/filename)],check=True,timeout=25)
        for mode in ([args.mode] if args.mode else ["call","run"]):
            for peer in ("direct","bridge"):
                shutil.copyfile(app/filename,app/f"sdk-peaks-wavpack-{mode}-{peer}.wv")
    if "source-video-flags" in args.case:
        def avi_chunk(tag, payload):
            return tag+struct.pack("<I",len(payload))+payload+(b"\0" if len(payload)&1 else b"")
        width, height, frames = 32, 16, 16
        frame = bytes((20,80,140))*(width*height)
        avih=struct.pack("<14I",40000,len(frame)*25,0,0x10,frames,0,1,len(frame),width,height,0,0,0,0)
        strh=struct.pack("<4s4sIHH8I4h",b"vids",b"DIB ",0,0,0,0,1,25,0,frames,len(frame),0xffffffff,0,0,0,width,height)
        strf=struct.pack("<IiiHHIIiiII",40,width,height,1,24,0,len(frame),0,0,0,0)
        media=avi_chunk(b"00db",frame)
        index=b"".join(struct.pack("<4sIII",b"00db",0x10,4+i*len(media),len(frame)) for i in range(frames))
        parts=(avi_chunk(b"LIST",b"hdrl"+avi_chunk(b"avih",avih)+
                         avi_chunk(b"LIST",b"strl"+avi_chunk(b"strh",strh)+avi_chunk(b"strf",strf)))+
               avi_chunk(b"LIST",b"movi"+media*frames)+avi_chunk(b"idx1",index))
        (app/"silent-source.avi").write_bytes(avi_chunk(b"RIFF",b"AVI "+parts))
    if {"peak-wide-formats","peak-format-ceiling"}.intersection(args.case):
        ceiling = "peak-format-ceiling" in args.case
        wide_rate, wide_channels = (768000,64) if ceiling else (384000,12)
        block = (b"\x00\x20" * wide_channels + b"\x00\xe0" * wide_channels) * (wide_rate // (32 if ceiling else 8))
        for factory in ("PeakBuild_Create", "PeakBuild_CreateEx"):
            for mode in ("call", "run"):
                with wave.open(str(app / f"peak-wide-{factory}-{mode}.wav"), "wb") as output:
                    output.setparams((wide_channels, 2, wide_rate, 0, "NONE", "not compressed"))
                    output.writeframes(block)
    title = b"SDK WAV fixture\x00"
    info = b"INFOINAM" + struct.pack("<I", len(title)) + title + b"\x00"*(len(title)%2)
    chunk = b"LIST" + struct.pack("<I",len(info)) + info
    if "source-metadata-cues" in args.case:
        cue = struct.pack("<III4sIII",1,7,6000,b"data",0,0,6000)
        label = struct.pack("<I",7) + b"Private cue\0"
        associated = b"adtl" + b"labl" + struct.pack("<I",len(label)) + label
        chunk += b"cue " + struct.pack("<I",len(cue)) + cue
        chunk += b"LIST" + struct.pack("<I",len(associated)) + associated
    wav = wav_path.read_bytes()
    wav_path.write_bytes(wav[:4] + struct.pack("<I",len(wav)+len(chunk)-8) + wav[8:] + chunk)
    if "windows-audit-evidence-binary-metadata" in args.case:
        import base64
        image = base64.b64decode(
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jA2kAAAAASUVORK5CYII=")
        payloads = [(b"APIC", b"\x00image/png\x00\x03\x00" + image),
                    (b"GEOB", b"\x00application/octet-stream\x00object.bin\x00SDK fixture\x00\x01\x02\x00\xff"),
                    (b"PRIV", b"example.invalid/sdk\x00\x00\x02\xff"),
                    (b"MCDI", bytes.fromhex("0014010100140000000000aa00001ab0")),
                    (b"UFID", b"example.invalid/sdk\x00\x01\xff\x03")]
        frames = b"".join(key + struct.pack(">I",len(data)) + b"\x00\x00" + data for key,data in payloads)
        size = bytes((len(frames)>>n)&0x7f for n in (21,14,7,0))
        tag = b"ID3\x03\x00\x00" + size + frames
        tagged = wav_path.read_bytes()[8:] + b"id3 " + struct.pack("<I",len(tag)) + tag + b"\x00"*(len(tag)%2)
        (app/"sdk-audit-cover.wav").write_bytes(b"RIFF" + struct.pack("<I",len(tagged)) + tagged)
    if "audio-input-activity" in args.case and args.wasapi_loopback is not None:
        tone = b"".join(struct.pack("<hh",sample,sample) for sample in
                        (round(516*math.sin(2*math.pi*index/100)) for index in range(48000)))
        with wave.open(str(app/"loopback-tone.wav"),"wb") as source:
            source.setparams((2,2,48000,48000,"NONE",""))
            source.writeframes(tone)
    if {"reduce_open_files", "reduce_open_files-incremental", "windows-audit-params-reduce_open_files",
        "windows-audit-params-reduce_open_files-count"}.intersection(args.case):
        with wave.open(str(app/"streamed.wav"),"wb") as source:
            source.setparams((1,2,48000,1440000,"NONE",""))
            source.writeframes(b"\x00\x20"*1440000)
    if {"GetTempoMatchPlayRate", "source-tempo-info", "windows-audit-params-GetTempoMatchPlayRate"}.intersection(args.case):
        acid = struct.pack("<IHHfIHHf",4,60,0,0.,1,4,4,120.)
        loop = b"acid" + struct.pack("<I",len(acid)) + acid
        (app/"tempo-loop.wav").write_bytes(wav[:4]+struct.pack("<I",len(wav)+len(loop)-8)+wav[8:]+loop)
        if "windows-audit-params-GetTempoMatchPlayRate" in args.case:
            shutil.copyfile(app/"tempo-loop.wav", app/"source.wav")
    if {"source-media-explorer-tempo","source-media-explorer-loopback"}.intersection(args.case):
        frames=bytearray(4*48000*2)
        frequency=3600 if "source-media-explorer-loopback" in args.case else 1000
        for beat in range(8):
            offset=beat*24000*2
            frames[offset:offset+2400*2]=b"".join(
                struct.pack("<h",round(16000*math.sin(2*math.pi*frequency*i/48000))) for i in range(2400))
        path=app/"sdk-explorer-pulses.wav"
        with wave.open(str(path),"wb") as output:
            output.setparams((1,2,48000,0,"NONE",""))
            output.writeframes(frames)
        contents=path.read_bytes()
        acid=struct.pack("<IHHfIHHf",4,60,0,0.,8,4,4,120.)
        loop=b"acid"+struct.pack("<I",len(acid))+acid
        path.write_bytes(contents[:4]+struct.pack("<I",len(contents)+len(loop)-8)+contents[8:]+loop)
    if {"source-extra-queries", "source-midi-position"}.intersection(args.case):
        conductor = bytes.fromhex("00 ff 51 03 07 a1 20 00 ff 58 04 03 02 18 08 "
                                  "83 60 ff 51 03 06 1a 80 83 60 ff 2f 00")
        notes = (b"\x00\xff\x03\x0aSDK melody" +
                 bytes.fromhex("00 90 3c 64 81 70 80 3c 00 00 90 4c 64 81 70 80 4c 00 83 60 ff 2f 00"))
        (app/"source-tempo.mid").write_bytes(b"MThd"+struct.pack(">IHHH",6,1,2,480)+
            b"".join(b"MTrk"+struct.pack(">I",len(track))+track for track in (conductor,notes)))
    if {"source-midi-preview-context-trace","source-midi-audition-file","source-midi-tempo-file-context","source-midi-preview-native-clock","source-midi-file-stop",
        "source-midi-staged-file","source-midi-file-block","source-midi-file-embed-direct","source-midi-file-embed-bridge",
        "source-midi-write-split-file","source-midi-watch-file","source-midi-paired-maps","source-midi-clock-offset",
        "source-midi-submit-file",
        "source-midi-preview-paired","source-midi-preview-project-binding","source-media-explorer-midi-clock","source-media-explorer-midi-late"}.intersection(args.case):
        events=bytes.fromhex("00 ff 51 03 0a 2c 2b 3c 90 41 60 78 80 41 00 "
                             "82 68 90 42 60 78 80 42 00 82 2c ff 51 03 06 1a 80 "
                             "3c 90 43 60 78 80 43 00 82 68 90 44 60 78 80 44 00 82 2c ff 2f 00")
        (app/"sdk-recording-tempo.mid").write_bytes(b"MThd"+struct.pack(">IHHH",6,0,1,480)+
            b"MTrk"+struct.pack(">I",len(events))+events)
    if "simple-extensible-wav" in args.case:
        suffix=bytes.fromhex("00 00 10 00 80 00 00 aa 00 38 9b 71")
        for name, subtype, valid, mask, pair in (
            ("pcm",1,24,3,struct.pack("<ii",1<<29,-(1<<30))),
            ("float",3,32,3,struct.pack("<ff",.625,-.75)),
            ("pad",1,24,3,struct.pack("<ii",(1<<29)|1,-(1<<30))),
            ("mask",1,24,1,struct.pack("<ii",1<<29,-(1<<30))),
            ("subtype",6,32,3,struct.pack("<ff",.625,-.75))):
            fmt=struct.pack("<HHIIHHHHII",0xfffe,2,48000,384000,8,32,22,valid,mask,subtype)+suffix
            samples=pair*12000
            body=b"WAVEfmt "+struct.pack("<I",len(fmt))+fmt+b"data"+struct.pack("<I",len(samples))+samples
            (app/f"extensible-{name}.wav").write_bytes(b"RIFF"+struct.pack("<I",len(body))+body)
    if {"windows-audit-params-EnumerateFiles", "windows-audit-params-EnumerateSubdirectories", "windows-audit-params-file_exists",
        "windows-audit-paths", "windows-audit-png", "windows-audit-png-pair-file", "windows-audit-media-reader",
        "windows-audit-sdk-image", "windows-audit-sdk-image-scoped"}.intersection(args.case):
        import zlib
        folder = app / "sdk-332"
        folder.mkdir()
        (folder / "nested").mkdir()
        (folder / "entry.txt").write_text("isolated fixture", encoding="utf-8")
        shutil.copyfile(app / "source.wav", folder / "probe.wav")
        def png_chunk(tag, payload):
            return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload))
        (folder / "probe.png").write_bytes(b"\x89PNG\r\n\x1a\n" +
            png_chunk(b"IHDR", struct.pack(">2I5B", 1, 1, 8, 2, 0, 0, 0)) +
            png_chunk(b"IDAT", zlib.compress(bytes([0, 255, 0, 0]))) + png_chunk(b"IEND", b""))
        events = bytes.fromhex("00 90 3C 64 83 60 80 3C 00 00 FF 2F 00")
        (folder / "probe.mid").write_bytes(b"MThd" + struct.pack(">IHHH", 6, 0, 1, 480) +
                                           b"MTrk" + struct.pack(">I", len(events)) + events)
    if {"windows-audit-sdk-midisupport", "windows-audit-evidence-tracktext-layouts"}.intersection(args.case):
        import base64
        (app / "sdk175-colormap.png").write_bytes(base64.b64decode(
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jA2kAAAAASUVORK5CYII="))
        for suffix in ("track", "default"):
            (app / f"sdk175-{suffix}.reabank").write_text("Bank 0 0 SDK175\n0 Test program\n",encoding="utf-8")
    if "windows-audit-load-save-context" in args.case:
        (app / "sdk-332-context.txt").touch()
    if {"windows-audit-sdk-active-save", "windows-audit-evidence-active-load"}.intersection(args.case):
        (app / "sdk-save-callbacks.txt").touch()
    if "windows-audit-sdk-custom-context-use" in args.case:
        (app / "sdk-named-section.txt").touch()
    if {"windows-audit-sdk-render-context","windows-audit-sdk-script-context", "windows-audit-evidence-render-sink-context",
        "windows-audit-evidence-render-section-diagnostic"}.intersection(args.case):
        (app / "sdk-audit-diagnostic.txt").touch()
    if "windows-audit-sdk-render-context" in args.case:
        (app / "sdk-extended-render-sink.txt").touch()
    if args.config_candidates:
        shutil.copyfile(args.config_candidates, app / "sdk-config-candidates.txt")
    if args.config_layouts:
        shutil.copyfile(args.config_layouts, app / "sdk-config-layouts.txt")
    settings = {"cases":args.case, "directory":str(app), "surface":bool(args.surface), "observeUI":args.observe_ui,
                "mode":args.mode, "platform":sys.platform,
                "audioLoopback":args.wasapi_loopback is not None or args.coreaudio_loopback}
    if args.cpp_setup:
        settings["cppSetup"] = True
    if args.midi_drag_point:
        settings["midiDragPoint"] = args.midi_drag_point
    if args.video_decoder:
        settings["videoDecoder"]=args.video_decoder
    if args.midi_page_input:
        settings["midiPageInput"] = args.midi_page_input
    if record_input:
        settings["midiRecordInput"] = record_input
    if args.midi_record_blocks:
        shutil.copyfile(args.midi_record_blocks,app/"sdk-recorded-blocks.txt")
    elif "source-midi-replacement-latency-paired" in (args.case or []):
        fixture = "macos" if sys.platform == "darwin" else "linux"
        shutil.copyfile(Path(__file__).with_name("fixtures") / f"native_midi_replacement_{fixture}.json",
                        app / "sdk-recorded-blocks.txt")
    if args.slice_tempo_sample:
        shutil.copyfile(args.slice_tempo_sample,app/"sdk-clock.rx2")
    if args.lang_pack:
        settings["langPack"]=args.lang_pack.name
    if osc_port:
        settings["oscPatternFixture"]=True
    if args.midi_loopback:
        settings["midiLoopback"] = True
        settings["midiOutput"] = args.midi_output_index
        settings["jackMidi"] = args.jack_fixture==0
        settings["midiEnableOnDemand"] = args.midi_enable_on_demand
        if args.midi_destination_ready:
            settings["midiDestination"] = json.loads(args.midi_destination_ready.read_bytes())
        if args.midi_enable_on_demand:
            (app/"sdk-midi-config-enabled.txt").write_text(f"{args.midi_output_index}\n")
    if {"source-slice-position-confirmation-controls","source-slice-position-rate-controls","source-slice-tempo-marker-rate-seek","source-slice-tempo-marker-single-block","source-slice-tempo-marker-explicit-control","source-slice-tempo-marker-audio-compare","source-slice-tempo-marker-audio-envelope","source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave","source-slice-source-position-native","source-midi-show-owned-preview","source-midi-show-retained-preview","source-midi-show-completed-preview","source-midi-show-background-completion","source-midi-show-stop-completion-race","source-midi-show-concurrent-documents","source-midi-show-project-invalidation","source-midi-show-background-close","source-midi-show-retained-close"}.intersection(args.case):
        settings["rexVerificationBlockSize"] = args.wasapi_buffer_size
    if args.targets:
        settings["targets"] = json.loads(args.targets.read_bytes())
    seed_theme = args.seed / "ColorThemes/Default_7.0.ReaperThemeZip"
    icon_overlay = any(name.startswith("windows-audit-icon-positive-overlay-") for name in args.case)
    icon_background = any(name.startswith("windows-audit-icon-background-") for name in args.case)
    theme_open = any(name.removeprefix("windows-audit-params-") == "OpenColorThemeFile" for name in args.case)
    if seed_theme.is_file() and (icon_overlay or icon_background or theme_open or any(name.startswith(("ThemeLayout_", "windows-audit-params-ThemeLayout_")) or name=="SetThemeColor" for name in args.case)):
        shutil.copy2(seed_theme,app / "sdk-default.ReaperThemeZip")
        if {"windows-audit-params-ThemeLayout_GetParameter", "windows-audit-params-ThemeLayout_SetParameter"}.intersection(args.case):
            from zipfile import ZipFile
            layouts=profile / "ColorThemes"
            with ZipFile(seed_theme) as theme:
                for entry in ("Default_7.0_unpacked.ReaperTheme", "Default_7.0_unpacked/rtconfig.txt"):
                    theme.extract(entry,layouts)
        other_theme = args.seed / "ColorThemes/Default_6.0.ReaperThemeZip"
        if other_theme.is_file() and (icon_overlay or icon_background or theme_open):
            shutil.copy2(other_theme,app / "sdk-other.ReaperThemeZip")
        if other_theme.is_file() and any(name.startswith("windows-audit-icon-background-populated-") for name in args.case):
            from zipfile import ZIP_DEFLATED, ZipFile
            with ZipFile(other_theme) as source, ZipFile(app / "sdk-populated.ReaperThemeZip","w",ZIP_DEFLATED) as target:
                entries = source.namelist()
                status = next(name for name in entries if name.endswith("/transport_status_bg.png") and name.count("/")==1)
                root = status.rsplit("/",1)[0]
                backgrounds = {f"{root}/{key}.png": source.read(status) for key in (
                    "tab_up","tab_up_sel","tab_down","tab_down_sel","transport_edit_bg")}
                if any(name.startswith("windows-audit-icon-background-populated-master-send") for name in args.case):
                    arrows = source.read(f"{root}/mcp_sendlist_arrows.png")
                    backgrounds[f"{root}/mcp_master_sendlist_arrows.png"] = arrows
                    backgrounds[f"{root}/mcp_master_sendlist_knob.png"] = source.read(f"{root}/mcp_sendlist_meter.png")
                for name in entries:
                    if name not in backgrounds:
                        target.writestr(name,source.read(name))
                for name, image in backgrounds.items():
                    target.writestr(name,image)
    prompts = []
    can_answer = sys.platform == "win32" or args.observe_ui
    if can_answer and "midi-source-native-save-actions" in args.case:
        picker="Save project as (ReaWebAPI)"
        error="ReaWebAPI project save"
        prefix="file:" if sys.platform=="linux" else ""
        prompts.extend([(picker,None,2),(picker,None,1,prefix+str(app/"sdk-action-existing.rpp")),
                        (error,None,7),(picker,None,2),(picker,None,1,prefix+str(app/"sdk-action-refused.rpp")),
                        (error,None,1),(error,None,1),(picker,None,1,prefix+str(app/"sdk-action-save-as.rpp"))])
    if sys.platform in ("darwin", "linux") and can_answer and "midi-source-save-as-callbacks" in args.case:
        prompts.append(("Save Project",None,1,"file:"+str(app/"sdk-save-as.rpp")))
    if args.save_runtime_control:
        prompts.append(("Save Project",None,1,str(app/"sdk-runtime-save-as.rpp")))
    if can_answer and "guarded-process" in args.case:
        command = f"/bin/echo REAWEB_FOCUS_{profile.name}"
        if sys.platform == "win32":
            command = '"' + str(Path(os.environ["SystemRoot"])/"System32/cmd.exe") + '" /d /c echo REAWEB_FOCUS_' + profile.name
        settings["commands"] = [f"{command}_{timeout}" for timeout in (0,3000)]
        prompts += [("ReaWebAPI","Run command line?\n\n"+json.dumps(text),6)
                    for _ in range(1 if args.mode else 2) for text in settings["commands"]]
    edges = {kind for kind in ("timeout", "missing")
             if "windows-audit-evidence-process-edge" in args.case or f"windows-audit-evidence-process-{kind}" in args.case}
    if can_answer and edges:
        script = app / "sdk-audit-process-slow.py"
        script.write_text("import time\ntime.sleep(2)\nprint('REAWEB_SLOW_PROCESS_DONE')\n", encoding="utf-8")
        settings["processEdges"] = {
            "timeout": f'"{sys.executable}" -I "{script}"',
            "missing": f'"{app / "sdk-audit-missing.exe"}"',
        }
        for kind, command in settings["processEdges"].items():
            (app / f"sdk-audit-process-{kind}.txt").write_text(command, encoding="utf-8")
        prompts.extend(("ReaWebAPI","Run command line?\n\n"+json.dumps(command),6)
                       for _ in range(1 if args.mode else 2) for kind, command in settings["processEdges"].items()
                       if kind in edges for _attempt in range(2 if sys.platform=="linux" and kind=="missing" else 1))
    if can_answer and "guarded-process-async" in args.case:
        if sys.platform != "win32":
            writer = app / "sdk-async-writer.py"
            writer.write_text("import sys\nfrom pathlib import Path\nPath(sys.argv[1]).write_text(sys.argv[2], encoding='utf-8')\n",
                              encoding="utf-8")
        else:
            shell = Path(os.environ["SystemRoot"]) / "System32/cmd.exe"
        settings["asyncCommands"] = {}
        for mode in ((args.mode,) if args.mode else ("call", "run")):
            commands = settings["asyncCommands"][mode] = []
            for index in (1,2):
                file = f"async-{mode}-{index}.txt"
                token = f"REAWEB_ASYNC_{mode}_{index}"
                if sys.platform != "win32":
                    command = f'"/usr/bin/python3" "{writer}" "{app/file}" {token}'
                else:
                    command = f'"{shell}" /d /c echo {token}>"{app/file}"'
                commands.append(dict(command=command,file=file,token=token))
                prompts.append(("ReaWebAPI","Run command line?\n\n"+json.dumps(command),6))
    if can_answer and "guarded-script" in args.case:
        scripts = [app / "sdk-fixture-a.lua",app / "sdk-fixture-b.lua"]
        for script in scripts:
            script.write_text("return 'isolated SDK fixture'\n")
        settings["scripts"] = [str(script) for script in scripts]
        prompts += [("ReaWebAPI",f"{action} ReaScript?\n\n"+json.dumps(str(script)),6)
                    for _ in range(1 if args.mode else 2) for action in ("Add","Remove") for script in scripts]
    if can_answer and "windows-audit-script-midi" in args.case:
        (app/"sdk-midi-direct.lua").write_text("return 0\n")
        for mode in ((args.mode,) if args.mode else ("call","run")):
            script=app/f"sdk-midi-{mode}.lua"
            script.write_text("return 0\n")
            for action in ("Add","Remove"):
                prompts.append(("ReaWebAPI",f"{action} ReaScript?\n\n"+json.dumps(script.as_posix()),6))
    if {"windows-audit-menu-context", "windows-audit-dock-preference-read",
        "windows-audit-sdk-custom-context-use"}.intersection(args.case):
        entry=app/"index.html"
        settings["menuPrefixes"]=["ReaWebNative_"+hashlib.sha256(path.encode()).hexdigest()
                                  for path in {str(entry),entry.as_posix()}]
    if can_answer and "modal-file-cancel" in args.case:
        titles = [f"{profile.name} file mode {mode}" for mode in range(4)] + [f"{profile.name} legacy file"]
        settings["fileTitles"] = titles
        prompts += [(title,None,2) for _ in range(1 if args.mode else 2) for title in titles]
    labels = ("save","open","multiple","directory","legacy")
    file_modes = [label for label in labels if "modal-file-select-"+label in args.case]
    if file_modes and (sys.platform=="win32" or sys.platform=="darwin" and args.mac_file_panel_helper and can_answer
                       or sys.platform=="linux" and can_answer and args.surface):
        paths = (args.mode,) if args.mode else ("call","run")
        titles = {path:[f"{profile.name} {path} select {label}" for label in labels] for path in paths}
        first, second, new = (app/name for name in ("select-a.txt","select-b.txt","select-new.txt"))
        folder = app/"select-folder"
        folder.mkdir()
        first.write_text("first\n")
        second.write_text("second\n")
        expected = [[str(new)],[str(first)],[str(first),str(second)],[str(folder)],[str(first)]]
        values = [str(new),str(first),f'"{first}" "{second}"',str(folder),str(first)]
        initial = None
        if sys.platform == "darwin":
            container = app/"file-selection"
            directories = [container/label for label in labels]
            for path in directories:
                path.mkdir(parents=True)
            first = directories[1]/"select-a.txt"
            first.write_text("first\n")
            multiple = [directories[2]/name for name in ("select-a.txt","select-b.txt")]
            for index,path in enumerate(multiple):
                path.write_text(f"{index}\n")
            legacy = directories[4]/"select-legacy.txt"
            legacy.write_text("legacy\n")
            folder = directories[3]/"select-folder"
            folder.mkdir()
            new = directories[0]/"select-new.txt"
            expected = [[str(new)],[str(first)],[str(path) for path in multiple],[str(folder)],[str(legacy)]]
            initial = [str(new), str(first), str(multiple[0]), str(folder)+"/", str(legacy)]
            values = ["select-new.txt","open","multiple","directory","open"]
        linux_direct = sys.platform == "linux"
        if linux_direct:
            initial = [str(app),str(app),str(app)+"/",str(folder)+"/",str(app/"source.wav")]
            expected[3] = [str(folder)+"/"]
            values = ["file:"+str(new),"file:"+str(first),"file-multiple:select-a.txt|select-b.txt","file:","file:"+str(first)]
        settings["fileSelection"] = dict(titles=titles,expected=expected,initial=initial,direct=linux_direct)
        for label in file_modes:
            index = labels.index(label)
            for path in paths:
                prompts.append((titles[path][index],None,1,values[index]))
                if linux_direct:
                    prompts.append((f"SDK direct file selection {index}",None,1,values[index]))
    if can_answer and "modal-message" in args.case:
        settings["messageTitle"] = f"{profile.name} message"
        prompts += [(settings["messageTitle"],None,1)]*(1 if args.mode else 2)
    if sys.platform == "win32" and "windows-audit-message-modes" in args.case:
        replies = (1, 2, 4, 7, 7, 4)
        settings["messageCases"] = [
            (api, kind, replies[kind], f"{profile.name} {api} {kind}")
            for api, kinds in (("MB", range(1, 6)), ("ShowMessageBox", range(6)))
            for kind in kinds
        ]
        prompts += [(title, None, reply) for _ in range(1 if args.mode else 2)
                    for _, _, reply, title in settings["messageCases"]]
    for api, variants in (("GetUserFileName", range(4)), ("GetUserFileNameForRead", (4,))):
        if args.observe_ui and "windows-audit-params-"+api in args.case:
            prompts += [(f"SDK {kind} choose {index}", None, 2)
                        for _ in range(1 if args.mode else 2) for index in variants for kind in ("C++", "bridge")]
    if args.observe_ui and {"windows-audit-params-MB", "windows-audit-params-ShowMessageBox"}.intersection(args.case):
        prompts += [(f"SDK message {side}", None, reply)
                    for _ in range(1 if args.mode else 2) for reply in (1, 2, 7, 7, 2, 4)
                    for side in ("reference", "bridge")]
    if args.observe_ui and "windows-audit-params-Main_SaveProject-cancel" in args.case:
        prompts += [("Save Project", None, 2)] * (2 if args.mode else 4)
    if args.observe_ui and "windows-audit-params-GetUserInputs" in args.case:
        prompts += [(f"SDK {kind} input fields", None, reply)
                    for _ in range(1 if args.mode else 2) for reply in (1, 2) for kind in ("C++", "bridge")]
    if sys.platform == "win32" and "windows-audit-input-dialog" in args.case:
        settings["inputDialogTitle"] = f"{profile.name} input fields"
        prompts += [(settings["inputDialogTitle"], None, reply)
                    for _ in range(1 if args.mode else 2) for reply in (1, 2)]
    if sys.platform == "win32" and "windows-audit-force-save-as" in args.case:
        prompts += [("Save Project", None, 1, str(app / f"sdk-332-save-{mode}.rpp"), f"windows-audit-force-save-as {mode}")
                    for mode in ([args.mode] if args.mode else ["call", "run"])]
    (app / "settings.js").write_text("export default "+json.dumps(settings)+";\n")
    title = "<title>REAPER 手柄验收</title>" if "joystick-physical" in args.case else ""
    (app / "index.html").write_text(
        '<meta charset="utf-8">' + title + '<script type="module" src="./cases.js"></script>', encoding="utf-8")
    if "source-midi-show-retained-close" in args.case:
        (app/"retained-preview-child.html").write_text("""<script type="module">
const native = reaper.native;
const source = await native.run('return PCM_Source_CreateFromType("REAWEB_SHOW_RETAIN")');
const list = await native.run('return MIDI_eventlist_Create()');
await native.run('return method(input, "AddItem", {frameOffset: 0, bytes: [144, 69, 96]})', list);
const started = await native.run('return method(input.source, "Extended", 0x10009, input.list)', {source, list});
if (started.returnValue !== 1) throw new Error("The retained preview did not start");
await native.release(list);
await reaper.fs.writeText('sdk-retained-child.txt','ready',{overwrite:true});
while ((await reaper.fs.readText('sdk-retained-child.txt').catch(()=>'')) !== 'close')
  await new Promise(resolve=>setTimeout(resolve,30));
await reaper.window.close();
</script>""", encoding="utf-8")
    if {"source-midi-clap-drain","source-midi-clap-external-release","source-midi-clap-managed-release",
        "source-midi-clap-managed-batch","source-midi-clap-provider-voices"}.intersection(args.case):
        (app/"chase-lifecycle.html").write_text("""<script type="module">
const lease=await reaper.fs.readText('sdk-chase-lease.json').then(JSON.parse).catch(()=>null);
const handle=lease&&await reaper.native.run('return method(GetTrack(0, 1), "ManageMidiNoteRelease", input)',lease.descriptor??lease);
await reaper.fs.writeText('sdk-chase-child.txt','ready',{overwrite:true});
let last=0;
while ((await reaper.fs.readText('sdk-chase-child.txt').catch(()=>''))!=='close') {
  const cmd=lease?.entry&&await reaper.fs.readText('sdk-chase-child-command.json').then(JSON.parse).catch(()=>null);
  if(cmd?.id>last) {
    last=cmd.id;
    const args=[handle,cmd.method,cmd.fields];
    const response={id:cmd.id};
    try {
      response.result=await reaper.native.run(lease.entry==='call'?'return method(...input)':'return globalThis.method(...input)',args);
    } catch(error) {response.error=error.code||error.message;}
    await reaper.fs.writeText('sdk-chase-child-result.json',JSON.stringify(response),{overwrite:true});
  }
  await new Promise(resolve=>setTimeout(resolve,30));
}
await reaper.fs.writeText('sdk-chase-child.txt','closing',{overwrite:true});
await reaper.window.close();
</script>""")
    if {"source-midi-show-background-close","source-midi-show-concurrent-documents"}.intersection(args.case):
        (app/"audition-close.html").write_text("""<script type="module">
const {run,release}=reaper.native;
const mode=await reaper.fs.readText('sdk-audition-entry.txt');
const code=mode==='call'?'return method(...input)':'return globalThis.method(...input)';
const source=await run('return PCM_Source_CreateFromType("REAWEB_SHOW_COMPLETE")');
const list=await run('return MIDI_eventlist_Create()');
await run(code,[list,'AddItem',{frameOffset:0,bytes:[144,69,96]}]);
const started=await run(code,[source,'Extended',0x10009,list]);
await release(list);
await reaper.fs.writeText('sdk-audition-child.txt',started.returnValue===1?'armed':'failed',{overwrite:true});
while ((await reaper.fs.readText('sdk-audition-stop.txt').catch(()=>''))!=='close')
  await new Promise(resolve=>setTimeout(resolve,15));
await reaper.window.close();
</script>""", encoding="utf-8")
    if "source-midi-clap-cross-track-contend" in args.case:
        (app/"handoff-contender.html").write_text("""<script type="module">
let last=0;
for (;;) {
  const cmd=await reaper.fs.readText('sdk-handoff-command.json').then(JSON.parse).catch(()=>null);
  if(cmd?.seq>last) {
    last=cmd.seq;
    const response={seq:last};
    try {
      if(cmd.fields) {
        const code=cmd.entry==='call'?'return method(...input)':'return globalThis.method(...input)';
        const track=await reaper.native.run('return GetTrack(0, 2)');
        const route=await reaper.native.run(code,[track,'ManageMidiNoteRelease',cmd.fields]);
        response.generation=(await reaper.native.read(route)).generation;
      } else response.code='closed';
    } catch(error) {response.code=error.code||error.message;}
    await reaper.fs.writeText('sdk-handoff-response.json',JSON.stringify(response),{overwrite:true});
    if(!cmd.fields) break;
  }
  await new Promise(resolve=>setTimeout(resolve,25));
}
await reaper.window.close();
</script>""", encoding="utf-8")
    if {"midi-source-managed-file-close","midi-source-managed-save"}.intersection(args.case):
        (app/"managed-child.html").write_text('<script type="module" src="./managed-child.js"></script>')
        (app/"managed-child.js").write_text("""import settings from './settings.js';
const native=(code,...args)=>reaper.native.run(code,args);
try {
  const mode=await reaper.fs.readText('sdk-managed-child-mode.txt');
  const track=await native('return GetTrack(...input)',0,2);
  const primary=await native('return MIDIEditor_GetTake(MIDIEditor_GetActive())');
  const code=mode==='call' ? 'return method(...input)' : 'return globalThis.method(...input)';
  const media=settings.cases.includes('midi-source-managed-save')?'sdk-alternate.mid':'sdk-independent.mid';
  await native(code,track,'AttachMidiFile',settings.directory+'/'+media,primary);
  await reaper.fs.writeText('sdk-managed-child-ready.txt','attached',{overwrite:true});
  for (;;) {
    if ((await reaper.fs.readText('sdk-managed-child-close.txt').catch(()=>''))==='close') break;
    await new Promise(resolve=>setTimeout(resolve,50));
  }
  await reaper.window.close();
} catch(error) {
  await reaper.fs.writeText('sdk-managed-child-ready.txt',String(error),{overwrite:true});
}
""")
    if "windows-audit-undo-two-documents" in args.case:
        (app/"undo-child.html").write_text('<script type="module" src="./undo-child.js"></script>', encoding="utf-8")
        (app/"undo-child.js").write_text("""
const write=(path,value)=>reaper.fs.writeText(path,JSON.stringify(value),{overwrite:true});
try {
  const mode=await reaper.fs.readText('sdk-undo-mode.txt');
  const sdk=(name,...args)=>mode==='call' ? reaper.native.run(`return ${name}(...input);`,args)
    : reaper.native.run('return globalThis[input.name](...input.args)',{name,args});
  const busy=await sdk('Undo_BeginBlock').then(()=>null,error=>error.code);
  const wrongOwner=await sdk('Undo_EndBlock','other document',1).then(()=>null,error=>error.code);
  const project=(await sdk('EnumProjects',1,null,0)).returnValue;
  const track=await sdk('GetTrack',project,0);
  const original=await sdk('GetMediaTrackInfo_Value',track,'D_VOL');
  const previous=original, edited=.6875;
  const begin=await sdk('Undo_BeginBlock2',project);
  await sdk('SetMediaTrackInfo_Value',track,'D_VOL',edited);
  await write('sdk-undo-ready.json',{busy,wrongOwner,original,previous,edited,begin});
  for(let i=0;i<600;i++) {
    if(await reaper.fs.readText('sdk-undo-finish.txt').catch(()=>'')) break;
    await new Promise(resolve=>setTimeout(resolve,25));
  }
  const end=await sdk('Undo_EndBlock2',project,'SDK B document',1);
  await write('sdk-undo-done.json',{end,value:await sdk('GetMediaTrackInfo_Value',track,'D_VOL')});
} catch(error) {
  await write('sdk-undo-error.json',{error:`${error.code ?? ''} ${error.message}`});
}
await reaper.window.close();
""", encoding="utf-8")
    shutil.copy2(Path(__file__).with_name("fixtures") / "native_sdk_cases.js",app / "cases.js")
    shutil.copy2(Path(__file__).with_name("fixtures") / "native_sdk_remaining.js",app / "native_sdk_remaining.js")
    shutil.copy2(Path(__file__).with_name("fixtures") / "native_sdk_windows_audit.js", app / "native_sdk_windows_audit.js")
    probe_hash = "true" if "accessor-hash" in args.case else "false"
    theme_flag = "true" if (app/"sdk-default.ReaperThemeZip").is_file() else "false"
    project_flag = "true" if "SelectProjectInstance" in args.case else "false"
    count_tabs = "true" if any(n.startswith("windows-audit-params-") for n in args.case) else "false"
    point_case = ("GetItemFromPoint","UpdateArrange","UpdateItemInProject","track-item-dirty-hit-test")
    point_flag = "true" if any(name in point_case for name in args.case) else "false"
    dirty_point = "true" if "track-item-dirty-hit-test" in args.case else "false"
    dirty_cache = "true" if DIRTY_CACHE_CASES.intersection(args.case) else "false"
    native_access = 32767
    if (normalization_cases | {"windows-audit-sdk-image-scoped", "windows-audit-sdk-resolve-scoped"}).intersection(args.case):
        native_access &= ~4096
    state_read_only = "windows-audit-sdk-state-read-only" in args.case
    if state_read_only:
        native_access &= ~(2 | 1024)
    (profile / "launch.lua").write_text("local root=[=[" + profile.as_posix() + "]=]\nlocal nativeAccess="+str(native_access)+"\nlocal probeHash="+probe_hash+
                                       "\nlocal seedTheme="+theme_flag+"\nlocal projectTabs="+project_flag+
                                       "\nlocal countTabs="+count_tabs+
                                       "\nlocal seedMasterRate="+str("windows-audit-params-Master_GetPlayRateAtTime-envelope" in args.case).lower()+
                                       "\nlocal seedTimeMap="+str(any(n.startswith("windows-audit-params-TimeMap") for n in args.case)).lower()+
                                       "\nlocal seedModes=seedTimeMap or "+str(any(n.startswith(("windows-audit-params-GoTo","windows-audit-params-MIDI","windows-audit-params-MediaItemDescends","windows-audit-params-parse_timestr","windows-audit-params-SnapToGrid","windows-audit-params-TakeFX","windows-audit-params-TakeIsMIDI")) for n in args.case)).lower()+
                                       "\nlocal seedReads="+str(any(n.startswith(("windows-audit-params-Get","windows-audit-params-FindTempo","windows-audit-params-Read")) for n in args.case)).lower()+
                                       "\nlocal seedRouting="+str(any(n.startswith(("windows-audit-params-GetTrackSend","windows-audit-params-GetTrackReceive","windows-audit-params-GetTrackNumSends","windows-audit-params-GetEnvelopeInfo","windows-audit-params-ReadControl")) for n in args.case)).lower()+
                                       "\nlocal seedTCP="+str(any("windows-audit-params-"+n in args.case for n in ("CountTCPFXParms","GetTCPFXParm","ReadControl"))).lower()+
                                       "\nlocal hideMixerTrack="+str(any("windows-audit-params-CSurf_"+api in args.case for api in ("NumTracks","TrackFromID","TrackToID"))).lower()+
                                       "\nlocal seedParents="+str(any(n.startswith("windows-audit-params-Envelope_GetParent") for n in args.case)).lower()+
                                       "\nlocal validateProjectTabs="+
                                       ("true" if any(n.startswith(("windows-audit-bound-tabs-align-", "windows-audit-bound-grid-")) for n in args.case) or
                                        {"windows-audit-bound-background-xfade-native", "windows-audit-bound-background-xfade",
                                                   "windows-audit-evidence-inactive-project-metadata", "windows-audit-evidence-extstate-reopened", "windows-audit-evidence-background-track-preview", "windows-audit-preview-inactive-ex", "windows-audit-evidence-midi-sink-configs", "windows-audit-evidence-midi-config-inactive",
                                                   "windows-audit-validate-pointers","windows-audit-native-undo-background",
                                                   "windows-audit-config-master-native","windows-audit-config-master",
                                                   "windows-audit-params-StopTrackPreview2-background",
                                                   "windows-audit-undo-interleaved","windows-audit-undo-two-documents",
                                                   "windows-audit-undo-two-documents-cpp"}.intersection(args.case) else "false")+
                                       "\nlocal metronomeConfigFixture="+
                                       ("true" if {"windows-audit-config-metronome-fields", "windows-audit-config-metronome-fields-native"}.intersection(args.case) else "false")+
                                       "\nlocal undoDocumentFixture="+
                                       ("true" if {"windows-audit-undo-two-documents","windows-audit-undo-two-documents-cpp"}.intersection(args.case) else "false")+
                                       "\nlocal pointerPropertyFixture="+
                                       ("true" if "windows-audit-numeric-pointer-properties" in args.case or state_read_only else "false")+
                                       "\nlocal pointCases="+point_flag+"\nlocal dirtyPointCase="+dirty_point+
                                       "\nlocal subprojectSource="+("true" if "windows-audit-subproject-source" in args.case else "false")+
                                       "\nlocal dirtyCacheCase="+dirty_cache+"\nlocal discoverMidi="+
                                       ("true" if args.discover_midi else "false")+"\nlocal discoverJack="+
                                       ("true" if args.jack_fixture is not None else "false")+"\nlocal probeRunFx="+
                                       ("true" if probe_run_fx else "false")+"\nlocal renderFixture="+
                                       ("true" if "enum-rendering-project" in args.case else "false")+"\nlocal probeConfig="+
                                       ("true" if "typed-host-config" in args.case else "false")+"\nlocal reopenMidiSource="+
                                       ("true" if args.midi_source_project else "false")+"\nlocal midiEditorLifetime="+
                                       ("true" if {"midi-source-editor-lifetime","midi-source-editor-list-retention",
                                                   "midi-source-managed-file-project"}.intersection(args.case)
                                        else "false")+"\nlocal probePreviewMidi="+
                                       ("true" if probe_preview_midi else "false")+"\nlocal fileStopFixture="+
                                       ("true" if {"source-midi-file-stop","source-midi-watch-file","source-midi-submit-file"}.intersection(args.case) else "false")+"\nlocal probeAsioStereoTrack="+
                                       ("true" if ASIO_STEREO_CASES.intersection(args.case) else "false")+
                                       "\nlocal probeAsioSigned="+("true" if ASIO_SIGNED_CASES.intersection(args.case) else "false")+
                                       "\nlocal probePairedRex="+("true" if "source-slice-wasapi-paired-restart" in args.case else "false")+"\nlocal probeSliceClock="+
                                       ("true" if {"source-slice-preview-clock","source-slice-clock-live","source-slice-audio-clock-epochs","source-slice-clap-transport-probe","source-slice-clap-bound-instances","source-slice-clap-lifecycle-seek","source-slice-tempo-marker-block","source-slice-position-confirmation-controls","source-slice-position-rate-controls","source-slice-tempo-marker-rate-seek","source-slice-tempo-marker-single-block","source-slice-tempo-marker-explicit-control","source-slice-tempo-marker-audio-compare","source-slice-tempo-marker-audio-envelope","source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave","source-slice-source-position-native","source-midi-show-owned-preview","source-midi-show-retained-preview","source-midi-show-completed-preview","source-midi-show-background-completion","source-midi-show-stop-completion-race","source-midi-show-concurrent-documents","source-midi-show-project-invalidation","source-midi-show-background-close","source-midi-show-retained-close","source-slice-clock-seek",
                                                   "source-slice-clock-notify","source-slice-clock-reuse","source-slice-clock-project-handoff",
                                                   "source-slice-clock-source-handoff","source-slice-clock-delayed-handoff",
                                                   "source-slice-clock-recovery","source-slice-tempo-bridge","source-slice-tempo-managed",
                                                   "source-slice-tempo-loop","source-slice-tempo-schedule",
                                                   "source-slice-tempo-project-map","source-slice-tempo-project-failure","source-slice-tempo-live-map","source-slice-tempo-live-invalid",
            "source-slice-tempo-ramp-control","source-slice-tempo-ramp-map","source-slice-tempo-ramp-tolerance","source-slice-tempo-ramp-live","source-slice-tempo-long-seek","source-slice-tempo-explicit-long","source-slice-tempo-explicit-recovery","source-slice-tempo-map-recovery","source-slice-tempo-coalesce","source-slice-tempo-coalesce-close","source-slice-tempo-rolling-capacity","source-slice-tempo-wait-append","source-slice-tempo-forward-explicit","source-slice-tempo-explicit-rewind","source-slice-tempo-explicit-short-clock","source-slice-audio-clock-epochs","source-slice-clap-transport-probe","source-slice-clap-bound-instances","source-slice-clap-lifecycle-seek","source-slice-tempo-marker-block","source-slice-position-confirmation-controls","source-slice-position-rate-controls","source-slice-tempo-marker-rate-seek","source-slice-tempo-marker-single-block","source-slice-tempo-marker-explicit-control","source-slice-tempo-marker-audio-compare","source-slice-tempo-marker-audio-envelope","source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave","source-slice-source-position-native","source-midi-show-owned-preview","source-midi-show-retained-preview","source-midi-show-completed-preview","source-midi-show-background-completion","source-midi-show-stop-completion-race","source-midi-show-concurrent-documents","source-midi-show-project-invalidation","source-midi-show-background-close","source-midi-show-retained-close","source-slice-tempo-append","source-slice-tempo-native-density","source-slice-tempo-native-density-stock","source-slice-tempo-dense-loop-stress","source-slice-short-seek-repeat-position"}.intersection(args.case) else "false")+
                                       "\nlocal probeSliceWave="+("true" if {"source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave"}.intersection(args.case) else "false")+
                                       "\nlocal probeSliceEnvelope="+("true" if {"source-slice-clock-source-handoff",
                                                   "source-slice-clock-delayed-handoff","source-slice-clock-recovery",
                                                   "source-slice-tempo-marker-audio-envelope"}.intersection(args.case) else "false")+"\nlocal probeCcBoundary="+
                                       ("true" if {"source-midi-cc-boundary-reference","source-midi-curve-candidates","source-midi-paired-cc-reference",
                                                   "source-midi-sampled-cc-reference","source-midi-interpolate-14-reference",
                                                   "source-midi-bezier-independent-fit","source-midi-bezier-multi-fit",
                                                   "source-midi-bezier-adaptive-fit","source-midi-bezier-adaptive-bridge",
                                                   "source-midi-bezier-multi-write","source-midi-bezier-overlap-write",
                                                   "source-midi-bezier-multi-segment","source-midi-bezier-14-managed",
                                                   "source-midi-bezier-14-mixed","source-midi-bezier-14-adjusted",
                                                   "source-midi-bezier-14-adjacent","source-midi-bezier-14-priority",
                                                   "source-midi-bezier-14-budget","source-midi-bezier-14-seam",
                                                   "source-midi-bezier-14-multi-cycle","source-midi-bezier-14-late-window","source-midi-bezier-14-late-pairs","source-midi-bezier-14-regions","source-midi-bezier-14-sparse-cycles","source-midi-bezier-14-multi-window","source-midi-bezier-14-window-budget","source-midi-bezier-block-compaction","source-midi-bezier-earlier-compaction","source-midi-bezier-mixed-compaction","source-midi-bezier-explicit-tail","source-midi-bezier-fragmented","source-midi-bezier-fractional-compaction","source-midi-bezier-subframe-seam","source-midi-notes-subframe-seam","source-midi-retrigger-subframe","source-midi-retrigger-subframe-stop","source-midi-mixed-subframe","source-midi-mixed-subframe-two-channels","source-midi-retrigger-mixed-subframe","source-midi-retrigger-mixed-subframe-prepared","source-midi-mixed-subframe-prepared","source-midi-retrigger-cc-prepared-blocks","source-midi-retrigger-mixed-stop","source-midi-retrigger-overlap","source-midi-retrigger-overlap-reopened","source-midi-retrigger-overlap-stop-reference","source-midi-bezier-gap-compaction","source-midi-bezier-offgrid-compaction","source-midi-bezier-ordered-overlap-compaction","source-midi-bezier-fragmented-bounds","source-midi-bezier-unanchored-both","source-midi-bezier-unanchored-both-reopened","source-midi-bezier-window-join","source-midi-bezier-extended-budget","source-midi-bezier-upper-budget","source-midi-bezier-prepared-full","source-midi-prepare-window-capacity","source-midi-prepare-window-limit","source-midi-prepare-window-timing","source-midi-prepare-controller-resume","source-midi-prepare-trace-short","source-midi-prepare-trace-long","source-midi-prepare-trace-profile","source-midi-prepare-phase-profile","source-midi-prepare-decoder-reuse","source-midi-prepare-shared-reference","source-midi-prepare-shared-reference-invalid","source-midi-prepare-shared-prefix","source-midi-prepare-shared-prefix-partial","source-midi-bezier-prepared-late-tolerance","source-midi-bezier-seam-native","source-midi-bezier-seam-unanchored-control","source-midi-bezier-seam-anchored","source-midi-bezier-seam-reset","source-midi-bezier-seam-overlap"}.intersection(args.case) else "false")+"\nlocal previewProjectBinding="+
                                       ("true" if {"source-midi-preview-context-trace","source-midi-preview-paired","source-midi-preview-project-binding","source-slice-clock-live","source-slice-audio-clock-epochs","source-slice-clap-transport-probe","source-slice-clap-bound-instances","source-slice-clap-lifecycle-seek","source-slice-tempo-marker-block","source-slice-position-confirmation-controls","source-slice-position-rate-controls","source-slice-tempo-marker-rate-seek","source-slice-tempo-marker-single-block","source-slice-tempo-marker-explicit-control","source-slice-tempo-marker-audio-compare","source-slice-tempo-marker-audio-envelope","source-slice-tempo-marker-sample-compare","source-slice-tempo-marker-transition-wave","source-slice-tempo-marker-voiced-wave","source-slice-tempo-marker-clock-ids","source-slice-tempo-marker-sustained-wave","source-slice-source-position-native","source-midi-show-owned-preview","source-midi-show-retained-preview","source-midi-show-completed-preview","source-midi-show-background-completion","source-midi-show-stop-completion-race","source-midi-show-concurrent-documents","source-midi-show-project-invalidation","source-midi-show-background-close","source-midi-show-retained-close",
                                                   "source-midi-clap-drain","source-midi-clap-external-release",
                                                   "source-midi-clap-managed-release","source-midi-clap-managed-disconnect",
                                                   "source-midi-clap-managed-update","source-midi-clap-managed-reconnect","source-midi-clap-managed-endpoint","source-midi-clap-managed-endpoint-channels","source-midi-clap-managed-group","source-midi-clap-pinned-reconnect","source-midi-clap-reconnect-retire","source-midi-clap-reconnect-partial","source-midi-clap-late-stop-receipt","source-midi-clap-managed-batch-publication","source-midi-clap-managed-generation-replace","source-midi-clap-managed-topology","source-midi-clap-managed-topology-confirm","source-midi-clap-managed-topology-destination","source-midi-clap-managed-topology-direct","source-midi-clap-publication-race","source-midi-clap-container-release","source-midi-clap-container-move","source-midi-clap-cross-track","source-midi-clap-cross-track-handoff","source-midi-clap-cross-track-postcommit","source-midi-clap-cross-track-cancel","source-midi-clap-cross-track-contend","source-midi-clap-provider-voices","source-midi-clap-managed-topology-instance","source-midi-clap-provider-reused-voice",
                                                   "source-midi-clap-managed-controls","source-midi-clap-managed-confirm","source-midi-clap-managed-stop","source-midi-clap-managed-batch"}.intersection(args.case) else "false")+
                                       "\nlocal probeChaseLifecycle="+("true" if {"source-midi-clap-drain",
                                                   "source-midi-clap-external-release","source-midi-clap-managed-release",
                                                   "source-midi-clap-managed-disconnect","source-midi-clap-managed-update",
                                                   "source-midi-clap-managed-reconnect","source-midi-clap-managed-endpoint","source-midi-clap-managed-endpoint-channels","source-midi-clap-managed-group","source-midi-clap-pinned-reconnect","source-midi-clap-reconnect-retire","source-midi-clap-reconnect-partial","source-midi-clap-late-stop-receipt","source-midi-clap-managed-batch-publication","source-midi-clap-managed-generation-replace","source-midi-clap-managed-topology","source-midi-clap-managed-topology-confirm","source-midi-clap-managed-topology-destination","source-midi-clap-managed-topology-direct","source-midi-clap-publication-race","source-midi-clap-container-release","source-midi-clap-container-move","source-midi-clap-cross-track","source-midi-clap-cross-track-handoff","source-midi-clap-cross-track-postcommit","source-midi-clap-cross-track-cancel","source-midi-clap-cross-track-contend","source-midi-clap-provider-voices","source-midi-clap-managed-topology-instance","source-midi-clap-provider-reused-voice","source-midi-clap-managed-controls","source-midi-clap-managed-confirm","source-midi-clap-managed-stop","source-midi-clap-managed-batch"}.intersection(args.case) else "false")+"\n"+LAUNCH)
    if args.save_runtime_control:
        (profile/"launch.lua").write_text("local root=[=["+app.as_posix()+"]=]\n"+r"""
local function write(name,text)
  local f=assert(io.open(root.."/"..name,"w"))
  f:write(text)
  f:close()
end
local expected=root.."/sdk-runtime-save-as.rpp"
local host=reaper.GetAppVersion()
write("sdk-host.txt",host)
write("sdk-current.txt","midi-source-save-runtime call")
reaper.InsertTrackAtIndex(0,false)
reaper.GetSetMediaTrackInfo_String(reaper.GetTrack(0,0),"P_NAME","SDK runtime control",true)
reaper.Main_SaveProjectEx(0,root.."/sdk-runtime-original.rpp",8)
reaper.defer(function()
  reaper.Main_OnCommand(40022,0)
  local started=reaper.time_precise()
  local function record()
    if reaper.time_precise()-started<1.25 then reaper.defer(record); return end
    local file=io.open(expected,"r")
    local ok=file and file:read("*a"):find("SDK runtime control",1,true)
    if file then file:close() end
    write("sdk-cases.json",string.format('{"host":"%s","cases":[{"name":"midi-source-save-runtime","mode":"call","status":"%s","observed":{"saved":%s}}]}',
      host,ok and "pass" or "fail",ok and "true" or "false"))
  end
  reaper.defer(record)
end)
""",encoding="utf-8")
    return profile, digest, prompts, osc_port


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for arg in ("reaper","extension","seed","work"):
        cli.add_argument(arg,type=Path)
    cli.add_argument("--case", action="append", default=[], help="Run only the named fixture case. Repeat to select several.")
    cli.add_argument("--targets", type=Path, help="JSON map of case names to SDK functions still under test.")
    cli.add_argument("--config-candidates", type=Path, help="One SDK configuration candidate key per line for the Windows inventory.")
    cli.add_argument("--config-layouts", type=Path, help="SDK configuration layouts to verify in the isolated Windows host.")
    cli.add_argument("--midi-loopback", type=Path, help="Output log from the isolated CoreMIDI fixture.")
    cli.add_argument("--coreaudio-loopback", action="store_true", help="Observe a temporary CoreAudio test input.")
    cli.add_argument("--midi-page-input", help="Name of a private MIDI input controlled by the paging fixture sender.")
    cli.add_argument("--midi-record-input", type=Path, help="Name and index of a private virtual MIDI recording input.")
    cli.add_argument("--midi-record-blocks", type=Path, help="Recorded MIDI blocks for the isolated C++ replay.")
    cli.add_argument("--slice-tempo-sample", type=Path, help="An RX2 sample for the isolated stock slice-source control.")
    cli.add_argument("--cpp-setup", action="store_true", help="Run a separate C++ control for the preview clock or Save As fixture.")
    cli.add_argument("--midi-drag-point", type=int, nargs=2, metavar=("X","Y"),
                     help="Reuse a verified stock-editor piano roll coordinate for the forwarding source test.")
    cli.add_argument("--midi-output-index", type=int, choices=range(32), metavar="INDEX",
                     help="Enable only this output from the isolated MIDI fixture.")
    cli.add_argument("--midi-destination-ready", type=Path, help="Private destination MIDI endpoint descriptor.")
    cli.add_argument("--midi-enable-on-demand", action="store_true",
                     help="Leave the fixture output closed until the observer changes its in-memory configuration.")
    cli.add_argument("--wasapi-loopback", nargs="?", type=int, choices=(0,1,2,3), const=2,
                     help="Select Windows WASAPI shared (0), exclusive (1), or loopback (2 or 3).")
    cli.add_argument("--wasapi-buffer-size", type=int, choices=(128,144,256,512,1024), default=512)
    cli.add_argument("--asio-128", action="store_true", help="Request 128 frames on the seed's ASIO driver in an isolated profile.")
    cli.add_argument("--snapshot-full-fixture", type=Path, help="JSON marker identifying a dedicated 384 MiB NTFS VHDX for the disk-full probe.")
    cli.add_argument("--waveout-output", type=int, help="Use this Windows waveOut device in the isolated profile.")
    cli.add_argument("--discover-midi", action="store_true", help="Report only the isolated fixture's native MIDI port indices.")
    cli.add_argument("--jack-fixture", nargs="?", type=int, choices=(0,1), const=1,
                     help="Select the isolated Linux audio driver while testing JACK connectivity.")
    cli.add_argument("--surface", type=Path, help="Native control-surface observer module for surface notification cases.")
    cli.add_argument("--midi-chase-fx", type=Path, help="Native CLAP MIDI chase file or bundle for the isolated profile.")
    cli.add_argument("--vst-fixture", type=Path, help="Put one VST2 test plug-in in a private scan path.")
    cli.add_argument("--video-decoder", choices=("ffmpeg","vlc","dshow"), help="Select an isolated Windows video decoder.")
    cli.add_argument("--decoder-dll-dir", type=Path, help="Copy FFmpeg shared libraries into the isolated UserPlugins directory.")
    cli.add_argument("--video-fixtures", type=Path, help="Reuse identical H.264 fixtures across decoder runs.")
    cli.add_argument("--decoder-fixtures", type=Path, help="Reuse generated sdk-decoder audio fixtures.")
    cli.add_argument("--midi-source-project", type=Path, help="Open the saved source-mutation fixture in a clean profile.")
    cli.add_argument("--observe-ui", action="store_true", help="Observe the isolated Windows process's native windows.")
    cli.add_argument("--mac-foreground-helper", type=Path, help="Route test clicks through a system input helper in an unlocked macOS session.")
    cli.add_argument("--mac-file-panel-helper", type=Path, help="Select fixture files through the macOS native file panel.")
    cli.add_argument("--save-runtime-control", choices=("stock","bridge"), help="Run native Save As with no observer or managed attachment.")
    cli.add_argument("--save-runtime-stack", type=Path, help="Windows stack collector for the isolated Save As dialog thread.")
    cli.add_argument("--lang-pack",type=Path,help="Copy this language pack into the isolated profile and select it.")
    cli.add_argument("--osc-pattern-fixture",action="store_true",help="Configure receive-only OSC in the isolated REAPER profile and send a local pattern control.")
    cli.add_argument("--timeout", type=int, default=180, help="Wall-clock limit in seconds for this isolated profile.")
    cli.add_argument("--mode", choices=("call","run"), help="Use a separate host instance for a single invocation path.")
    args = cli.parse_args()
    if DIRTY_CACHE_CASES.intersection(args.case) and (len(args.case) != 1 or not args.mode):
        cli.error("Track-cache cases each require a fresh profile with one --case and one --mode")
    if CACHE_STATE_CASES.intersection(args.case):
        if (not args.surface or
            hashlib.sha256(args.reaper.read_bytes()).hexdigest() != CACHE_STATE_HOST_SHA256.get(sys.platform)):
            cli.error("State readbacks require a measured REAPER 7.86 image and --surface")
    if sys.platform != "win32" and args.surface and (RENDER_STATISTICS_CASES | {
            "windows-audit-params-GetThingFromPoint", "windows-audit-params-GetTrackFromPoint",
            "windows-audit-params-GetUserFileName", "windows-audit-params-GetUserFileNameForRead",
            "windows-audit-params-Main_SaveProject-cancel", "windows-audit-params-MB",
            "windows-audit-params-GetUserInputs", "windows-audit-params-GR_SelectColor"}).intersection(args.case):
        args.observe_ui = True
    if args.cpp_setup and (not args.surface or args.mode=="run" or not args.case or not set(args.case).issubset({
            "source-media-explorer-tempo", "source-media-explorer-midi-clock", "source-media-explorer-midi-late",
            "source-media-explorer-loopback", "source-slice-preview-clock", "midi-source-save-as-callbacks"})):
        cli.error("--cpp-setup requires --surface and explicit preview clock or Save As cases in call mode")
    if args.cpp_setup:
        args.mode = "call"
    if args.observe_ui and sys.platform != "win32" and not args.surface:
        cli.error("--observe-ui requires --surface outside Windows")
    if args.mac_foreground_helper and (sys.platform!="darwin" or not args.observe_ui or not args.mac_foreground_helper.is_file()):
        cli.error("--mac-foreground-helper requires macOS, --observe-ui and a test helper executable")
    if args.mac_file_panel_helper and (sys.platform!="darwin" or not args.observe_ui or not args.mac_file_panel_helper.is_file()):
        cli.error("--mac-file-panel-helper requires macOS, --observe-ui and a test helper executable")
    if args.midi_output_index is not None and not args.midi_loopback:
        cli.error("--midi-output-index requires --midi-loopback")
    if args.midi_enable_on_demand and (args.midi_output_index is None or not args.surface):
        cli.error("--midi-enable-on-demand requires --surface and --midi-output-index")
    if args.wasapi_loopback is not None and sys.platform!="win32":
        cli.error("--wasapi-loopback requires Windows")
    if args.asio_128 and (sys.platform!="win32" or args.waveout_output is not None or args.wasapi_loopback is not None):
        cli.error("--asio-128 requires Windows and its own driver profile")
    disk_full = "peak-bitmap-source-disk-full" in args.case
    if bool(args.snapshot_full_fixture) != disk_full or (disk_full and (sys.platform!="win32" or not args.mode or len(args.case)!=1)):
        cli.error("The disk-full probe requires a dedicated Windows profile, --mode, and --snapshot-full-fixture")
    disk_root = None
    if disk_full:
        fixture = json.loads(args.snapshot_full_fixture.read_text(encoding="utf-8-sig"))
        disk_root = Path(fixture["directory"]).resolve(strict=True)
        capacity = shutil.disk_usage(disk_root).total
        if (disk_root.name!="ReaWebSnapshotFixture" or disk_root.parent!=Path(disk_root.anchor) or
            capacity < 360 * 1024 * 1024 or capacity > 384 * 1024 * 1024 or
            (disk_root / "fixture-id.txt").read_text(encoding="ascii").strip()!=fixture["id"]):
            cli.error("The mounted volume must be the dedicated 384 MiB snapshot fixture")
    if args.waveout_output is not None and (sys.platform!="win32" or args.wasapi_loopback is not None):
        cli.error("--waveout-output requires Windows and cannot be combined with --wasapi-loopback")
    if args.jack_fixture is not None and not sys.platform.startswith("linux"):
        cli.error("--jack-fixture requires Linux")
    if "SelectProjectInstance" in args.case and (args.case != ["SelectProjectInstance"] or not args.mode):
        cli.error("SelectProjectInstance requires its own profile and --mode")
    if bool(args.midi_source_project)!=(args.case in (["midi-source-reopened"],["midi-source-notation-reopened"],
                                                      ["source-midi-state-bank-middle-reopened"],
                                                      ["source-midi-state-bank-multi-restore-reopened"],
                                                      ["source-midi-state-bank-replaced-terminal-reopened"],
                                                      ["source-midi-state-bank-retained-terminal-reopened"],
                                                      ["source-midi-state-bank-managed-retained-middle-reopened"],
                                                      ["source-midi-state-bank-managed-three-groups-reopened"],
                                                      ["source-midi-bezier-14-reopened"],["source-midi-state-bank-reopened"],["source-midi-state-parameters-reopened"],["source-midi-state-refinements-reopened"],["source-midi-state-double-reopened"],["source-midi-state-double-bank-reopened"],["source-midi-state-double-bank-managed-reopened"],["source-midi-state-double-managed-reopened"],["source-midi-state-selected-groups-reopened"],["source-midi-state-channel-pressure-reopened"],["source-midi-state-channel-motion-reopened"],["source-midi-state-bank-note-order-reopened"],["source-midi-state-bank-separated-reopened"],["source-midi-state-bank-batch-reopened"],["source-midi-state-bank-chord-reopened"],["source-midi-state-bank-wide-reopened"],["source-midi-state-bank-suffix-reopened"],["source-midi-retrigger-overlap-reopened"],["source-midi-retrigger-overlap-stop-reference"],["source-midi-bezier-unanchored-both-reopened"],
                                                      ["midi-source-lower-clef-reopened"])):
        cli.error("--midi-source-project requires a single reopened MIDI source or notation case")
    profile,digest,prompts,osc_port = prepare(args)
    print(profile,flush=True)
    if os.name == "posix" and "project-save-media-external-lock" in args.case:
        import fcntl
        ext = "wav" if args.mode == "call" else "aiff"
        held_media = (profile/"App"/"sdk-retry"/f"sdk-relocate.{ext}").open("rb")
        fcntl.flock(held_media, fcntl.LOCK_SH | fcntl.LOCK_NB)

    def report_interruption(reason):
        app = profile/"App"
        active, host = app/"sdk-active.json", app/"sdk-host.txt"
        if not (active.is_file() and host.is_file()):
            raise RuntimeError(reason)
        current = json.loads(active.read_bytes())
        progress = app/"sdk-progress.json"
        cases = json.loads(progress.read_bytes()) if progress.is_file() else []
        if not any(case["name"] == current["name"] and case["mode"] == current["mode"] for case in cases):
            project_switch = app/"sdk-project-switch.txt"
            if current["name"] == "SelectProjectInstance" and project_switch.is_file():
                reason += ". The independent host observer saw the alternate project selected"
            file_panel_error = app/"sdk-file-panel-error.txt"
            if current["name"].startswith("modal-file-select-") and file_panel_error.is_file():
                reason += ". File panel: " + file_panel_error.read_text()
            if current["name"] in RENDER_STATISTICS_CASES and (app/"sdk-ui.json").is_file():
                native_errors = [line for window in json.loads((app/"sdk-ui.json").read_bytes())["windows"]
                                 for line in window.get("error",[])]
                if native_errors:
                    reason += ". REAPER reported: " + " ".join(native_errors)
            cases.append(dict(current,status="fail",error=reason))
        print(json.dumps({"host":host.read_text().strip(),"cases":cases,"extensionSha256":digest},ensure_ascii=False),flush=True)
        print(reason,file=sys.stderr)
        return 2

    environment=os.environ.copy()
    if args.midi_chase_fx:
        environment["CLAP_PATH"]=str(profile/"ClapFixture")
    disk_worker = None
    disk_stop = threading.Event()
    scratch = tempfile.TemporaryDirectory(prefix="sdk-peak-", dir=disk_root) if disk_root else None
    if scratch:
        environment.update(TEMP=scratch.name, TMP=scratch.name)
    with (profile / "process.log").open("w") as log:
        process = subprocess.Popen([str(args.reaper.resolve()), "-newinst", "-cfgfile", str(profile/"reaper.ini"), "-new",
                                    "-ignoreerrors", "-nosplash", str(profile/"launch.lua")],
                                   cwd=profile,stdout=log,stderr=log,env=environment)
        events = {}
        drag = None
        try:
            if scratch:
                disk_worker = threading.Thread(target=fill_snapshot_volume, args=(profile/"App",Path(scratch.name),disk_stop))
                disk_worker.start()
            deadline = time.monotonic()+args.timeout
            last_snapshot = 0.
            checkpoint = profile/"App/sdk-current.txt"
            watch_wave = any(name in ("ClearPeakCache","ClearPeakCache-atomic","MarkTrackItemsDirty") for name in args.case)
            watch_midi = sys.platform=="win32" and any(name in ("midi_init","midi_reinit") for name in args.case)
            notation_cases = {"midi-source-editor","midi-source-notation-change","midi-source-notation-reopened",
                              "midi-source-lower-clef","midi-source-lower-clef-save","midi-source-lower-clef-reopened"}
            watch_notation = sys.platform=="win32" and notation_cases.intersection(args.case)
            watch_tone = args.wasapi_loopback is not None and "audio-input-activity" in args.case
            if watch_tone:
                import winsound
            loopback_sample = ""
            destination_sample = ""
            destination_synth = ""
            loopback_synth = ""
            active_midi_loopback = args.midi_loopback
            tone_file = profile/"App/loopback-tone.wav"
            tone_command = profile/"App/sdk-tone.txt"
            tone_state = False
            osc_request = profile/"App/sdk-osc-pattern.txt"
            last_osc_request = ""
            foreground_request=profile/"App/sdk-foreground-click.txt"
            foreground_click=""
            while time.monotonic()<deadline:
                if args.mac_foreground_helper and foreground_request.is_file():
                    sequence,x,y=foreground_request.read_text().split()
                    if sequence!=foreground_click:
                        foreground_click=sequence
                        try:
                            response=subprocess.run([str(args.mac_foreground_helper.resolve()),str(process.pid),x,y],
                                capture_output=True,text=True,timeout=4)
                            result=response.stdout.strip() or response.stderr.strip() or f"input helper status {response.returncode}"
                        except subprocess.TimeoutExpired:
                            result="system input helper timed out"
                        temporary=foreground_request.with_suffix('.reply-tmp')
                        temporary.write_text(f'{sequence}\n{result}\n',encoding='utf-8')
                        temporary.replace(foreground_request.with_suffix('.reply'))
                try:
                    step = checkpoint.read_text().strip()
                except (FileNotFoundError, PermissionError):
                    step = ""
                if sys.platform.startswith("linux") and step.startswith("windows-audit-evidence-item-drag-external-"):
                    case, mode = step.split(" ", 1)
                    action = case.rsplit("-", 1)[1]
                    request = profile / "App" / f"sdk-item-drag-{action}-{mode}.json"
                    if case in args.case and mode in ("call", "run") and request.is_file():
                        try:
                            phase, x, y, destination = json.loads(request.read_bytes())
                        except (ValueError, OSError):
                            continue
                        if phase == "start" and not drag:
                            drag = (x, y, destination)
                            send_xvfb_drag(*drag, False)
                            request.with_suffix(".phase").write_text("held")
                        elif phase == "release" and drag:
                            send_xvfb_drag(*drag, True)
                            drag = None
                            request.with_suffix(".phase").write_text("released")
                if watch_wave and step:
                    replace_fixture_wave(profile/"App",step)
                if "ClearPeakCache-peak-reader" in args.case and step:
                    replace_fixture_peak(profile/"App",step)
                if watch_midi and step:
                    observe_midi_output(profile/"App",step)
                if watch_notation and step.partition(" ")[0] in notation_cases:
                    name, mode = step.split()
                    ready = profile/"App/sdk-notation-stage.txt"
                    try:
                        request = ready.read_text().split()
                    except (FileNotFoundError, PermissionError):
                        request = []
                    if name == "midi-source-editor":
                        request = [mode, "default"] if request == [mode] else []
                    if len(request) in (2, 3) and request[0] == mode and request[1] in ("default", "measure", "measure-read", "text", "lower", "lower-read"):
                        tag = "-".join(request[:3]) if request[1] != "default" else mode
                        finished = profile/f"App/sdk-notation-result-{tag}.json"
                    else:
                        finished = None
                    if finished is not None and not finished.exists():
                        from native_notation_driver import drive_notation
                        try:
                            clefs = drive_notation(process.pid, *request[1:])
                        except (OSError, RuntimeError, ValueError, StopIteration) as error:
                            clefs = {"error": str(error) or "No checked default clef"}
                        temporary = finished.with_suffix(".tmp")
                        temporary.write_text(json.dumps(clefs))
                        temporary.replace(finished)
                if osc_port:
                    try:
                        packet_request=osc_request.read_text().strip()
                    except (FileNotFoundError,PermissionError):
                        packet_request=""
                    if packet_request and packet_request!=last_osc_request and packet_request==step:
                        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as osc:
                            osc.sendto(b"/track/1/mute\0\0\0,f\0\0"+struct.pack(">f",1),("127.0.0.1",osc_port))
                        last_osc_request=packet_request
                if watch_tone:
                    try:
                        play_tone = tone_command.read_text() == "play"
                    except (FileNotFoundError, PermissionError):
                        play_tone = False
                    if play_tone != tone_state:
                        winsound.PlaySound(str(tone_file) if play_tone else None,
                                           winsound.SND_FILENAME | winsound.SND_ASYNC | winsound.SND_LOOP if play_tone else 0)
                        tone_state = play_tone
                if args.midi_loopback:
                    if args.midi_destination_ready:
                        destination = args.midi_destination_ready.parent
                        if {"source-midi-clap-cross-track","source-midi-clap-cross-track-handoff","source-midi-clap-cross-track-postcommit","source-midi-clap-cross-track-cancel","source-midi-clap-cross-track-contend"}.intersection(args.case):
                            try:
                                sample = (destination/"virtual-output.json").read_text()
                                if sample!=destination_sample:
                                    mirror = profile/"App/sdk-midi-destination-live.tmp"
                                    mirror.write_text(sample)
                                    mirror.replace(profile/"App/sdk-midi-destination-live.json")
                                    destination_sample = sample
                            except (FileNotFoundError,PermissionError):
                                pass
                        if {"source-midi-clap-cross-track-handoff","source-midi-clap-cross-track-postcommit","source-midi-clap-cross-track-cancel","source-midi-clap-cross-track-contend"}.intersection(args.case):
                            try:
                                snapshot = (destination/"virtual-synth.json").read_text()
                                if snapshot!=destination_synth:
                                    mirror = profile/"App/sdk-midi-destination-synth.tmp"
                                    mirror.write_text(snapshot)
                                    mirror.replace(profile/"App/sdk-midi-destination-synth.json")
                                    destination_synth = snapshot
                            except (FileNotFoundError,PermissionError):
                                pass
                        request_file = profile/"App/sdk-midi-destination-loss.txt"
                        if request_file.is_file() and request_file.read_text()=="close":
                            (destination/"virtual-output-stop").touch()
                            if (destination/"virtual-output-closed").is_file():
                                shutil.copyfile(destination/"virtual-output.json",profile/"App/sdk-midi-destination-wire.json")
                                request_file.write_text("closed")
                    if {"source-midi-clap-managed-disconnect","source-midi-clap-managed-reconnect","source-midi-clap-managed-endpoint","source-midi-clap-managed-endpoint-channels","source-midi-clap-managed-group","source-midi-clap-pinned-reconnect","source-midi-clap-reconnect-retire","source-midi-clap-reconnect-partial","source-midi-clap-late-stop-receipt","source-midi-clap-managed-batch-publication","source-midi-clap-managed-generation-replace","source-midi-clap-managed-topology","source-midi-clap-managed-topology-confirm","source-midi-clap-managed-topology-destination","source-midi-clap-managed-topology-direct","source-midi-clap-publication-race","source-midi-clap-container-release","source-midi-clap-container-move","source-midi-clap-cross-track","source-midi-clap-cross-track-handoff","source-midi-clap-cross-track-postcommit","source-midi-clap-cross-track-cancel","source-midi-clap-cross-track-contend","source-midi-clap-provider-voices","source-midi-clap-managed-topology-instance","source-midi-clap-provider-reused-voice"}.intersection(args.case):
                        replace_virtual_output = profile/"App/sdk-private-output-loss.txt"
                        request = replace_virtual_output.read_text() if replace_virtual_output.is_file() else ""
                        if request == "close":
                            args.midi_loopback.with_name("virtual-output-stop").touch()
                            if args.midi_loopback.with_name("virtual-output-closed").is_file():
                                replace_virtual_output.write_text("closed")
                        elif request == "reopen":
                            args.midi_loopback.with_name("virtual-output-reconnect").touch()
                            second = args.midi_loopback.parent/"again"
                            ready = second/"virtual-output-ready.json"
                            if ready.is_file():
                                active_midi_loopback = second/"virtual-output.json"
                                replace_virtual_output.write_text(ready.read_text())
                        elif request == "close-replacement":
                            active_midi_loopback.with_name("virtual-output-stop").touch()
                            if active_midi_loopback.with_name("virtual-output-closed").is_file():
                                replace_virtual_output.write_text("closed")
                        elif request == "return":
                            args.midi_loopback.with_name("virtual-output-return").touch()
                            renewed = args.midi_loopback.parent/"returned"
                            ready = renewed/"virtual-output-ready.json"
                            if ready.is_file():
                                active_midi_loopback = renewed/"virtual-output.json"
                                replace_virtual_output.write_text(ready.read_text())
                    try:
                        sample = active_midi_loopback.read_text()
                    except (FileNotFoundError, PermissionError):
                        sample = loopback_sample
                    if sample!=loopback_sample:
                        mirror = profile/"App/sdk-midi-loopback.tmp"
                        mirror.write_text(sample)
                        try:
                            mirror.replace(profile/"App/sdk-midi-loopback.txt")
                        except PermissionError:
                            pass
                        else:
                            loopback_sample = sample
                    synth_file=active_midi_loopback.with_name("virtual-synth.json")
                    if {"source-midi-clap-external-release","source-midi-clap-managed-release",
                        "source-midi-clap-managed-disconnect","source-midi-clap-managed-update",
                        "source-midi-clap-managed-reconnect","source-midi-clap-managed-endpoint","source-midi-clap-managed-endpoint-channels","source-midi-clap-managed-group","source-midi-clap-pinned-reconnect","source-midi-clap-reconnect-retire","source-midi-clap-reconnect-partial","source-midi-clap-late-stop-receipt","source-midi-clap-managed-batch-publication","source-midi-clap-managed-generation-replace","source-midi-clap-managed-topology","source-midi-clap-managed-topology-confirm","source-midi-clap-managed-topology-destination","source-midi-clap-managed-topology-direct","source-midi-clap-publication-race","source-midi-clap-container-release","source-midi-clap-container-move","source-midi-clap-cross-track","source-midi-clap-cross-track-handoff","source-midi-clap-cross-track-postcommit","source-midi-clap-cross-track-cancel","source-midi-clap-cross-track-contend","source-midi-clap-provider-voices","source-midi-clap-managed-topology-instance","source-midi-clap-provider-reused-voice","source-midi-clap-managed-controls","source-midi-clap-managed-confirm","source-midi-clap-managed-stop","source-midi-clap-managed-batch"}.intersection(args.case) and synth_file.is_file():
                        try:
                            snapshot=synth_file.read_text()
                        except (FileNotFoundError,PermissionError):
                            snapshot=""
                        if snapshot and snapshot!=loopback_synth:
                            mirror=profile/"App/sdk-midi-synth.tmp"
                            mirror.write_text(snapshot)
                            try:
                                mirror.replace(profile/"App/sdk-midi-synth.json")
                            except PermissionError:
                                pass
                            else:
                                loopback_synth=snapshot
                if args.observe_ui and time.monotonic()-last_snapshot>=.18:
                    if sys.platform=="win32":
                        observe_windows(process.pid,profile/"App/sdk-ui.json",step,events)
                    else:
                        file_panel = (args.mac_file_panel_helper, process.pid) if args.mac_file_panel_helper else None
                        observe_swell(profile/"App",step,events,prompts,file_panel)
                    last_snapshot = time.monotonic()
                if prompts and sys.platform=="win32":
                    from native_dialog_driver import answer
                    title,body,button,*extra = prompts[0]
                    prompt_step = extra[1] if len(extra) > 1 else None
                    if (prompt_step is None or step == prompt_step) and answer(
                            process.pid,title,False,body=body,button_id=button,filename=extra[0] if extra else None):
                        prompts.pop(0)
                for error in (profile/"error.txt",profile/"App/fatal.txt"):
                    if error.is_file():
                        return report_interruption(error.read_text().strip())
                if args.discover_midi:
                    ports = profile/"App/sdk-midi-discovery.txt"
                    if ports.is_file():
                        print(ports.read_text().strip(),flush=True)
                        return 0
                if args.save_runtime_control and events.get("runtime-dialogs"):
                    apps=profile/"App"
                    text=apps/"sdk-runtime-save-as.rpp"
                    saved=text.is_file() and b"SDK runtime control" in text.read_bytes()
                    host=(apps/"sdk-host.txt").read_text().strip()
                    stack=[]
                    if args.save_runtime_stack:
                        dialog=events["runtime-dialogs"][0]
                        capture=subprocess.run([str(args.save_runtime_stack.resolve()),str(process.pid),str(dialog["tid"])],
                                               capture_output=True,text=True,timeout=10,check=True)
                        stack=capture.stdout.splitlines()
                        (apps/"sdk-runtime-stack.txt").write_text(capture.stdout,encoding="utf-8")
                    print(json.dumps({"host":host,"cases":[{"name":"midi-source-save-runtime","mode":"call",
                        "status":"pass","observed":{"saved":saved,"reproduced":True}}],
                        "extensionSha256":digest,"saveRuntimeControl":args.save_runtime_control,
                        "runtimeDialogs":events["runtime-dialogs"],"runtimeStack":stack},ensure_ascii=False),flush=True)
                    return 0
                result = profile/"App/sdk-cases.json"
                try:
                    report = json.loads(result.read_bytes())
                except (FileNotFoundError, PermissionError, json.JSONDecodeError):
                    report = None
                if report is not None:
                    if prompts and all(case["status"]=="pass" for case in report["cases"]):
                        raise RuntimeError("One or more expected host confirmations did not open")
                    report["extensionSha256"]=digest
                    if args.save_runtime_control:
                        report["saveRuntimeControl"]=args.save_runtime_control
                    if args.observe_ui and (args.save_runtime_control or "midi-source-save-as-callbacks" in args.case
                                            or "midi-source-native-save-actions" in args.case):
                        report["runtimeDialogs"]=events.get("runtime-dialogs",[])
                    print(json.dumps(report,ensure_ascii=False),flush=True)
                    return 1 if any(case["status"]=="fail" for case in report["cases"]) else 0
                if process.poll() is not None:
                    return report_interruption(f"REAPER exited with status {process.returncode} during {step or 'startup'}")
                time.sleep(.1)
            return report_interruption(f"No SDK case report within {args.timeout} seconds")
        finally:
            if drag and process.poll() is None:
                send_xvfb_drag(*drag, True)
            if sys.platform=="win32" and any(name.startswith("windows-audit-evidence-item-drag-external-") for name in args.case):
                import ctypes
                from ctypes import wintypes
                for key, state in events.items():
                    if key.startswith("windows-audit-evidence-item-drag-external-") and key.endswith(":external"):
                        if state["phase"]!="released":
                            release_item_edit(ctypes.windll.user32, state, ctypes, wintypes)
            disk_stop.set()
            if disk_worker:
                disk_worker.join()
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            if scratch:
                for retry in range(20):
                    try:
                        scratch.cleanup()
                        break
                    except PermissionError:
                        if retry == 19:
                            raise
                        time.sleep(.25)


if __name__ == "__main__":
    sys.exit(main())
