"""Native plugin ABI test; Windows --webview also exercises WebView2 with a mock REAPER host."""
import argparse
import configparser
import ctypes as C
from ctypes import wintypes as W
import json
import os
from pathlib import Path
from example_html import append_demo_script
import sys
import shutil
import socket
import subprocess
import urllib.parse
import urllib.request
import threading
import time
import uuid

parser = argparse.ArgumentParser()
parser.add_argument('--dll', type=Path, required=True)
parser.add_argument('--webview', action='store_true')
parser.add_argument('--latency', action='store_true', help='Measure startup and API round-trips with real WebView2 and a 30 ms mock host tick')
parser.add_argument('--startup', action='store_true', help='Measure idle startup, window creation, reuse and reopen in WebView2')
parser.add_argument('--demo', action='store_true', help='Exercise the shipped demo UI and launcher in WebView2 (requires lua 5.3+ on PATH)')
parser.add_argument('--starter', action='store_true', help='Exercise the SDK starter in the real WebView')
parser.add_argument('--dev', action='store_true', help='Exercise Vite modules, Worker, fetch and CSS HMR through OpenDev')
parser.add_argument('--modern', action='store_true', help='Exercise the built TypeScript template')
parser.add_argument('--runtime', action='store_true', help='Exercise Web Runtime v1 and per-App browser storage')
parser.add_argument('--isolation', action='store_true', help='Exercise isolated Worker/WASM Apps in WebView2')
parser.add_argument('--isolation-emulator', type=Path, help='Test a supplied EmulatorJS distribution in an isolated scratch App, recording its archive hash')
parser.add_argument('--isolation-emulator-http', action='store_true', help='Compare the same core fixtures on a COOP/COEP HTTP development origin')
parser.add_argument('--isolation-psp-interpreter', action='store_true', help='Compare PPSSPP with its supported interpreter/slow-memory options')
parser.add_argument('--isolation-psp-program', type=Path, help='Use another legally supplied PSP test program')
parser.add_argument('--isolation-psp-model', choices=['psp_1000', 'psp_2000_3000'], help='Select the original PSP core memory model for comparison')
parser.add_argument('--isolation-psp-scenario', choices=['cube', 'controller', 'audio'], default='cube', help='Expected behavior of the supplied official PSP fixture')
parser.add_argument('--isolation-core', choices=['ppsspp', 'dosbox_pure', 'fceumm'], help='Limit the opt-in emulator acceptance to one core')
parser.add_argument('--isolation-soak-seconds', type=int, default=0, help='Run the selected emulator for this duration after behavioral checks')
parser.add_argument('--isolation-reopen', type=int, default=0, help='Repeat the selected core acceptance after closing all App windows')
parser.add_argument('--titles', action='store_true', help='Verify HTML and explicit native window titles in WebView2')
parser.add_argument('--studio', action='store_true', help='Exercise the v0.1.8 Runtime Studio UI')
parser.add_argument('--resource-root', type=Path, help='Reuse a dedicated test resource directory across host processes')
parser.add_argument('--empty', action='store_true', help='Use an empty project for demo tests')
parser.add_argument('--idle-webviews', type=int, choices=range(33), help='Set the idle container target in the isolated profile')
args = parser.parse_args()
if args.dev: args.modern = True
server_process = None
demo_backend = None
window_count = 1 if args.demo or args.starter or args.modern or args.studio else 2
if args.webview and sys.platform != 'win32':
    raise SystemExit('--webview requires Windows; the ABI test supports all platforms')

root = args.resource_root.resolve() if args.resource_root else args.dll.resolve().parent / ('plugin-smoke-resource-' + str(os.getpid()))
root.mkdir(parents=True, exist_ok=True)
if not args.webview and args.idle_webviews is None:
    args.idle_webviews = 0  # ABI-only hosts do not run a native UI event loop.
if args.idle_webviews is not None:
    (root / 'ReaWebAPI.ini').write_text(f'[ReaWebAPI]\nIdleWebViews={args.idle_webviews}\n', encoding='utf-8')
resource = C.create_string_buffer(str(root).encode('utf-8'))
version = C.create_string_buffer(b'7.mock')
guid = C.create_string_buffer(bytes(range(16)), 16)
project, track = 0x12345000, 0x12346000
item, take, envelope, accessor = 0x12347000, 0x12348000, 0x12349000, 0x1234a000
registrations, functions, callbacks, messages = {}, {}, [], []
name_calls = 0
main_thread = threading.get_ident()
docked, dock_events, dock_failures = set(), [], []
dock_titles = {}
owner_window, docker_window = None, None
if args.webview:
    user32 = C.windll.user32
    user32.CreateWindowExW.argtypes = [W.DWORD, W.LPCWSTR, W.LPCWSTR, W.DWORD, C.c_int, C.c_int, C.c_int, C.c_int, W.HWND, W.HMENU, W.HINSTANCE, C.c_void_p]
    user32.CreateWindowExW.restype = W.HWND
    user32.GetWindowLongPtrW.argtypes = [W.HWND, C.c_int]
    user32.GetWindowLongPtrW.restype = C.c_ssize_t
    user32.SetWindowLongPtrW.argtypes = [W.HWND, C.c_int, C.c_ssize_t]
    user32.SetParent.argtypes = [W.HWND, W.HWND]
    user32.SetWindowPos.argtypes = [W.HWND, W.HWND, C.c_int, C.c_int, C.c_int, C.c_int, W.UINT]
    user32.SetForegroundWindow.argtypes = [W.HWND]
    user32.GetWindow.argtypes = [W.HWND, W.UINT]
    user32.GetWindow.restype = W.HWND
    user32.GetClassNameW.argtypes = [W.HWND, W.LPWSTR, C.c_int]
    user32.GetWindowThreadProcessId.argtypes = [W.HWND, C.POINTER(W.DWORD)]
    user32.DestroyWindow.argtypes = [W.HWND]
    owner_window = user32.CreateWindowExW(0, 'STATIC', 'Mock REAPER - owner test', 0x10CF0000, 40, 40, 960, 720, None, None, None, None)
    docker_window = user32.CreateWindowExW(0, 'STATIC', 'Mock Docker', 0x50000000, 0, 0, 640, 600, owner_window, None, None, None)
    assert owner_window and docker_window

def api(name, result, *params):
    def wrap(fn):
        callback = C.CFUNCTYPE(result, *params)(fn)
        callbacks.append(callback)
        functions[name.encode()] = C.cast(callback, C.c_void_p).value
        return fn
    return wrap

@api('GetResourcePath', C.c_void_p)
def resource_path():
    return C.addressof(resource)

@api('GetAppVersion', C.c_void_p)
def app_version():
    return C.addressof(version)

@api('ShowConsoleMsg', None, C.c_char_p)
def console(message):
    text = message.decode('utf-8', errors='replace')
    messages.append(text)
    print(text, end='')

@api('EnumProjects', C.c_void_p, C.c_int, C.c_void_p, C.c_int)
def enum_projects(index, buffer, size):
    return project

@api('CountTracks', C.c_int, C.c_void_p)
@api('CountSelectedTracks', C.c_int, C.c_void_p)
def count_tracks(proj):
    return 0 if args.empty else 1

@api('GetTrack', C.c_void_p, C.c_void_p, C.c_int)
@api('GetSelectedTrack', C.c_void_p, C.c_void_p, C.c_int)
def get_track(proj, index):
    return track if index == 0 and not args.empty else None

@api('ValidatePtr2', C.c_bool, C.c_void_p, C.c_void_p, C.c_char_p)
def valid(proj, pointer, kind):
    return (pointer == project and kind == b'ReaProject*') or (proj in (None, project) and {b'MediaTrack*': track,b'MediaItem*':item,b'MediaItem_Take*':take,b'TrackEnvelope*':envelope}.get(kind)==pointer)


@api('ValidatePtr', C.c_bool, C.c_void_p, C.c_char_p)
def valid_global(pointer, kind):
    return valid(project,pointer,kind)

@api('genGuid', None, C.c_void_p)
def gen_guid(p): C.memmove(p,guid,16)

@api('stringToGuid', None, C.c_char_p, C.c_void_p)
def string_guid(text,p): C.memmove(p,uuid.UUID(text.decode()).bytes_le,16)

@api('guidToString', None, C.c_void_p, C.c_void_p)
def guid_string(pointer, destination):
    value = uuid.UUID(bytes_le=C.string_at(pointer, 16))
    C.memmove(destination, ('{' + str(value).upper() + '}').encode() + b'\0', 39)

@api('GetSetMediaItemInfo_String', C.c_bool, C.c_void_p, C.c_char_p, C.c_void_p, C.c_bool)
@api('GetSetMediaItemTakeInfo_String', C.c_bool, C.c_void_p, C.c_char_p, C.c_void_p, C.c_bool)
def media_guid(pointer, key, destination, write):
    if write or key != b'GUID' or pointer not in (item, take):
        return False
    guid_string(uuid.UUID(int=pointer).bytes_le, destination)
    return True

@api('EnsureNotCompletelyOffscreen', None, C.c_void_p)
def rect(r): pass

@api('GetTrackEnvelope', C.c_void_p, C.c_void_p, C.c_int)
def get_env(p,i): return envelope if i==0 else None

@api('GetTrackMediaItem', C.c_void_p, C.c_void_p, C.c_int)
def get_item(p,i): return item if i==0 else None

@api('GetActiveTake', C.c_void_p, C.c_void_p)
def active_take(p): return take

@api('TakeIsMIDI', C.c_bool, C.c_void_p)
def is_midi(p): return True

buffers=[]
@api('realloc_cmd_register_buf', C.c_int, C.POINTER(C.c_void_p), C.POINTER(C.c_int))
def register_buffer(pointer,size):
    buffers.append([pointer,size,None])
    return len(buffers)-1

@api('realloc_cmd_clear', None, C.c_int)
def clear_buffer(token):
    del buffers[token:]

@api('realloc_cmd_ptr', C.c_bool, C.POINTER(C.c_void_p), C.POINTER(C.c_int), C.c_int)
def resize_buffer(pointer, size, requested):
    for record in buffers:
        if C.addressof(record[0].contents) == C.addressof(pointer.contents):
            data = C.create_string_buffer(requested)
            C.memmove(data, pointer[0], min(size[0], requested))
            record[2] = data
            pointer[0], size[0] = C.addressof(data), requested
            extra_calls.add('binary-resize')
            return True
    return False

midi_bytes=bytes(range(256))*300
@api('MIDI_GetAllEvts', C.c_bool, C.c_void_p, C.c_void_p, C.POINTER(C.c_int))
def all_events(t,buffer,size):
    if size[0] < len(midi_bytes):
        size[0] = len(midi_bytes)
        return False
    C.memmove(buffer,midi_bytes,len(midi_bytes));size[0]=len(midi_bytes);return True

@api('CreateTrackAudioAccessor', C.c_void_p, C.c_void_p)
def create_accessor(t): return accessor

@api('GetAudioAccessorStartTime', C.c_double, C.c_void_p)
def accessor_start(p): return 0.0

@api('GetAudioAccessorSamples', C.c_int, C.c_void_p, C.c_int, C.c_int, C.c_double, C.c_int, C.POINTER(C.c_double))
def samples(p,sr,nch,start,count,buffer):
    for i in range(nch*count): buffer[i]=(-1 if i%2 else 1)*0.25
    extra_calls.add('array-write')
    return 1

@api('DestroyAudioAccessor', None, C.c_void_p)
def destroy_accessor(p): extra_calls.add('accessor-release')

@api('GetTrackGUID', C.c_void_p, C.c_void_p)
def get_guid(pointer):
    return C.addressof(guid)

@api('GetTrackName', C.c_bool, C.c_void_p, C.c_void_p, C.c_int)
def get_name(pointer, buffer, size):
    global name_calls
    if threading.get_ident() != main_thread:
        return False
    name_calls += 1
    name = 'Guitar 吉他 "A"'.encode('utf-8') + b'\0'
    C.memmove(buffer, name, min(size, len(name)))
    return True

pan_value, volume_value, project_changes = 0.0, 1.0, 0

@api('GetMediaTrackInfo_Value', C.c_double, C.c_void_p, C.c_char_p)
def get_value(pointer, key):
    if key == b'I_CUSTOMCOLOR': return color_value
    if key == b'I_NCHAN': return 2.0
    if key == b'D_PAN': return pan_value
    if key == b'D_VOL': return volume_value
    return 1.0

@api('Track_GetPeakInfo', C.c_double, C.c_void_p, C.c_int)
def track_peak(pointer, channel):
    assert threading.get_ident() == main_thread
    return 0.5 if channel == 0 else 0.0

@api('SetMediaTrackInfo_Value', C.c_bool, C.c_void_p, C.c_char_p, C.c_double)
def set_value(pointer, key, value):
    global color_value, pan_value, volume_value, project_changes
    if key == b'I_CUSTOMCOLOR': color_value = int(value)
    if key == b'D_PAN' and value != pan_value:
        pan_value = value
        project_changes += 1
    if key == b'D_VOL' and value != volume_value:
        volume_value = value
        project_changes += 1
    return True

@api('GetProjectStateChangeCount', C.c_int, C.c_void_p)
def change_count(proj):
    return project_changes

@api('Undo_BeginBlock2', None, C.c_void_p)
def begin_undo(proj):
    pass

@api('Undo_EndBlock2', None, C.c_void_p, C.c_char_p, C.c_int)
def end_undo(proj, label, flags):
    pass

@api('PreventUIRefresh', None, C.c_int)
def prevent_refresh(value):
    pass

project_title = C.create_string_buffer('API 工程.rpp'.encode())
marker_title = C.create_string_buffer('段落 A'.encode())
cursor_value, color_value = 1.25, 0
extra_calls = set()

@api('GetProjectName', None, C.c_void_p, C.c_void_p, C.c_int)
def project_name(proj, buffer, size):
    extra_calls.add('project')
    C.memmove(buffer, project_title, min(size, len(project_title)))

@api('GetCursorPosition', C.c_double)
def cursor_position():
    return cursor_value

@api('GetPlayPosition', C.c_double)
def play_position():
    return 2.5

@api('GetPlayState', C.c_int)
def play_state():
    return 1

@api('Master_GetTempo', C.c_double)
def tempo():
    return 120

@api('SetEditCurPos', None, C.c_double, C.c_bool, C.c_bool)
def set_cursor(time, move, seek):
    global cursor_value
    assert threading.get_ident() == main_thread and not seek
    cursor_value = time
    extra_calls.add('cursor')

@api('TimeMap2_timeToBeats', C.c_double, C.c_void_p, C.c_double, C.POINTER(C.c_int), C.POINTER(C.c_int), C.POINTER(C.c_double), C.POINTER(C.c_int))
def beats(proj, time, measures, cml, fullbeats, denominator):
    measures[0], cml[0], fullbeats[0], denominator[0] = 0, 4, time * 2, 4
    extra_calls.add('beats')
    return time * 2

@api('CountProjectMarkers', C.c_int, C.c_void_p, C.POINTER(C.c_int), C.POINTER(C.c_int))
def count_markers(proj, markers, regions):
    if args.empty:
        markers[0], regions[0] = 0, 0
        return 0
    markers[0], regions[0] = 1, 1
    return 2

@api('EnumProjectMarkers3', C.c_int, C.c_void_p, C.c_int, C.POINTER(C.c_bool), C.POINTER(C.c_double), C.POINTER(C.c_double), C.POINTER(C.c_void_p), C.POINTER(C.c_int), C.POINTER(C.c_int))
def enum_markers(proj, index, region, start, end, name, number, color):
    extra_calls.add('markers')
    if args.empty or index >= 2: return 0
    region[0], start[0], end[0], name[0], number[0], color[0] = index == 1, 1.25, 2.5, C.addressof(marker_title), 10 + index, 0
    return 1

@api('GetTrackColor', C.c_int, C.c_void_p)
def get_color(track):
    return color_value

@api('SetTrackColor', None, C.c_void_p, C.c_int)
def set_color(track, color):
    global color_value
    assert threading.get_ident() == main_thread
    color_value = (color & 0xffffff) | 0x1000000
    extra_calls.add('color')

@api('ColorToNative', C.c_int, C.c_int, C.c_int, C.c_int)
def color_to_native(r, g, b):
    return r | (g << 8) | (b << 16)

@api('ColorFromNative', None, C.c_int, C.POINTER(C.c_int), C.POINTER(C.c_int), C.POINTER(C.c_int))
def color_from_native(value, r, g, b):
    r[0], g[0], b[0] = value & 255, (value >> 8) & 255, (value >> 16) & 255

@api('TrackFX_GetCount', C.c_int, C.c_void_p)
def fx_count(track):
    return 1

@api('TrackFX_GetFXName', C.c_bool, C.c_void_p, C.c_int, C.c_void_p, C.c_int)
def fx_name(track, index, buffer, size):
    C.memmove(buffer, b'EQ\0', min(size, 3))
    return index == 0

@api('TrackFX_GetNumParams', C.c_int, C.c_void_p, C.c_int)
def fx_num_params(track, index):
    return 1 if index == 0 else 0

@api('TrackFX_GetParam', C.c_double, C.c_void_p, C.c_int, C.c_int, C.POINTER(C.c_double), C.POINTER(C.c_double))
def fx_param(track, fx, param, minimum, maximum):
    minimum[0], maximum[0] = 0, 1
    extra_calls.add('fx')
    return .5

@api('Dock_UpdateDockID', None, C.c_char_p, C.c_int)
def remember_dock(identifier, index):
    pass

@api('UpdateArrange', None)
def update():
    pass


def run_demo_backend(launcher, windows):
    """Advance one Lua defer per host tick, sharing the native mock's state."""
    lua = shutil.which('lua')
    if not lua:
        raise SystemExit('--demo requires a Lua 5.3+ interpreter (lua on PATH)')

    def launch(path, key):
        assert Path(path) == launcher.with_name('index.html') and key == '@' + str(launcher)
        window = open_window(path.encode(), key.encode())
        windows.append(window)
        return window

    def read_text(fn, *args):
        buf = C.create_string_buffer(1024)
        ok = fn(*args, buf, len(buf))
        return (ok, buf.value) if ok is not None else buf.value

    def outputs(fn, *types):
        def invoke(*args):
            out = [C.pointer(t()) for t in types]
            result = fn(*args, *out)
            return (() if result is None else (result,)) + tuple(p[0] for p in out)
        return invoke

    def marker(proj, index):
        result, region, start, end, name, number, color = outputs(
            enum_markers, C.c_bool, C.c_double, C.c_double, C.c_void_p, C.c_int, C.c_int)(proj, index)
        return result, region, start, end, C.string_at(name) if name else b'', number, color

    calls = {
        'APIExists': lambda name: b'API_' + name.encode() in registrations,
        'ReaWeb_Open': launch, 'ReaWeb_Close': close_window, 'ReaWeb_IsOpen': is_open,
        'ReaWeb_IsReady': C.CFUNCTYPE(C.c_bool, C.c_int)(registrations[b'API_ReaWeb_IsReady']),
        'ReaWeb_Send': lambda window, data: host_send(window, data.encode()),
        'ReaWeb_SetFrame': lambda window, data: set_frame(window, data.encode()),
        'ReaWeb_Receive': host_receive, 'ReaWeb_GetLastError': get_error,
        'ReaWeb_GetDiagnostics': C.CFUNCTYPE(C.c_char_p, C.c_int)(registrations[b'API_ReaWeb_GetDiagnostics']),
        'ShowConsoleMsg': lambda message: console(message.encode()),
        'EnumProjects': lambda index: enum_projects(index, None, 0),
        'GetMasterTrack': lambda proj: 0x1234b000,
        'GetTrackGUID': lambda ptr: str(uuid.UUID(bytes_le=guid.raw)) if ptr == track else str(uuid.UUID(int=0)),
        'GetSelectedTrack': get_track, 'CountTracks': count_tracks,
        'GetProjectStateChangeCount': change_count, 'GetAppVersion': lambda: version.value,
        'GetTrackName': lambda ptr: read_text(get_name, ptr),
        'GetTrackColor': get_color, 'SetTrackColor': set_color, 'ColorToNative': color_to_native,
        'ColorFromNative': outputs(color_from_native, C.c_int, C.c_int, C.c_int),
        'GetMediaTrackInfo_Value': lambda ptr, key: get_value(ptr, key.encode()),
        'SetMediaTrackInfo_Value': lambda ptr, key, val: set_value(ptr, key.encode(), val),
        'ValidatePtr2': lambda proj, ptr, kind: valid(proj, ptr, kind.encode()),
        'GetProjectName': lambda proj: read_text(project_name, proj),
        'GetCursorPositionEx': lambda proj: cursor_position(),
        'SetEditCurPos2': lambda proj, *args: set_cursor(*args),
        'TimeMap2_timeToBeats': outputs(beats, C.c_int, C.c_int, C.c_double, C.c_int),
        'CountProjectMarkers': outputs(count_markers, C.c_int, C.c_int),
        'EnumProjectMarkers3': marker, 'Master_GetTempo': tempo,
        'GetPlayPositionEx': lambda proj: play_position(), 'GetPlayStateEx': lambda proj: play_state(),
        'TrackFX_GetCount': fx_count, 'TrackFX_GetNumParams': fx_num_params,
        'TrackFX_GetFXName': lambda ptr, index: read_text(fx_name, ptr, index),
        'TrackFX_GetParam': outputs(fx_param, C.c_double, C.c_double),
        'Undo_BeginBlock2': begin_undo, 'Undo_EndBlock2': end_undo, 'UpdateArrange': update,
    }

    def encode(value):
        if isinstance(value, bytes):
            value = value.decode()
        if isinstance(value, str):
            return 's' + value.replace('%', '%25').replace('\t', '%09').replace('\n', '%0A').replace('\r', '%0D')
        return 'nil' if value is None else json.dumps(value)

    def decode(token):
        if token.startswith('s'):
            return urllib.parse.unquote(token[1:])
        return None if token == 'nil' else json.loads(token)

    with subprocess.Popen([lua, str(Path(__file__).resolve().with_name('demo_host.lua'))],
                          cwd=launcher.parent, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True, encoding='utf-8', bufsize=1) as proc:
        # Bound blocking reads even if the launcher never yields to reaper.defer.
        watchdog = threading.Timer(45, proc.kill)
        watchdog.start()
        try:
            print(launcher, file=proc.stdin)
            for line in proc.stdout:
                name, arguments = line.rstrip('\n').split('\t', 1)
                if name == 'tick':
                    yield
                    result = None
                else:
                    params = [decode(arg) for arg in arguments.split('\t')] if arguments else []
                    result = calls[name](*params)
                values = result if isinstance(result, tuple) else (result,)
                print('\t'.join(map(encode, values)), file=proc.stdin)
            code = proc.wait(timeout=3)
            assert code == 0 and windows and not is_open(windows[0]), f'Demo backend exited early ({code})'
        finally:
            watchdog.cancel()
            if proc.poll() is None:
                proc.kill()

@api('DockWindowAddEx', None, C.c_void_p, C.c_char_p, C.c_char_p, C.c_bool)
def dock_add(window, title, identifier, show):
    dock_events.append('dock')
    docked.add(window)
    # REAPER fixes nonempty labels at registration. Empty labels use the HWND caption.
    dock_titles[window] = title.decode('utf-8') if title else None
    if args.webview:
        if user32.GetWindowLongPtrW(window, -8) != owner_window:
            dock_failures.append('Floating owner missing before docking')
        user32.SetParent(window, docker_window)
        user32.SetWindowLongPtrW(window, -16, 0x52000000)
        user32.SetWindowPos(window, None, 0, 0, 620, 580, 0x24)
        user32.SendMessageW(window, 0x80, 0, 0)
        user32.SendMessageW(window, 0x80, 1, 0)

@api('DockWindowRemove', None, C.c_void_p)
def dock_remove(window):
    dock_events.append('undock')
    docked.discard(window)
    dock_titles.pop(window, None)
    if args.webview:
        user32.SetParent(window, None)
        user32.SendMessageW(window, 0x80, 0, 0)
        user32.SendMessageW(window, 0x80, 1, 0)

@api('DockIsChildOfDock', C.c_int, C.c_void_p, C.POINTER(C.c_bool))
def dock_index(window, floating):
    floating[0] = False
    return 0 if window in docked else -1

@api('kbd_translateAccelerator', C.c_int, C.c_void_p, C.c_void_p, C.c_void_p)
def translate_key(window, message, section):
    return 0

@api('SectionFromUniqueID', C.c_void_p, C.c_int)
def keyboard_section(identifier):
    return None

@api('DockWindowActivate', None, C.c_void_p)
def dock_activate(window):
    pass

REGISTER = C.CFUNCTYPE(C.c_int, C.c_char_p, C.c_void_p)
GETFUNC = C.CFUNCTYPE(C.c_void_p, C.c_char_p)

@REGISTER
def register(name, pointer):
    if name.startswith(b'-'):
        registrations.pop(name[1:], None)
    else:
        registrations[name] = pointer
    return 1

@GETFUNC
def get_func(name):
    return functions.get(name)

class Info(C.Structure):
    _fields_ = [('version', C.c_int), ('hwnd', C.c_void_p), ('register', REGISTER), ('get_func', GETFUNC)]

library = C.CDLL(str(args.dll.resolve()))
if sys.platform.startswith('linux'):
    # REAPER initializes SWELL before the extension entry point. The ABI-only host supplies INI reads.
    @C.CFUNCTYPE(C.c_int, C.c_char_p, C.c_char_p, C.c_int, C.c_char_p)
    def read_ini_integer(section, key, default, filename):
        settings = configparser.ConfigParser()
        settings.read(os.fsdecode(filename), encoding='utf-8')
        try: return settings.getint(section.decode(), key.decode(), fallback=default)
        except ValueError: return default
    @C.CFUNCTYPE(C.c_int)
    def unused_swell(): return 0
    @GETFUNC
    def swell_func(name):
        return C.cast(read_ini_integer if name == b'GetPrivateProfileInt' else unused_swell, C.c_void_p).value
    library.SWELL_dllMain.argtypes = [C.c_void_p, C.c_uint, GETFUNC]
    assert library.SWELL_dllMain(None, 1, swell_func) == 1
entry = library.ReaperPluginEntry
entry.argtypes = [C.c_void_p, C.POINTER(Info)]
entry.restype = C.c_int
info = Info(0x20E, owner_window, register, get_func)
assert entry(None, C.byref(info)) == 1
try:
    expected_registrations = {b'prefpage', b'hwnd_info', b'projectconfig', b'hookcommand', b'csurf_inst', b'timer'}
    if sys.platform in ('darwin', 'win32'):
        expected_registrations.add(b'accelerator')
    native_only = b'''
        RegisterService SetServiceInput SetServiceShutdown UnregisterService CompleteServiceCall EmitServiceEvent
        CreateFrameStream PublishFrame CreateAudioStream PublishAudio CreateSpectrumStream PublishSpectrum
        CreateMeterStream PublishMeter CreateWaveformStream PublishWaveform CreateBinaryStream PublishBinary
        CreateMIDIStream PublishMIDI CloseStream CreateTimer CancelTimer
        DeclareSinkTrackHint DeclareSourceItemContext DeclareSourceSlices DeclareSourceMidiPreview
        SetManagedMidiEndpoint SetManagedMidiEndpointBatch ReplaceManagedMidiEndpointBatch
        ApplyManagedMidiEndpointTopology PrepareManagedMidiEndpointTopology ConfirmManagedMidiEndpointTopology
        FinishManagedMidiEndpointTopology SetManagedMidiEndpointInstance PrepareManagedMidiEndpointTopologyForInstance
        ReplaceManagedMidiEndpointBatchForInstance ApplyManagedMidiEndpointTopologyForInstance
        PublishNativeObject
    '''.split()
    reascript = b'''
        Open Close OpenEx GrantNative SetShortcutRouting SetMouseMode SetMouseRegions Show IsOpen DevTools
        GetLastError SetDocked IsDocked IsReady Focus GetDiagnostics Send Receive SetFrame OpenDev
    '''.split()
    expected_registrations.update(b'API_ReaWeb_' + name for name in native_only)
    expected_registrations.update(prefix + name
                                  for prefix in (b'API_ReaWeb_', b'APIvararg_ReaWeb_', b'APIdef_ReaWeb_')
                                  for name in reascript)
    actual_registrations = set(registrations)
    assert actual_registrations == expected_registrations, (
        f'Missing registrations: {sorted(expected_registrations - actual_registrations)}. '
        f'Unexpected registrations: {sorted(actual_registrations - expected_registrations)}.')
    publish_object = C.CFUNCTYPE(C.c_int, C.c_int, C.c_char_p, C.c_void_p, C.c_int)(
        registrations[b'API_ReaWeb_PublishNativeObject'])
    Comparator = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_void_p)
    class NativeComparator(C.Structure):
        _fields_ = [('compare', Comparator)]
    comparator = NativeComparator(Comparator(lambda _left, _right: 0))
    comparator_kind = 5  # REAWEB_NATIVE_COMPARATOR
    assert publish_object(comparator_kind, b'smoke comparator', C.byref(comparator), 1) == 0
    assert publish_object(comparator_kind, b'smoke.comparator', C.byref(comparator), 1) == 1
    assert publish_object(comparator_kind, b'smoke.comparator', C.byref(comparator), 0) == 1
    assert publish_object(comparator_kind, b'smoke.comparator', C.byref(comparator), 0) == 0
    assert C.string_at(registrations[b'APIdef_ReaWeb_SetShortcutRouting']) == b'bool'
    native_open = C.CFUNCTYPE(C.c_int, C.c_char_p, C.c_char_p, C.c_char_p, C.POINTER(C.c_bool))(registrations[b'API_ReaWeb_Open'])
    definition = registrations[b'APIdef_ReaWeb_Open']
    assert C.string_at(definition) == b'int'
    types = C.string_at(definition + 4)
    assert types == b'const char*,const char*,const char*,bool*'
    assert C.string_at(definition + 5 + len(types)) == b'path,instanceKeyInOptional,idInOptional,multipleInOptional'
    def open_window(path, instance_key=None, name=None, multiple=None):
        flag = C.c_bool(multiple) if multiple is not None else None
        return native_open(path, instance_key, name, C.byref(flag) if flag is not None else None)
    is_open = C.CFUNCTYPE(C.c_bool, C.c_int)(registrations[b'API_ReaWeb_IsOpen'])
    close_window = C.CFUNCTYPE(C.c_bool, C.c_int)(registrations[b'API_ReaWeb_Close'])
    get_error = C.CFUNCTYPE(C.c_char_p)(registrations[b'API_ReaWeb_GetLastError'])
    open_ex = C.CFUNCTYPE(C.c_int, C.c_char_p, C.c_char_p)(registrations[b'API_ReaWeb_OpenEx'])
    show_window = C.CFUNCTYPE(C.c_bool, C.c_int)(registrations[b'API_ReaWeb_Show'])
    for options in (None, b'', b'null', b'[]', b'{', b'{"hidden":1}', b'{"unknown":true}', b'{"id":false}'):
        assert open_ex(b'missing.html', options) == 0 and b'option' in get_error().lower()
    assert not show_window(999) and b'no longer open' in get_error()
    open_ex_vararg = C.CFUNCTYPE(C.c_void_p, C.POINTER(C.c_void_p), C.c_int)(registrations[b'APIvararg_ReaWeb_OpenEx'])
    assert not open_ex_vararg(None, 0)
    show_vararg = C.CFUNCTYPE(C.c_void_p, C.POINTER(C.c_void_p), C.c_int)(registrations[b'APIvararg_ReaWeb_Show'])
    assert not show_vararg(None, 0)
    timer = C.CFUNCTYPE(None)(registrations[b'timer'])
    dev_open = C.CFUNCTYPE(C.c_int, C.c_char_p)(registrations[b'API_ReaWeb_OpenDev'])
    assert dev_open(b'https://example.com/') == 0

    class ProjectHooks(C.Structure):
        _fields_ = [('process', C.c_void_p), ('save', C.c_void_p), ('begin', C.c_void_p), ('data', C.c_void_p)]
    hooks = C.cast(registrations[b'projectconfig'], C.POINTER(ProjectHooks)).contents
    begin_project = C.CFUNCTYPE(None, C.c_bool, C.c_void_p)(hooks.begin)
    begin_project(True, registrations[b'projectconfig'])
    begin_project(False, registrations[b'projectconfig'])
    window_info = C.CFUNCTYPE(C.c_int, C.c_void_p, C.c_ssize_t)(registrations[b'hwnd_info'])
    assert window_info(owner_window, 0) == 0 and window_info(owner_window, 2) == 0
    captured_seen = False
    assert open_window(b'missing.html') == 0
    saved_error = get_error()
    first_tick_started = time.perf_counter()
    timer()
    first_tick_ms = (time.perf_counter() - first_tick_started) * 1000
    assert b'does not exist' in saved_error and saved_error == get_error()
    missing = C.create_string_buffer(b'missing.html')
    arguments = (C.c_void_p * 1)(C.addressof(missing))
    vararg = C.CFUNCTYPE(C.c_void_p, C.POINTER(C.c_void_p), C.c_int)(registrations[b'APIvararg_ReaWeb_Open'])
    assert not vararg(arguments, 1)
    assert not is_open(999)
    assert saved_error == get_error()
    host_send = C.CFUNCTYPE(C.c_bool, C.c_int, C.c_char_p)(registrations[b'API_ReaWeb_Send'])
    host_receive = C.CFUNCTYPE(C.c_char_p, C.c_int)(registrations[b'API_ReaWeb_Receive'])
    assert not host_send(999, b'closed') and b'closed or unknown' in get_error()
    assert host_receive(999) == b'' and b'closed or unknown' in get_error()
    send_args = (C.c_void_p * 2)(999, C.addressof(missing))
    send_vararg = C.CFUNCTYPE(C.c_void_p, C.POINTER(C.c_void_p), C.c_int)(registrations[b'APIvararg_ReaWeb_Send'])
    receive_vararg = C.CFUNCTYPE(C.c_char_p, C.POINTER(C.c_void_p), C.c_int)(registrations[b'APIvararg_ReaWeb_Receive'])
    assert not send_vararg(send_args, 2) and receive_vararg(send_args, 1) == b''
    # Frame content is written by Lua and read by the extension's timer.
    for prefix in (b'API_', b'APIvararg_', b'APIdef_'):
        assert prefix + b'ReaWeb_SetFrame' in registrations
    set_frame = C.CFUNCTYPE(C.c_bool, C.c_int, C.c_char_p)(registrations[b'API_ReaWeb_SetFrame'])
    assert not set_frame(999, b'{}') and b'closed or unknown' in get_error()
    set_frame_args = (C.c_void_p * 2)(999, C.addressof(missing))
    set_frame_vararg = C.CFUNCTYPE(C.c_void_p, C.POINTER(C.c_void_p), C.c_int)(registrations[b'APIvararg_ReaWeb_SetFrame'])
    assert not set_frame_vararg(set_frame_args, 2)
    saved_error = get_error()
    if args.webview and args.titles:
        from window_title_smoke import run_windows
        run_windows(globals())
        args.webview = False
    if args.webview and args.runtime:
        from web_runtime_browser import run_windows
        run_windows(globals())
        args.webview = False
    if args.webview and args.isolation:
        from isolation_browser import run_windows
        run_windows(globals())
        args.webview = False
    if args.webview and args.isolation_emulator:
        from isolation_emulator import run_windows
        run_windows(globals())
        args.webview = False
    if args.webview and args.latency:
        from web_latency import run_windows
        run_windows(globals())
        args.webview = False
    if args.webview and args.startup:
        from web_startup import run_windows
        run_windows(globals())
        args.webview = False
    if args.webview:
        folder = root / 'Scripts' / ('development' if args.dev else '空 格#%')
        folder.mkdir(parents=True, exist_ok=True)
        page = folder / 'index.html'
        page.write_text('<!doctype html><meta charset="utf-8"><meta http-equiv="Content-Security-Policy" '
                        'content="default-src &#39;none&#39;; script-src &#39;self&#39;"><script src="app.js" defer></script>'
                        '<h1>ReaWebAPI native smoke test</h1>', encoding='utf-8')
        expected_name = json.dumps('Guitar 吉他 "A"')
        (folder / 'app.js').write_text('''(async () => {
  const capabilities = await reaper.lifecycle.ready;
  const namespaces = ["window","theme","dialog","events","lifecycle","debug","fs","audio","clipboard","dragDrop","app","system","transaction","host","stream","realtime","video","native"];
  if (Object.keys(reaper).length !== namespaces.length || Object.keys(reaper).some(name => name.startsWith('ReaWeb')) || 'ready' in reaper)
    throw new Error('Runtime root exposes a flat API or has missing namespaces');
  if (JSON.stringify(capabilities.runtime.namespaces) !== JSON.stringify(namespaces) || namespaces.some(name => !Object.isFrozen(reaper[name])))
    throw new Error('Incomplete Runtime namespaces');
  if (JSON.stringify(capabilities.runtime.reservedNamespaces) !== JSON.stringify([]))
    throw new Error('Every Runtime namespace is implemented');
  if ('ReaWebOpen' in reaper || capabilities.methods.includes('ReaWebOpen')) throw new Error('Removed entry name is still exposed');
  if (await reaper.app.getId() !== capabilities.webRuntime.appId || await reaper.app.getVersion() !== null ||
      !await reaper.app.getName() || !await reaper.app.getRootPath()) throw new Error('App metadata');
  if (await reaper.system.getPlatform() !== 'windows' || await reaper.system.getArchitecture() !== 'x64') throw new Error('System info');
  const dataPath = await reaper.app.getDataPath();
  await reaper.fs.writeText(dataPath + '/test.json', '{}', {overwrite:true});
  if (await reaper.fs.readText(dataPath + '/test.json') !== '{}') throw new Error('App writable data path');
  const dropped = () => { throw new Error('Unexpected native drop'); };
  const stopDrop = await reaper.events.on('native-drop', dropped);
  await reaper.events.off('native-drop', dropped); await stopDrop();
  try { await reaper.dragDrop.startText('without mouse gesture'); throw new Error('Drag should require gesture'); }
  catch (error) { if (error.code !== 'DRAG_GESTURE_REQUIRED') throw error; }
  const cleanupPath = 'cleanup-' + capabilities.windowId + '.txt';
  await reaper.lifecycle.on('before-reload', async () => {
    await reaper.fs.writeFile(cleanupPath, 'reload saved', {overwrite:true});
  });
  await reaper.lifecycle.on('before-close', async () => {
    await reaper.fs.writeFile(cleanupPath, 'close saved', {overwrite:true});
  });
  if (!sessionStorage.getItem('reloaded')) {
    location.hash = 'fragment';
    if ((await reaper.host.service('runtime').invoke('getProjectSummary')).trackCount !== 1) throw new Error('Fragment navigation broke bridge');
    sessionStorage.setItem('reloaded', 'yes');
    location.reload(); return;
  }
  const info = await reaper.debug.getDiagnostics();
  if (await reaper.fs.readFile(cleanupPath) !== 'reload saved') throw new Error('Reload cleanup did not finish');
  const theme = await reaper.theme.getColors();
  if (!theme.cssVariables['--reaper-background']) throw new Error('Missing theme variables');
  const size = await reaper.window.getSize();
  if (size.mode !== 'floating' || size.width <= 0) throw new Error('Window geometry');
  if (capabilities.windowId === 2) {
    const changed = await reaper.window.setSize(780, 620);
    if (changed.width !== 780 || changed.height !== 620) throw new Error('Native resize');
    await reaper.window.setPosition(80, 90);
    await reaper.window.hide(); await reaper.window.show();
  }
  if (info.stage !== 'ready' || info.backend !== 'WebView2' || info.documentGeneration < 2) throw new Error('Bad diagnostics');
  if (!(await reaper.window.getState()).keyboardCapture) throw new Error('Keyboard policy missing');
  const off = await reaper.events.on('windowstatechange', state => window.dockState = state.docked);
  const track = await reaper.audio.getSelectedTrackRef();
  const meter = await reaper.audio.getTrackMeter(track);
  if (meter.channels !== 2 || meter.peak[0] !== 0.5 || meter.peakDb[1] !== null) throw new Error('Track meter');
  const {name} = await reaper.audio.getTrackMix(track);
  if (name !== EXPECTED) throw new Error('Wrong selected track');
  if ('CountTracks' in reaper || 'batch' in reaper.transaction || 'setBufferSize' in reaper.debug)
    throw new Error('Retired API exposed');
  const token = window.keepState = crypto.randomUUID();
  if (!await reaper.window.setDocked(true) || !await reaper.window.isDocked()) throw new Error('Dock failed');
  if (await reaper.window.setDocked(false) || await reaper.window.isDocked()) throw new Error('Undock failed');
  if (window.keepState !== token) throw new Error('Page state lost');
  if ((await reaper.audio.getTrackMix(track)).name !== name) throw new Error('Bridge broken after undocking');
  if (!await reaper.window.setDocked(true)) throw new Error('Second dock failed');
  document.querySelector('h1').textContent = 'PASS: ' + name;
  await off();
  await reaper.debug.log('Runtime log smoke');
  await reaper.window.close();
})().catch(async error => {
  document.querySelector('h1').textContent = error.stack;
  await reaper.debug.error(error);
});
'''.replace('EXPECTED', expected_name), encoding='utf-8')
        if args.studio:
            source = Path(__file__).resolve().parents[1] / 'examples/runtime-features/runtime-demo'
            shutil.copyfile(source / 'index.html', folder / 'index.html')
            driver = r'''
(async () => {
  const until = async predicate => {
    const deadline = Date.now() + 15000;
    while (!await predicate()) {
      if (Date.now() > deadline) throw new Error('Timeout: ' + predicate.toString());
      await new Promise(resolve => setTimeout(resolve, 30));
    }
  };
  const el = id => document.getElementById(id);
  if (!el('status').textContent.startsWith('Connected to ReaWebAPI ' + (await reaper.lifecycle.ready).version)) throw new Error(el('status').textContent);
  if (!sessionStorage.getItem('studioReload')) {
    sessionStorage.setItem('studioReload', 'yes');
    await reaper.window.reload(); return;
  }
  if (JSON.parse(localStorage.getItem('lastCleanup')).reason !== 'reload') throw new Error('Studio cleanup persistence');
  if (!document.documentElement.style.getPropertyValue('--reaper-background')) throw new Error('Studio theme');
  el('meter').click();
  await until(() => el('levels').textContent.includes('linear-amplitude'));
  if (JSON.parse(el('levels').textContent).peak[0] !== 0.5) throw new Error('Studio meter');
  el('resize').click();
  await until(async () => (await reaper.window.getSize()).width === 900);
  for (const state of [true, false, true]) {
    el('dock').click();
    await until(async () => (await reaper.window.getState()).docked === state);
  }
  if (document.documentElement.scrollWidth > innerWidth) throw new Error('Studio horizontal overflow');
  el('diagnostics').click();
  await until(() => el('status').textContent.includes('recentLogs'));
  await reaper.window.setTitle('STUDIO PASS');
  await reaper.window.close();
})().catch(async error => { await reaper.debug.error(error); });
'''
            append_demo_script(folder, driver)
        if args.demo:
            source = Path(__file__).resolve().parents[1] / 'examples/main-demo'
            for name in ('index.html', 'ReaWebAPI_Demo.lua'):
                shutil.copyfile(source / name, folder / name)
            driver = r'''
(async () => {
  const until = async fn => {
    const deadline = Date.now() + 15000;
    while (!fn()) {
      if (Date.now() > deadline) throw new Error('Timed out: ' + fn.toString());
      await new Promise(r => setTimeout(r, 30));
    }
  };
  const el = id => document.getElementById(id);
  const click = id => { if (el(id).disabled) throw new Error('Disabled: ' + id); el(id).click(); };
  await until(() => el('status').textContent === 'Lua connected' && el('project-name').textContent === 'API 工程.rpp');
  const selected = EMPTY_PROJECT ? 'No track selected.' : 'Guitar 吉他 "A"';
  const selectionLog = EMPTY_PROJECT ? selected : 'Track ' + JSON.stringify(selected) + ' · Volume 0.0 dB · Pan 0.000 (center)';
  if (el('track-name').textContent !== selected || !el('activity').textContent.includes('[SELECT] ' + selectionLog))
    throw new Error('Track snapshot: ' + el('activity').textContent);
  const iconStep = async step => {
    await reaper.window.setTitle('FAVICON:' + step);
    const deadline = Date.now() + 5000;
    while (!(await reaper.fs.stat('favicon-' + step + '.ok')).exists) {
      if (Date.now() > deadline) throw new Error('Native favicon timeout: ' + step);
      await new Promise(resolve => setTimeout(resolve, 20));
    }
  };
  if (sessionStorage.getItem('icon-reload')) {
    if ((await reaper.window.getState()).iconVisible !== false) throw new Error('Icon visibility lost after reload');
    await iconStep(10);
    await reaper.window.setIconVisible(true); await iconStep(11);
    await reaper.window.setDocked(true);
    await reaper.window.setTitle('DEMO PASS');
    await reaper.window.close(); return;
  }
  // Run the SDK's optional blob Worker probe before measuring DevTools CSP.
  // The shipped page deliberately permits only same-origin scripts.
  await reaper.system.getCapabilities();
  const cspViolations = [];
  const recordCsp = event => cspViolations.push(event.effectiveDirective + ' ' + event.blockedURI);
  document.addEventListener('securitypolicyviolation', recordCsp);
  await reaper.debug.openDevTools();
  const settings = await fetch('/.well-known/appspecific/com.chrome.devtools.json');
  if (settings.status !== 200 || JSON.stringify(await settings.json()) !== '{}') throw new Error('DevTools settings request failed');
  // Give the native inspector time to issue its own automatic workspace probe.
  await new Promise(resolve => setTimeout(resolve, 1500));
  let inspector;
  const inspectorDeadline = Date.now() + 10000;
  do {
    inspector = (await reaper.debug.getDiagnostics()).devtools;
    if (inspector.visible && !inspector.pending) break;
    await new Promise(resolve => setTimeout(resolve, 30));
  } while (Date.now() < inspectorDeadline);
  if (!inspector.visible || inspector.pending || inspector.mode !== (inspector.embeddedSupported ? 'embedded' : 'floating'))
    throw new Error('DevTools layout did not open: ' + JSON.stringify(inspector));
  document.removeEventListener('securitypolicyviolation', recordCsp);
  if (cspViolations.length) throw new Error('DevTools CSP violation: ' + cspViolations.join(', '));
  click('clear-log');
  if (el('activity').textContent || !el('copy-log').disabled) throw new Error('Clear log failed');
  el('log-reaper').checked = true; el('log-reaper').dispatchEvent(new Event('change'));
  click('read-project');
  await until(() => !el('read-project').disabled && el('activity').textContent.includes('[PROJECT] "API 工程.rpp"'));
  el('log-reaper').checked = false; el('log-reaper').dispatchEvent(new Event('change'));
  if (!EMPTY_PROJECT) {
    const slide = (key, value) => {
      if (el(key).disabled) throw new Error('Disabled: ' + key);
      el(key).value = value;
      el(key).dispatchEvent(new Event('input')); el(key).dispatchEvent(new Event('change'));
    };
    slide('volume', '-6');
    await until(() => el('activity').textContent.includes('→ -6.0 dB · Lua readback'));
    click('reset-volume');
    await until(() => el('activity').textContent.includes('→ 0.0 dB · Lua readback'));
    slide('pan', '0.5');
    await until(() => el('activity').textContent.includes('→ +0.500 (50.0% R) · Lua readback'));
    // A change outside the Demo arrives through the Lua frame stream.
    await reaper.audio.setTrackValueLatest(await reaper.audio.getSelectedTrackRef(), 'D_PAN', -0.25);
    await until(() => el('activity').textContent.includes('→ -0.250 (25.0% L) · Lua readback'));
    click('center-pan');
    await until(() => el('activity').textContent.includes('→ 0.000 (center) · Lua readback'));
  }
  if (el('activity').getBoundingClientRect().height > 210) throw new Error('Unbounded debug log');
  const logo = document.querySelector('svg.mark');
  if (!logo || !logo.querySelector('path') || !logo.getBBox().width || !logo.getBoundingClientRect().width)
    throw new Error('Inline SVG logo is missing or has no visible geometry');
  if (!el('diagnostic-panel').hidden || el('diagnostics').getAttribute('aria-expanded') !== 'false') throw new Error('Diagnostics should start collapsed');
  click('diagnostics'); click('diagnostics');
  await new Promise(resolve => setTimeout(resolve, 200));
  if (!el('diagnostic-panel').hidden || el('diagnostics').getAttribute('aria-expanded') !== 'false') throw new Error('Late response reopened diagnostics');
  click('diagnostics');
  await until(() => el('diagnostic-backend').textContent === 'WebView2' && !el('refresh-diagnostics').disabled);
  if (el('diagnostic-panel').hidden || el('diagnostic-details').open || el('diagnostics').getAttribute('aria-expanded') !== 'true') throw new Error('Diagnostic disclosure state');
  const snapshot = JSON.parse(el('diagnostic-output').textContent);
  if (!(snapshot.backend.frameWrites > 0) || snapshot.backend.frameError || snapshot.backend.lastSendError ||
      snapshot.runtime.backend !== 'WebView2' || 'api' in snapshot) throw new Error('Lua diagnostics: ' + JSON.stringify(snapshot.backend));
  el('diagnostic-details').open = true;
  if (el('diagnostic-output').getBoundingClientRect().height > 261) throw new Error('Diagnostic JSON is not bounded');
  click('refresh-diagnostics'); await until(() => !el('refresh-diagnostics').disabled);
  click('diagnostics');
  if (!el('diagnostic-panel').hidden || el('diagnostic-details').open) throw new Error('Diagnostics did not fold back');
  click('read-project'); await until(() => !el('read-project').disabled);
  if (el('cursor-position').textContent !== '1.250 s' || el('tempo').textContent !== '120.00 BPM' ||
      el('beat-position').textContent !== '1 / 3.50 (4/4)' || el('play-state').textContent !== 'Playing · 2.50 s')
    throw new Error('Project position, tempo or beat display');
  // These native ABI probes used to live in the Demo's removed self-test panel.
  const native = (name, ...args) => reaper.native.run('return ' + name + '(...input)', args);
  const guid = (await native('genGuid', null)).out.g;
  if (!/^\{[0-9A-F-]{36}\}$/i.test(guid) || (await native('stringToGuid', guid, null)).out.g !== guid)
    throw new Error('GUID round trip');
  const rect = [10, 20, 210, 320];
  if (JSON.stringify((await native('EnsureNotCompletelyOffscreen', rect)).out.rInOut) !== JSON.stringify(rect))
    throw new Error('RECT round trip');
  if (EMPTY_PROJECT) {
    if (!el('read-fx').disabled || !el('apply-color').disabled || !el('marker-list').textContent.includes('No markers')) throw new Error('Empty project controls');
  } else {
    if (!el('marker-list').textContent.includes('段落 A')) throw new Error('Marker display');
    click('read-fx'); await until(() => !el('read-fx').disabled);
    if (!el('fx-list').textContent.includes('EQ') || !el('fx-list').textContent.includes('0.500')) throw new Error('FX display');
    const track = await native('GetSelectedTrack', 0, 0);
    const take = await native('GetActiveTake', await native('GetTrackMediaItem', track, 0));
    if (!await native('TakeIsMIDI', take)) throw new Error('MIDI take');
    const small = await native('MIDI_GetAllEvts', take, null, 4096);
    const size = small.out.bufOutNeedBig_sz;
    if (small.returnValue || size !== 76800) throw new Error('MIDI buffer size: ' + size);
    const storage = await native('realloc_cmd_register_buf', [], 4096);
    try {
      if (!await native('realloc_cmd_ptr', storage, 4096, size)) throw new Error('MIDI resize');
      const read = await native('MIDI_GetAllEvts', take, storage, size);
      if (!read.returnValue || read.out.bufOutNeedBig_sz !== size) throw new Error('MIDI read');
      for (let offset = 0; offset < size; offset += 8192) {
        const count = Math.min(8192, size - offset);
        const bytes = await native('method', storage, 'ReadBytes', offset, count);
        if (bytes.length !== count || !bytes.every((v, i) => v === ((offset + i) & 255))) throw new Error('MIDI data at ' + offset);
      }
    } finally { await native('realloc_cmd_clear', storage); }
    const accessor = await native('CreateTrackAudioAccessor', track);
    try {
      const block = await native('GetAudioAccessorSamples', accessor, 48000, 2, 0, 16, null);
      if (block.returnValue !== 1 || block.out.samplebuffer.length !== 32 ||
          !block.out.samplebuffer.every((v, i) => v === (i % 2 ? -0.25 : 0.25))) throw new Error('Audio samples');
    } finally { await native('DestroyAudioAccessor', accessor); }
    el('track-color').value = '#2595d3'; click('apply-color'); await until(() => !el('apply-color').disabled);
    if (!el('activity').textContent.includes('#2595d3') || el('color-state').textContent !== 'Custom track color') throw new Error('Apply color');
    click('reset-color'); await until(() => !el('reset-color').disabled);
    if (!el('activity').textContent.includes('Default color') || el('color-state').textContent !== 'Default track color') throw new Error('Default color');
  }
  el('cursor-target').value = '7.25'; click('move-cursor'); await until(() => !el('move-cursor').disabled);
  if (el('cursor-position').textContent !== '7.250 s') throw new Error('Move cursor display');
  if (!el('error').hidden) throw new Error(el('error').textContent);
  if (document.documentElement.scrollWidth > innerWidth) throw new Error('Horizontal overflow');
  if (el('dock')) throw new Error('Demo should use the native docking menu');
  const favicon = document.querySelector('link[rel="icon"]');
  if (!favicon?.href.startsWith('data:image/svg+xml')) throw new Error('Demo favicon is missing');
  const originalIcon = favicon.href;
  await iconStep(1);
  await reaper.fs.writeText('alternate.svg', '<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16"><rect width="16" height="16" fill="blue"/></svg>', {overwrite:true});
  favicon.href = 'alternate.svg'; await iconStep(2);
  favicon.remove(); await iconStep(3);
  favicon.href = originalIcon; document.head.append(favicon); await iconStep(4);
  await reaper.window.setIcon('alternate.svg'); await iconStep(5);
  favicon.remove(); await new Promise(resolve => setTimeout(resolve, 200)); await iconStep(6);
  for (const step of [1, 2, 3]) {
    await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
    await reaper.fs.writeText('viewport-' + step + '.json', JSON.stringify({width:innerWidth,height:innerHeight,scale:devicePixelRatio}), {overwrite:true});
    await reaper.window.setTitle('NATIVE DOCK:' + step);
    const deadline = Date.now() + 5000;
    while (await reaper.window.isDocked() !== (step !== 2)) {
      if (Date.now() > deadline) throw new Error('Native docking timeout');
      await new Promise(resolve => setTimeout(resolve, 20));
    }
    if (document.documentElement.scrollWidth > innerWidth) throw new Error('Docking horizontal overflow');
  }
  await reaper.window.setIconVisible(false);
  await reaper.window.setDocked(false); await iconStep(7);
  await reaper.fs.writeText('test-logo.svg', logo.outerHTML, {overwrite:true});
  await reaper.window.setIcon('test-logo.svg'); await iconStep(8);
  await reaper.window.setIconVisible(true); await iconStep(9);
  await reaper.window.setIconVisible(false);
  sessionStorage.setItem('icon-reload', 'true');
  await reaper.window.reload();
})().catch(async error => { await reaper.window.setTitle('DEMO FAIL: ' + error.message.slice(0, 160)); });
'''
            append_demo_script(folder, driver.replace('EMPTY_PROJECT', 'true' if args.empty else 'false'))
        if args.starter:
            source = Path(__file__).resolve().parents[1] / 'examples/templates/starter'
            shutil.copyfile(source / 'index.html', folder / 'index.html')
            driver = r'''
(async () => {
  const until = async predicate => {
    const deadline = Date.now() + 15000;
    while (!predicate()) {
      if (Date.now() > deadline) throw new Error('Timeout: ' + predicate.toString());
      await new Promise(resolve => setTimeout(resolve, 30));
    }
  };
  const el = id => document.getElementById(id);
  await until(() => !el('refresh').disabled && el('track-name').textContent === EXPECTED);
  if (!el('status').textContent.includes('Connected to ReaWebAPI')) throw new Error('Missing connection state');
  el('refresh').click();
  await until(() => el('track-name').textContent === EXPECTED);
  const state = window.starterState = 'preserved';
  if (el('dock')) throw new Error('Starter should use the native docking menu');
  for (const step of [1, 2, 3]) {
    await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
    await reaper.fs.writeText('viewport-' + step + '.json', JSON.stringify({width:innerWidth,height:innerHeight,scale:devicePixelRatio}), {overwrite:true});
    await reaper.window.setTitle('NATIVE DOCK:' + step);
    const deadline = Date.now() + 5000;
    while (await reaper.window.isDocked() !== (step !== 2)) {
      if (Date.now() > deadline) throw new Error('Native docking timeout');
      await new Promise(resolve => setTimeout(resolve, 20));
    }
    if (window.starterState !== state) throw new Error('Docking lost document state');
  }
  if (document.documentElement.scrollWidth > innerWidth) throw new Error('Horizontal overflow');
  await reaper.window.setTitle('STARTER PASS');
  await reaper.window.close();
})().catch(async error => { await reaper.window.setTitle('STARTER FAIL: ' + error.message.slice(0, 160)); });
'''
            append_demo_script(folder, driver.replace('EXPECTED', json.dumps('No track selected') if args.empty else expected_name))
        if args.modern:
            source = Path(__file__).resolve().parents[1] / 'examples/templates/modern/dist'
            for name in ('index.html', 'data.json'):
                shutil.copyfile(source / name, folder / name)
            driver = r'''
(async () => {
  const until = async predicate => {
    const deadline = Date.now() + 15000;
    while (!predicate()) {
      if (Date.now() > deadline) throw new Error('Timeout: ' + predicate.toString());
      await new Promise(resolve => setTimeout(resolve, 30));
    }
  };
  const el = id => document.getElementById(id);
  await until(() => el('status').textContent === 'Ready' && el('resources').textContent.includes('Worker sum: 10'));
  if (!el('project').textContent.includes('tracks')) throw new Error('Project data missing');
  el('transport-snapshot').click(); await until(() => !el('transport-snapshot').disabled);
  const snapshot = JSON.parse(el('output').textContent);
  if (snapshot.position !== 2.5 || snapshot.state !== 1 || snapshot.tempo !== 120) throw new Error('Transport snapshot');
  el('gain').click(); await until(() => !el('gain').disabled);
  const bytes = Uint8Array.from({length:100000}, (_,i)=>i%256);
  await reaper.fs.writeFile('roundtrip.bin', bytes, {encoding:'binary'});
  const read = await reaper.fs.readFile('roundtrip.bin', {encoding:'binary'});
  if (read.length !== bytes.length || read.some((v,i)=>v!==bytes[i])) throw new Error('Binary file mismatch');
  await reaper.transaction.withUndo('Gesture smoke', async () => {
    const track = await reaper.audio.getSelectedTrackRef();
    await reaper.audio.setTrackValueLatest(track, 'D_VOL', .5);
  });
  for (const state of [true, false, true]) {
    if (await reaper.window.setDocked(state) !== state) throw new Error('Dock failed');
  }
  if (document.documentElement.scrollWidth > innerWidth) throw new Error('Horizontal overflow');
  await reaper.window.setTitle('MODERN PASS');
  await reaper.window.close();
})().catch(async error => { await reaper.window.setTitle('MODERN FAIL: ' + error.message.slice(0,160)); });
'''
            if args.dev:
                source = Path(__file__).resolve().parents[1] / 'examples/templates/modern'
                shutil.copytree(source / 'src', folder / 'src', dirs_exist_ok=True)
                shutil.copytree(source / 'public', folder / 'public', dirs_exist_ok=True)
                html = (source / 'index.html').read_text(encoding='utf-8')
                page.write_text(html.replace('</body>', '<script type="module" src="/smoke-driver.ts"></script></body>'), encoding='utf-8')
                hmr = """
  const cssPath = STYLE_PATH;
  const css = await reaper.fs.readFile(cssPath);
  await reaper.fs.writeFile(cssPath, css + '\\n:root{--hmr-smoke:updated}', {overwrite:true});
  await until(() => getComputedStyle(document.documentElement).getPropertyValue('--hmr-smoke') === 'updated');
"""
                driver = driver.replace("  if (!el('project')", hmr.replace('STYLE_PATH', json.dumps(str(folder / 'smoke.css'))) + "  if (!el('project')")
                (folder / 'smoke.css').write_text(':root{--hmr-smoke:initial}', encoding='utf-8')
                (folder / 'smoke-driver.ts').write_text("import './smoke.css';\n" + driver, encoding='utf-8')
                with socket.socket() as sock:
                    sock.bind(('127.0.0.1', 0))
                    port = sock.getsockname()[1]
                dev_url = f'http://127.0.0.1:{port}/'
                server_process = subprocess.Popen([shutil.which('node'), str(source / 'node_modules/vite/bin/vite.js'),
                    str(folder), '--host', '127.0.0.1', '--port', str(port), '--strictPort'],
                    stdout=(folder / 'vite.log').open('w', encoding='utf-8'), stderr=subprocess.STDOUT,
                    creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == 'win32' else 0)
                deadline = time.monotonic() + 15
                while True:
                    try:
                        with urllib.request.urlopen(dev_url, timeout=1): break
                    except OSError:
                        assert server_process.poll() is None and time.monotonic() < deadline, (folder / 'vite.log').read_text(encoding='utf-8', errors='replace')
                        time.sleep(.1)
            else:
                append_demo_script(folder, driver)
        identity = dev_url if args.dev else page.parent.resolve().as_posix()
        if not args.dev and sys.platform == 'win32':
            identity = ''.join(chr(ord(c) + 32) if 'A' <= c <= 'Z' else c for c in identity)
        app_hash = 14695981039346656037
        for byte in identity.encode('utf-8'): app_hash = ((app_hash ^ byte) * 1099511628211) & ((1 << 64) - 1)
        app_id = 'dev-' + f'{app_hash:016x}-0' if args.dev else 'app-smoke-0123456789abcdef'
        if not args.dev:
            marker = page.parent / '.reawebapi' / 'identity.json'
            marker.parent.mkdir(exist_ok=True)
            marker.write_text(json.dumps({'schema': 1, 'appId': app_id}))
        state_folder = root / 'ReaWebAPI' / 'Apps' / app_id / 'WindowState'
        state_folder.mkdir(parents=True, exist_ok=True)
        state_files = []
        for slot in range(window_count):
            entry_path = page.name
            if args.dev:
                url_hash = 14695981039346656037
                for byte in dev_url.encode(): url_hash = ((url_hash ^ byte) * 1099511628211) & ((1 << 64) - 1)
                entry_path = (root / 'Scripts' / f'.reaweb-dev-{url_hash:016x}-0.html').resolve().as_posix()
            hashed = 14695981039346656037
            for byte in (app_id + '/' + entry_path).encode('utf-8'): hashed = ((hashed ^ byte) * 1099511628211) & ((1 << 64) - 1)
            file = state_folder / f'{hashed:016x}-{slot}.json'
            file.write_text(json.dumps(dict(schema=1, entry=entry_path, docked=False, dockId=0,
                placement=dict(x=900000, y=900000, width=860, height=640, maximized=slot == 0))), encoding='utf-8')
            state_files.append(file)
        messages.clear()
        page_bytes = str(page).encode('utf-8')
        instance_key = b'@native-smoke/Open.lua'
        if args.demo:
            launcher = folder / 'ReaWebAPI_Demo.lua'
            instance_key = ('@' + str(launcher)).encode()
            ids = []
            demo_backend = run_demo_backend(launcher, ids)
            next(demo_backend)
            assert len(ids) == 1
        else:
            ids = [dev_open(dev_url.encode()) if args.dev else open_window(page_bytes, instance_key, str(i).encode() if i else None)
                   for i in range(window_count)]
        assert all(ids), get_error()
        if not args.dev:
            for i, id in enumerate(ids):
                name = str(i).encode() if i else b''
                assert open_window(b'missing.html', instance_key, name, False) == id
                key_buffer, name_buffer = C.create_string_buffer(instance_key), C.create_string_buffer(name)
                path_buffer = C.create_string_buffer(page_bytes)
                flag = C.c_bool(False)
                keyed_args = (C.c_void_p * 4)(C.addressof(path_buffer), C.addressof(key_buffer),
                                            C.addressof(name_buffer), C.addressof(flag))
                if not i:
                    assert vararg(keyed_args, 2) == id
                assert vararg(keyed_args, 3) == id and vararg(keyed_args, 4) == id
                flag.value = True
                independent = vararg(keyed_args, 4)
                assert independent and independent not in ids and close_window(independent)
            assert len(set(ids)) == window_count, 'Named instances collided'
        # Close a controller request before its asynchronous initialization completes.
        early = open_window(str(page).encode('utf-8'))
        assert early and close_window(early)
        user32 = C.windll.user32
        user32.PeekMessageW.argtypes = [C.POINTER(W.MSG), W.HWND, W.UINT, W.UINT, W.UINT]
        user32.TranslateMessage.argtypes = [C.POINTER(W.MSG)]
        user32.DispatchMessageW.argtypes = [C.POINTER(W.MSG)]
        native_steps = set()
        favicon_icons = {}
        for step in range(1, 12):
            (folder / f'favicon-{step}.ok').unlink(missing_ok=True)
        user32.GetWindowTextW.argtypes = [W.HWND, W.LPWSTR, C.c_int]
        user32.GetDlgItem.argtypes = [W.HWND, C.c_int]
        user32.GetDlgItem.restype = W.HWND
        user32.GetClientRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
        user32.GetWindowRect.argtypes = [W.HWND, C.POINTER(W.RECT)]
        user32.ScreenToClient.argtypes = [W.HWND, C.POINTER(W.POINT)]
        user32.FindWindowExW.argtypes = [W.HWND, W.HWND, W.LPCWSTR, W.LPCWSTR]
        user32.FindWindowExW.restype = W.HWND
        user32.IsWindowVisible.argtypes = [W.HWND]
        user32.SendMessageW.argtypes = [W.HWND, W.UINT, W.WPARAM, W.LPARAM]
        user32.SendMessageW.restype = C.c_ssize_t
        if args.demo:
            user32.LoadIconW.argtypes = [W.HINSTANCE, C.c_void_p]
            user32.LoadIconW.restype = W.HICON
            default_icon = user32.LoadIconW(None, 32512)  # IDI_APPLICATION
            assert default_icon
        deadline = time.monotonic() + 35
        while time.monotonic() < deadline:
            msg = W.MSG()
            for _ in range(100):
                if not user32.PeekMessageW(C.byref(msg), None, 0, 0, 1):
                    break
                user32.TranslateMessage(C.byref(msg))
                user32.DispatchMessageW(C.byref(msg))
            timer()
            if demo_backend:
                next(demo_backend, None)
            user32.SetForegroundWindow(owner_window)
            # Owned floating windows must remain above their owner in the Z order.
            handles = []
            current = user32.GetWindow(owner_window, 0)  # GW_HWNDFIRST
            while current:
                handles.append(current)
                current = user32.GetWindow(current, 2)  # GW_HWNDNEXT
            for handle in handles:
                class_name = C.create_unicode_buffer(128)
                user32.GetClassNameW(handle, class_name, 128)
                process_id = W.DWORD()
                user32.GetWindowThreadProcessId(handle, C.byref(process_id))
                if process_id.value == os.getpid() and class_name.value == 'ReaWebAPI.Window' and handle not in docked:
                    captured_seen |= window_info(handle, 0) == 1 and window_info(handle, 1) == 1
                    assert user32.GetWindowLongPtrW(handle, -8) == owner_window, (handle, owner_window, user32.GetWindowLongPtrW(handle, -8))
                    assert handles.index(handle) < handles.index(owner_window), 'App fell behind REAPER after focus changed'
            if args.demo or args.starter:
                for handle in set(handles) | docked.copy():
                    process_id = W.DWORD()
                    user32.GetWindowThreadProcessId(handle, C.byref(process_id))
                    if process_id.value != os.getpid():
                        continue
                    title = C.create_unicode_buffer(256)
                    user32.GetWindowTextW(handle, title, 256)
                    if title.value.startswith(('DEMO FAIL:', 'STARTER FAIL:')):
                        raise AssertionError(title.value)
                    if args.demo and title.value.startswith('FAVICON:') and int(title.value.split(':')[1]) not in favicon_icons:
                        step = int(title.value.split(':')[1])
                        small = user32.SendMessageW(handle, 0x7F, 0, 0)
                        large = user32.SendMessageW(handle, 0x7F, 1, 0)
                        previous = favicon_icons.get(step - 1)
                        hidden = step in (7, 8, 10)
                        if step == 3:
                            correct = small == large == default_icon
                        elif hidden:
                            correct = not small and not large
                        else:
                            correct = bool(small and large and default_icon not in (small, large))
                        if hidden or step in (9, 11):
                            # WinIcon keeps the floating caption frame stable even when visible.
                            correct = correct and bool(user32.GetWindowLongPtrW(handle, -20) & 1)
                            assert user32.GetWindowLongPtrW(handle, -16) & 0x80000, 'System menu was removed'
                        if step in (2, 5):
                            correct = correct and small != previous
                        elif step == 6:
                            correct = correct and small == previous
                        if correct and step not in favicon_icons:
                            favicon_icons[step] = small
                            (folder / f'favicon-{step}.ok').write_text('ok', encoding='utf-8')
                    if not title.value.startswith('NATIVE DOCK:') or (handle, title.value) in native_steps:
                        continue
                    native_steps.add((handle, title.value))
                    if args.starter and title.value in ('NATIVE DOCK:1', 'NATIVE DOCK:3'):
                        assert user32.GetWindowLongPtrW(handle, -16) & 0x01000000, 'Starter lost its maximized floating state'
                    assert not user32.GetDlgItem(handle, 0x1800), 'Removed docking toolbar is still present'
                    viewport = json.loads((folder / ('viewport-' + title.value.split(':')[1] + '.json')).read_text())
                    client = W.RECT()
                    assert user32.GetClientRect(handle, C.byref(client))
                    page_width = client.right
                    divider = user32.FindWindowExW(handle, None, 'ReaWebAPI.DevTools.Splitter', None)
                    if divider and user32.IsWindowVisible(divider):
                        split = W.RECT()
                        assert user32.GetWindowRect(divider, C.byref(split))
                        origin = W.POINT(split.left, split.top)
                        assert user32.ScreenToClient(handle, C.byref(origin))
                        page_width = origin.x
                        assert 0 < page_width < client.right
                    assert abs(viewport['width'] * viewport['scale'] - page_width) <= 1, (viewport, page_width)
                    assert abs(viewport['height'] * viewport['scale'] - client.bottom) <= 1, (viewport, client.bottom)
                    if args.demo:
                        assert user32.SendMessageW(handle, 0x7F, 0, 0), 'Demo small window icon is missing'
                        assert user32.SendMessageW(handle, 0x7F, 1, 0), 'Demo large window icon is missing'
                    user32.SendMessageW(handle, 0x112, 0x1800, 0)  # Title-bar system menu.
            if not any(is_open(window) for window in ids) and not docked:
                break
            time.sleep(0.01)
        assert captured_seen, 'Native keyboard capture hook was not active'
        diagnostics = C.CFUNCTYPE(C.c_char_p, C.c_int)(registrations[b'API_ReaWeb_GetDiagnostics'])
        assert (name_calls == 0 if args.empty else name_calls == 1 if args.modern else name_calls > 0 if args.demo or args.starter or args.studio else name_calls == 4) and not any(is_open(window) for window in ids), (name_calls, messages, [diagnostics(id) for id in ids])
        if args.demo:
            assert json.loads(diagnostics(ids[0]))['window']['title'] == 'DEMO PASS'
            assert set(favicon_icons) == set(range(1, 12)), favicon_icons
            print('Window icons: favicon sync, explicit override, hidden replacement, docking restoration and reload persistence passed')
            assert cursor_value == 7.25 and pan_value == 0 and volume_value == 1 and color_value == 0
            assert not buffers, 'Leaked a registered native buffer'
            print('Demo debug log: Lua selection snapshot, console mirror and clear passed' + ('' if args.empty else ', including confirmed volume and pan changes'))
            print('Shipped demo: managed DevTools layout opened, project settings returned 200 and no CSP violations')
            print('Shipped demo: Lua backend, project, cursor, GUID/RECT and docking passed' +
                  (' (empty project)' if args.empty else ', including markers, FX, color, binary resize and audio array'))
        if args.studio:
            assert json.loads(diagnostics(ids[0]))['window']['title'] == 'STUDIO PASS'
            assert extra_calls == set(), extra_calls
            print('Runtime Studio: theme, selected track, peak meter, resize, docking, diagnostics and reload state persistence passed')
        elif args.modern:
            assert json.loads(diagnostics(ids[0]))['window']['title'] == 'MODERN PASS'
            assert extra_calls == {'project'}, extra_calls
            if args.dev: print('Development mode: loopback entry, Vite modules, HTTP fetch, Worker and live CSS HMR passed')
            print('Modern template: IIFE/CSS, local resources, Blob Worker, 100KB binary file round-trip, managed Undo and docking passed')
        elif args.starter:
            assert json.loads(diagnostics(ids[0]))['window']['title'] == 'STARTER PASS'
            assert extra_calls == set(), extra_calls
            print('SDK starter: capability handshake, selected/empty track, refresh, docking, layout and close passed')
        elif args.demo:
            expected = {'project', 'cursor', 'beats'}
            if not args.empty:
                expected.update({'markers', 'color', 'fx', 'binary-resize', 'array-write', 'accessor-release'})
            assert extra_calls == expected, extra_calls
        else:
            assert extra_calls == {'project'}, extra_calls
        timer()
        assert not docked and not dock_failures and dock_events.count('dock') == window_count * (3 if args.demo else 2), (docked, dock_events, dock_failures)
        if not (args.demo or args.starter or args.modern or args.studio):
            assert sorted(messages) == [f'[ReaWebAPI] [App {id}] [info] Runtime log smoke\n' for id in ids], messages
            assert get_error() == saved_error, 'Runtime logs overwrote the last host error'
        elif args.demo:
            assert len(messages) == 2 and '[LOG] REAPER console output enabled.' in messages[0], messages
            assert '[PROJECT] "API 工程.rpp" · Cursor 1.250 s' in messages[1], messages
            assert get_error() == saved_error, 'Demo logs overwrote the last host error'
        else:
            assert not messages, messages
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            states = [json.loads(file.read_text(encoding='utf-8')) for file in state_files]
            if all(state['placement']['x'] != 900000 and state['docked'] for state in states): break
            timer(); time.sleep(.01)
        assert all(state['placement']['x'] != 900000 and state['docked'] for state in states), states
        assert states[0]['placement']['maximized'] is (not args.studio), states
        assert (root / 'ReaWebAPI' / 'WebViewData').is_dir()
        assert not list((root / 'ReaWebAPI' / 'Apps').glob('*/WebViewData'))
        if not (args.demo or args.starter or args.modern or args.studio):
            for id in ids:
                assert (folder / f'cleanup-{id}.txt').read_text() == 'close saved'
            print('Runtime SDK: native geometry, theme, meter and async reload/close persistence passed')
        print('WebView2: JS round-trip, Unicode, multi-window, shared UDF, dock/undock, owner restoration and close cleanup passed')
    print('Plugin ABI: exports, API registration, vararg wrapper, error retention and unload passed')
finally:
    if demo_backend:
        demo_backend.close()
    if server_process:
        server_process.terminate()
        server_process.wait(timeout=10)
    entry(None, None)
    if owner_window:
        user32.DestroyWindow(owner_window)
    assert not registrations
