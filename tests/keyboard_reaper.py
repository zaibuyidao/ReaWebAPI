"""Native Windows/Linux keyboard acceptance in an isolated REAPER profile."""
import argparse, ctypes as C, json, os, shutil, subprocess, sys, time, traceback
from collections import deque
from ctypes import wintypes as W
from pathlib import Path
PAGE = '''<!doctype html><meta charset="utf-8"><title>Keyboard acceptance</title>
<input id="slider" type="range"><input id="text"><textarea id="area"></textarea>
<div id="edit" contenteditable="true"><span>Editable</span></div><button id="button">Button</button>
<div id="shadow"></div><div id="closed"></div><script>
window.keys=[];
for(const type of ['keydown','keyup']) addEventListener(type,e=>keys.push([type,e.code,e.isTrusted]));
window.openInput=document.querySelector('#shadow').attachShadow({mode:'open'}).appendChild(document.createElement('input'));
window.closedInput=document.querySelector('#closed').attachShadow({mode:'closed'}).appendChild(document.createElement('input'));
(async()=>{
  await reaper.lifecycle.ready;
  await reaper.events.on('message', async text=>{
    const {probe}=JSON.parse(text);
    if(typeof probe!=='string')return;
    let result;
    try { result={value:await (0,eval)(probe)}; }
    catch(error) { result={error:error.message}; }
    // The overlay's Lua backend owns ReaWeb_Receive. Keep probe replies separate.
    await reaper.native.run('return SetExtState(...input)', ['KeyboardProbe','reply',JSON.stringify(result),false]);
  });
  await reaper.native.run('return SetExtState(...input)', ['KeyboardProbe','id',String((await reaper.window.getState()).id),false]);
})();
</script>'''
LUA = '''local root = ROOT
local id,track,fx,waiting
local started=assert(io.open(root..'/lua-ready','w'));started:write('ready');started:close()
local function reply(value)
  local f=assert(io.open(root..'/reply.tmp','w'));f:write(tostring(value));f:close()
  os.rename(root..'/reply.tmp',root..'/reply.txt')
end
local function tick()
  local ok,err=pcall(function()
    if waiting then
      local text=reaper.GetExtState('KeyboardProbe','reply')
      if text~='' then waiting=false;reply(text) end
      return
    end
    local f=io.open(root..'/command.txt','r');if not f then return end
    local text=f:read('*a');f:close();os.remove(root..'/command.txt')
    local op,arg=text:match('^([^|]+)|(.*)$')
    if op=='open' then
      if id and reaper.ReaWeb_IsOpen(id) then reaper.ReaWeb_Close(id) end
      reaper.DeleteExtState('KeyboardProbe','id',false)
      id=reaper.ReaWeb_OpenEx(root..'/Scripts/Keyboard/index.html',arg)
      assert(id>0,reaper.ReaWeb_GetLastError());reply(id)
    elseif op=='overlay' then
      local directory=root..'/Scripts/Keyboard/'
      reaper.InsertTrackAtIndex(0,false)
      reaper.SetOnlyTrackSelected(reaper.GetTrack(0,0))
      dofile(directory..'reawebapi-overlay.lua')
      id=assert(tonumber(reaper.GetExtState('ReaWebAPI.OverlayDemo',directory)))
      reply(id)
    elseif op=='jsfx' then
      if not track then
        reaper.InsertTrackAtIndex(0,false);track=reaper.GetTrack(0,0)
        fx=reaper.TrackFX_AddByName(track,'keyboard/probe.jsfx',false,-1);assert(fx>=0,'Missing probe JSFX')
      end
      reaper.TrackFX_Show(track,fx,tonumber(arg));reply(true)
    elseif op=='ready' then
      -- The previous editor's ID can outlive its window during a JSFX switch.
      id=tonumber(reaper.GetExtState('KeyboardProbe','id'))
      reply(id and reaper.ReaWeb_IsReady(id) and id or 0)
    elseif op=='eval' then
      reaper.DeleteExtState('KeyboardProbe','reply',false)
      assert(reaper.ReaWeb_Send(id,arg),reaper.ReaWeb_GetLastError());waiting=true
    elseif op=='focus' then reply(reaper.ReaWeb_Focus(id))
    elseif op=='cursor' then reaper.SetEditCurPos(tonumber(arg),false,false);reply(reaper.GetCursorPosition())
    elseif op=='state' then reply(reaper.GetCursorPosition())
    elseif op=='closefx' then reaper.TrackFX_Show(track,fx,2);reaper.TrackFX_Show(track,fx,0);reply(true)
    elseif op=='dock' then reply(reaper.ReaWeb_SetDocked(id,arg=='true'))
    end
  end)
  if not ok then reply('ERROR:'..tostring(err)) end
  reaper.defer(tick)
end
tick()
'''


def file_operation(action, record):
    """Retry a busy Windows file, never a whole REAPER command."""
    deadline = time.monotonic() + 1
    logged = False
    while True:
        try:
            return action()
        except OSError as error:
            # open() can translate sharing violations to EACCES without winerror.
            code = getattr(error, 'winerror', None)
            busy = code in (32, 33) or (sys.platform == 'win32' and isinstance(error, PermissionError))
            if not busy or time.monotonic() >= deadline:
                raise
            if not logged:
                record('file-busy', path=error.filename, winerror=code, errno=error.errno)
                logged = True
            time.sleep(.025)


class WindowsKeyboard:
    """Observe both the REAPER root and the focused WebView2 child."""
    class GUIThreadInfo(C.Structure):
        _fields_ = [('size', W.DWORD), ('flags', W.DWORD)] + [
            (name, W.HWND) for name in ('active', 'focus', 'capture', 'menu', 'move', 'caret')
        ] + [('rect', W.RECT)]

    def __init__(self, user, process, command, evaluate, record, overlay):
        self.user, self.process = user, process
        self.command, self.evaluate, self.record = command, evaluate, record
        self.overlay = overlay
        self.window = self.view = None
        self.held = []
        user.GetGUIThreadInfo.argtypes = [W.DWORD, C.POINTER(self.GUIThreadInfo)]
        user.IsChild.argtypes = [W.HWND, W.HWND]
        user.GetForegroundWindow.restype = W.HWND
        user.GetWindowThreadProcessId.argtypes = [W.HWND, C.POINTER(W.DWORD)]
        user.GetAncestor.argtypes = [W.HWND, W.UINT]
        user.GetAncestor.restype = W.HWND
        user.SetForegroundWindow.argtypes = [W.HWND]
        user.IsWindowVisible.argtypes = [W.HWND]
        user.GetClassNameW.argtypes = [W.HWND, W.LPWSTR, C.c_int]
        user.keybd_event.argtypes = [C.c_ubyte, C.c_ubyte, C.c_uint32, C.c_size_t]

    def owner(self, hwnd):
        pid = W.DWORD()
        if hwnd:
            self.user.GetWindowThreadProcessId(hwnd, C.byref(pid))
        return pid.value

    def kind(self, hwnd):
        name = C.create_unicode_buffer(128)
        if hwnd:
            self.user.GetClassNameW(hwnd, name, len(name))
        return name.value

    def snapshot(self):
        user = self.user
        foreground = user.GetForegroundWindow()
        info = self.GUIThreadInfo()
        info.size = C.sizeof(info)
        user.GetGUIThreadInfo(0, C.byref(info))
        # The browser child belongs to a WebView2 process. Check ancestry,
        # not equality with REAPER's PID, for the actual keyboard focus.
        ready = bool(self.view and foreground == self.window == info.active
                     and self.owner(self.view) == self.process.pid
                     and user.IsWindowVisible(self.view) and user.IsChild(self.view, info.focus))
        return dict(window=self.window, view=self.view, foreground=foreground,
                    pid=self.owner(foreground), foregroundClass=self.kind(foreground),
                    focus=info.focus, focusClass=self.kind(info.focus), ready=ready)

    def foreground(self, hwnd):
        user = self.user
        assert hwnd and self.owner(hwnd) == self.process.pid, 'Invalid REAPER target'
        if user.GetForegroundWindow() == hwnd:
            return
        current = C.WinDLL('kernel32').GetCurrentThreadId()
        threads = {user.GetWindowThreadProcessId(h, None) for h in (user.GetForegroundWindow(), hwnd) if h}
        attached = []
        try:
            for thread in threads - {current, 0}:
                if user.AttachThreadInput(current, thread, True):
                    attached.append(thread)
            self.record('activate', window=hwnd, accepted=bool(user.SetForegroundWindow(hwnd)))
        finally:
            for thread in reversed(attached):
                user.AttachThreadInput(current, thread, False)

    def activate(self):
        user = self.user
        views, mains = [], []

        @C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
        def child(hwnd, _):
            if self.kind(hwnd) == 'ReaWebAPI.Window' and user.IsWindowVisible(hwnd) and self.owner(hwnd) == self.process.pid:
                views.append(hwnd)
            return True

        @C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
        def top(hwnd, _):
            if self.owner(hwnd) == self.process.pid:
                if self.kind(hwnd) == 'REAPERwnd':
                    mains.append(hwnd)
                child(hwnd, 0)
                user.EnumChildWindows(W.HWND(hwnd), child, 0)
            return True

        # A page can finish its bridge handshake before its first visible frame.
        deadline = time.monotonic() + 3
        while not views:
            mains.clear()
            user.EnumWindows(top, 0)
            if not views:
                if time.monotonic() >= deadline or self.process.poll() is not None:
                    raise AssertionError('No visible test WebView')
                time.sleep(.03)
        # The overlay remains the input target when a second FX window opens.
        self.view = self.view if self.overlay and self.view in views else views[0]
        self.window = user.GetAncestor(self.view, 2)  # GA_ROOT
        if self.overlay and mains:
            self.foreground(mains[0])
        self.foreground(self.window)
        self.wait_focus(page=False)

    def wait_focus(self, page=True):
        deadline = time.monotonic() + 3
        stable, since, retries = None, 0, 0
        while True:
            state = self.snapshot()
            now = time.monotonic()
            if now >= deadline or self.process.poll() is not None:
                raise AssertionError(('Test focus did not stabilize', state))
            if state['pid'] not in (0, self.process.pid):
                # Only a different process taking the foreground permits
                # reactivation. Never retry a key or a delivery assertion.
                if retries == 2:
                    raise AssertionError(('External foreground interference', state))
                retries += 1
                self.record('external-focus', attempt=retries, **state)
                self.foreground(self.window)
                if page:
                    self.command('focus')
                stable = None
            elif not page and state['foreground'] == self.window:
                return
            elif state['ready']:
                if state['focus'] != stable:
                    stable, since = state['focus'], now
                elif now - since >= .05:
                    dom = self.evaluate('({focused:document.hasFocus(),element:document.activeElement?.id})')
                    # The page query crosses the Lua bridge. Focus may have
                    # changed while Python was waiting for the reply.
                    after = self.snapshot()
                    if dom['focused'] and after['ready'] and after['focus'] == stable:
                        self.record('ready', dom=dom, **after)
                        return after
                    stable = None
            else:
                stable = None
            time.sleep(.015)

    def send(self, key, down):
        flags = (0 if down else 2) | (1 if key in range(33, 41) else 0)
        self.user.keybd_event(key, self.user.MapVirtualKeyW(key, 0), flags, 0)

    def native_key(self, key, down):
        state = self.wait_focus() if down and not self.held else self.snapshot()
        valid = state['ready'] and self.user.GetForegroundWindow() == self.window
        if down and valid:
            self.send(key, True)
            if key not in self.held:
                self.held.append(key)
        elif not down and key in self.held:
            # Always balance our own presses, including modifiers on failure.
            self.send(key, False)
            self.held.remove(key)
        self.record('key', key=key, down=down, valid=valid, **state)
        if not valid:
            raise AssertionError(('Focus lost during input', key, down, state))

    def release(self):
        while self.held:
            self.send(self.held.pop(), False)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ['reaper','extension','output']: parser.add_argument('--'+name,type=Path,required=True)
    parser.add_argument('--app-only',action='store_true')
    parser.add_argument('--overlay',action='store_true',help='Exercise the SVG overlay example and Main shortcut routing')
    args=parser.parse_args(); root=args.output.resolve();root.mkdir(parents=True,exist_ok=False)
    (root/'UserPlugins').mkdir();shutil.copy2(args.extension,root/'UserPlugins'/args.extension.name)
    if sys.platform.startswith('linux'):
        arch = args.extension.stem.removeprefix('reaper_reawebapi-')
        helper = args.extension.parent / ('reawebapi-webview-' + arch)
        shutil.copy2(helper, root/'UserPlugins'/helper.name)
        (root/'UserPlugins'/helper.name).chmod(0o755)
        # Exercise the packaged WebKitGTK runtime when testing a release build.
        runtime = args.extension.parent / ('reawebapi-webkit-' + arch)
        if runtime.is_dir():
            (root/'UserPlugins'/runtime.name).symlink_to(runtime.resolve(), target_is_directory=True)
    for name in ['reaper-install-rev.txt','reaper-license.rk']:
        source=args.reaper.resolve().parent/name
        if source.is_file():shutil.copy2(source,root/name)
    config='[REAPER]\nloadlastproj=0\nshowlastproj=0\nsplash=0\nverchk=0\nvst_scan=0\nhasrecentlyopened=1\nerrnowarn=5\nnewprojdo=0\n'
    config+=('[audioconfig]\nmode=4\nwaveout_devicein=-1\nwaveout_deviceout=0\n' if sys.platform=='win32' else 'linux_audio_mode=3\nlinux_audio_srate=48000\nlinux_audio_bsize=512\nlinux_audio_nch_out=2\n')
    (root/'EmptyVST').mkdir()
    config=config.replace('vst_scan=0\n','vst_scan=0\nvstfullstate=49989\nvstpath64='+str(root/'EmptyVST')+'\n')
    if sys.platform=='win32': config+='waveout_srate=48000\nwaveout_bps=16\nwaveout_bs=256\nwaveout_numblocks=4\nwaveout_nch_out=2\n'
    if sys.platform!='win32':config=config.replace('[REAPER]','[reaper]')
    config+='\nvstpath='+str(root/'EmptyVST')+'\n' if sys.platform!='win32' else ''
    (root/'reaper.ini').write_text(config)
    # A custom Space action makes hard-coded Play/Stop routing fail this test.
    (root/'reaper-kb.ini').write_text('KEY 1 32 40042 0\n')
    if args.overlay:
        (root/'reaper-kb.ini').write_text(''.join(f'KEY {flags} {key} 40042 0\n' for flags,key in [(1,32),(1,65),(5,65),(9,65),(13,65),(17,65),(1,37),(1,119)]))
    for folder in ['Scripts/Keyboard','Effects/keyboard']:
        path=root/folder;path.mkdir(parents=True);(path/'index.html').write_text(PAGE,encoding='utf-8')
    if args.overlay:
        example=Path(__file__).resolve().parents[1]/'examples/windows/overlay'
        shutil.copy2(example/'reawebapi-overlay.lua',root/'Scripts/Keyboard')
        for source in example.iterdir():
            if source.suffix in ['.html','.js','.css']:shutil.copy2(source,root/'Scripts/Keyboard'/source.name)
        with (root/'Scripts/Keyboard/index.html').open('a',encoding='utf-8') as page:
            page.write(PAGE[PAGE.index('<script>'):].replace("window.openInput=", "document.body.insertAdjacentHTML('beforeend','<div id=shadow></div><div id=closed></div>');window.openInput="))
    effect=root/'Effects/keyboard'
    shutil.copy2(Path(__file__).resolve().parents[1]/'runtime/jsfx-webui.mjs',effect/'jsfx-webui.mjs')
    with (effect/'index.html').open('a') as page:
        page.write("<script type=\"module\">import {connectJSFX} from './jsfx-webui.mjs';window.jsfx=await connectJSFX(reaper);</script>")
    (effect/'probe.jsfx').write_text('desc:Keyboard acceptance\nslider1:0.5<0,1,0.01>Gain\n@sample\nspl0*=slider1;spl1*=slider1;\n')
    (root/'launch.lua').write_text(LUA.replace('ROOT',json.dumps(root.as_posix())),encoding='utf-8')
    (effect/'probe.json').write_text(json.dumps(dict(schema=1,JSFX_WebUI=dict(entry='index.html',width=640,height=420))))
    if sys.platform=='win32':
        user=C.WinDLL('user32')
        codes=dict(space=32,enter=13,shift=16,ctrl=17,alt=18,a=65,left=37,f8=119)
    else:
        def activate(): pass
        x11=C.CDLL('libX11.so.6');xtst=C.CDLL('libXtst.so.6');x11.XOpenDisplay.restype=C.c_void_p
        display=x11.XOpenDisplay(None);assert display,'No X11 display'
        x11.XKeysymToKeycode.argtypes=[C.c_void_p,C.c_ulong];x11.XKeysymToKeycode.restype=C.c_ubyte
        x11.XFlush.argtypes=[C.c_void_p];xtst.XTestFakeKeyEvent.argtypes=[C.c_void_p,C.c_uint,C.c_int,C.c_ulong]
        def native_key(key,down):
            xtst.XTestFakeKeyEvent(display,x11.XKeysymToKeycode(display,key),down,0);x11.XFlush(display)
        codes=dict(space=32,enter=0xff0d,shift=0xffe1,ctrl=0xffe3,alt=0xffe9,a=97,left=0xff51,f8=0xffc5)
        x11.XGetInputFocus.argtypes=[C.c_void_p,C.POINTER(C.c_ulong),C.POINTER(C.c_int)]
        def native_focus():
            window=C.c_ulong();revert=C.c_int();x11.XGetInputFocus(display,C.byref(window),C.byref(revert))
            return hex(window.value)
        def reopen_while_busy():
            import signal
            # Pause only the WebKit child of this isolated REAPER instance.
            # The focused X11 window must outlive the 250 ms docking timeout.
            window=native_focus()
            pid=int(subprocess.check_output(['xdotool','getwindowpid',window]))
            if not (Path('/proc')/str(pid)/'exe').samefile(root/'UserPlugins'/helper.name):
                raise AssertionError('Expected focus on the test WebKit helper')
            def exists():
                return subprocess.run(['xdotool','getwindowgeometry',window],capture_output=True).returncode==0
            os.kill(pid,signal.SIGSTOP)
            try:
                command('open','{}')
                time.sleep(.6)
                assert exists(), 'Host destroyed the focused WebView before it detached'
            finally:
                os.kill(pid,signal.SIGCONT)
            wait(lambda:int(command('ready'))>0)
            wait(lambda:not exists())
            command('focus');wait(lambda:evaluate('document.hasFocus()'))
    def wait(fn,timeout=25):
        end=time.monotonic()+timeout
        while time.monotonic()<end:
            if process.poll() is not None: raise RuntimeError("REAPER exited: "+str(process.returncode))
            value=fn()
            if value:return value
            time.sleep(.03)
        raise AssertionError('Timed out')
    keyboard = None
    history = deque(maxlen=48)
    started = time.monotonic()
    def record(event, **fields):
        row = dict(seconds=round(time.monotonic()-started, 4), event=event, **fields)
        history.append(row)
        if event in ('external-focus', 'file-busy'):
            print(json.dumps(row), file=sys.stderr, flush=True)

    reply, temp = root/'reply.txt', root/'command.tmp'
    def command(op,arg=''):
        if keyboard and op != 'eval':
            record('command', op=op, argument=arg)
        file_operation(lambda: reply.unlink(missing_ok=True), record)
        file_operation(lambda: temp.write_text(op+'|'+str(arg),encoding='utf-8'), record)
        file_operation(lambda: temp.replace(root/'command.txt'), record)
        def read_reply():
            try:return file_operation(lambda: reply.read_text(encoding='utf-8'), record)
            except FileNotFoundError:return None
            except PermissionError:
                if keyboard:raise
                return None
        value=wait(read_reply)
        if keyboard and op != 'eval':
            record('reply', op=op, response=value[:256])
        assert not value.startswith('ERROR:'),value
        return value
    def evaluate(script):
        result=json.loads(command('eval',json.dumps(dict(probe=script))));assert 'error' not in result,result
        if keyboard:
            record('page', probe=script[:160], response=str(result.get('value'))[:512])
        return result.get('value')
    def focus_page(delay=.3):
        if keyboard:
            activate()
            command('focus')
            keyboard.wait_focus()
        else:
            command('focus');time.sleep(delay)
    def set_docked(docked):
        changed=evaluate('reaper.window.isDocked()')!=docked
        reply=command('dock',str(docked).lower())
        assert reply==str(docked).lower(),reply
        wait(lambda:evaluate('reaper.window.isDocked()')==docked)
        # Let X11 finish reparenting the WebView. Focusing it a second time
        # can give its native parent the keyboard while the DOM still has focus.
        if changed and sys.platform.startswith('linux'):time.sleep(.4)
        if keyboard:
            focus_page()
            return
        if not changed or not evaluate('document.hasFocus()'):
            focus_page()
        wait(lambda:evaluate('document.hasFocus()'))
    def press(name,shift=False):
        if not keyboard:
            assert evaluate('document.hasFocus()'), 'Native input requires an active WebView'
        if shift:native_key(codes['shift'],True)
        native_key(codes[name],True);time.sleep(.08);native_key(codes[name],False)
        if shift:native_key(codes['shift'],False)
        time.sleep(.3)
    def reload_page(jsfx=False):
        evaluate('reaper.native.run("return DeleteExtState(...input)",["KeyboardProbe","id",false])')
        evaluate('setTimeout(()=>location.reload(),800);true');time.sleep(1)
        wait(lambda:int(command('ready'))>0)
        if jsfx:wait(lambda:evaluate('!!window.jsfx'))
        focus_page()
    report=[]
    with (root/'process.log').open('w') as log:
        process=subprocess.Popen([str(args.reaper.resolve()),'-newinst','-cfgfile',str(root/'reaper.ini'),'-new','-ignoreerrors','-nosplash',str(root/'launch.lua')],stdout=log,stderr=log)
        try:
            if sys.platform == 'win32':
                keyboard = WindowsKeyboard(user, process, command, evaluate, record, args.overlay)
                activate, native_key = keyboard.activate, keyboard.native_key
            wait(lambda:(root/'lua-ready').exists(),120)
            if sys.platform.startswith('linux') and not (root/'reaper-license.rk').exists():
                # Use client coordinates so window manager decorations do not shift the click.
                time.sleep(12)
                about=subprocess.run(['xdotool','search','--onlyvisible','--pid',str(process.pid),'--name','About REAPER'],capture_output=True,text=True)
                if about.returncode==0:
                    for hwnd in about.stdout.split():
                        geometry=dict(line.split('=',1) for line in subprocess.check_output(['xdotool','getwindowgeometry','--shell',hwnd],text=True).splitlines() if '=' in line)
                        subprocess.run(['xdotool','mousemove','--window',hwnd,str(int(geometry['WIDTH'])-85),str(int(geometry['HEIGHT'])-27),'click','1'],check=True)
                    time.sleep(.5)
            if args.overlay:
                from overlay_acceptance import run
                run(locals())
                return
            for mode in ([] if args.app_only else ['default',True,False]):
                ui=dict(entry='index.html',width=640,height=420)
                if mode!='default':ui['dawKeyboard']=mode
                (effect/'probe.json').write_text(json.dumps(dict(schema=1,JSFX_WebUI=ui)))
                for floating in [False,True]:
                    command('jsfx',3 if floating else 1)
                    if keyboard:activate()
                    else:time.sleep(.8)
                    wait(lambda:int(command('ready'))>0)
                    wait(lambda:evaluate('!!window.jsfx'))
                    focus_page(.4)
                    if not keyboard:wait(lambda:evaluate('document.hasFocus()'))
                    evaluate("document.querySelector('#text').focus();keys=[];true");press('enter')
                    assert len(evaluate('keys'))==2, 'Native input did not reach the page'
                    for target in ["document.querySelector('#slider')","document.querySelector('#button')","document.querySelector('#text')","document.querySelector('#area')","document.querySelector('#edit')",'openInput','closedInput']:
                        editable=target not in ["document.querySelector('#slider')","document.querySelector('#button')"]
                        evaluate(f'{target}.focus();keys=[];true');command('cursor',12);press('space')
                        host=mode is not False and not editable;position=float(command('state'));keys=evaluate('keys')
                        assert position==(0 if host else 12),(mode,floating,target,position,keys)
                        assert len(keys)==(0 if host else 2),(mode,target,keys)
                    evaluate("document.querySelector('#slider').focus();keys=[];true");command('cursor',12);press('space',shift=True)
                    assert float(command('state'))==12
                    if mode=='default' and not floating:
                        evaluate("document.querySelector('#slider').focus();keys=[];true")
                        native_key(codes['space'],True);time.sleep(.8)
                        command('cursor',12);native_key(codes['space'],True);time.sleep(.2)
                        repeat_position=float(command('state'))
                        native_key(codes['shift'],True);command('cursor',12)
                        native_key(codes['space'],True);time.sleep(.2)
                        native_key(codes['space'],False);native_key(codes['shift'],False);time.sleep(.2)
                        assert float(command('state'))==repeat_position, ('Held Space changed shortcut ownership after Shift',repeat_position)
                    report.append(dict(mode=mode,floating=floating,modifiedKeys=evaluate('keys'),passed=True))
                    initial=mode is not False
                    before=(effect/'probe.json').read_bytes()
                    for enabled in [not initial,initial]:
                        assert evaluate('reaper.window.setDawKeyboard('+str(enabled).lower()+')')==enabled
                        for target,editable in [("document.querySelector('#button')",False),('closedInput',True)]:
                            evaluate(f'{target}.focus();keys=[];true');command('cursor',12);press('space')
                            host=enabled and not editable
                            assert float(command('state'))==(0 if host else 12)
                            assert len(evaluate('keys'))==(0 if host else 2)
                    evaluate('reaper.window.setDawKeyboard('+str(not initial).lower()+')')
                    reload_page(True)
                    assert evaluate('reaper.window.getState().then(s=>s.dawKeyboard)')==initial
                    assert (effect/'probe.json').read_bytes()==before
                    report.append(dict(jsfxDynamic=True,mode=mode,floating=floating,reload=initial,passed=True))
                    command('closefx');time.sleep(.6)
            command('open','{}');wait(lambda:int(command('ready'))>0);focus_page()
            assert evaluate('reaper.window.getState().then(s=>s.dawKeyboard)') is False
            if sys.platform.startswith('linux'):
                reopen_while_busy()
                report.append(dict(reopenWhileBusy=True,passed=True))
            for initial in [True,False,None]:
                config={}
                if initial is not None:config['dawKeyboard']=initial
                command('open',json.dumps(config));wait(lambda:int(command('ready'))>0)
                focus_page();expected=initial is True
                assert evaluate('reaper.window.getState().then(s=>s.dawKeyboard)')==expected
                evaluate("document.querySelector('#button').focus();keys=[];true");command('cursor',12);press('space')
                assert float(command('state'))==(0 if expected else 12)
                evaluate('reaper.window.setDawKeyboard('+str(not expected).lower()+')')
                reload_page()
                assert evaluate('reaper.window.getState().then(s=>s.dawKeyboard)')==expected
                report.append(dict(appConfig=initial,reload=expected,passed=True))
            for docked in [False,True]:
                set_docked(docked)
                for capture in [True,False]:
                    evaluate('reaper.window.setKeyboardCapture('+str(capture).lower()+')')
                    baseline=[]
                    for enabled in [False,True,False]:
                        evaluate('reaper.window.setDawKeyboard('+str(enabled).lower()+')')
                        state=evaluate('reaper.window.getState()')
                        assert state['dawKeyboard']==enabled and state['keyboardCapture']==capture,state
                        actual=[]
                        for target in ["document.querySelector('#slider')","document.querySelector('#button')","document.querySelector('#text')","document.querySelector('#area')","document.querySelector('#edit')",'openInput','closedInput']:
                            editable=target not in ["document.querySelector('#slider')","document.querySelector('#button')"]
                            evaluate(f'{target}.focus();keys=[];true');command('cursor',12);press('space')
                            position=float(command('state'));keys=evaluate('keys');actual.append([position,keys])
                            if enabled:
                                assert position==(12 if editable else 0),(docked,capture,target,position,keys)
                                assert len(keys)==(2 if editable else 0),(docked,capture,target,keys)
                        if not enabled:
                            if baseline:assert actual==baseline,(docked,capture,actual,baseline)
                            else:baseline=actual
                        report.append(dict(appRouting=True,docked=docked,capture=capture,enabled=enabled,controls=actual,passed=True))
            evaluate('reaper.window.setKeyboardCapture(true)')
            for docked in [False,True,False,True,False]:
                set_docked(docked)
                evaluate("document.querySelector('#text').focus();keys=[];true")
                for _ in range(3):press('enter')
                actual=dict(keys=evaluate('keys'),focused=evaluate('document.hasFocus()'))
                if sys.platform.startswith('linux'):actual['nativeFocus']=native_focus()
                expected=[['keydown','Enter',True],['keyup','Enter',True]]*3
                assert actual['keys']==expected and actual['focused'], actual
                evaluate('keys=[];true');press('a');press('space');press('enter',shift=True)
                keys=evaluate('keys')
                for code in ['KeyA','Space','Enter']:
                    assert [row for row in keys if row[1]==code]==[['keydown',code,True],['keyup',code,True]],keys
                assert evaluate('document.hasFocus()')
                report.append(dict(app=True,docked=docked,enterPairs=3,otherKeys=True,passed=True))
        except Exception as error:
            if keyboard:
                context = locals()
                failure = dict(error=str(error), traceback=traceback.format_exc(), pid=process.pid,
                               completed=len(report), focus=keyboard.snapshot(), recent=list(history),
                               held=list(keyboard.held),
                               case={k:context[k] for k in ('mode','floating','target','enabled','capture','docked')
                                     if k in context})
                try:
                    (root/'failure.json').write_text(json.dumps(failure, indent=2), encoding='utf-8')
                except OSError as log_error:
                    print('Could not write failure diagnostics:', log_error, file=sys.stderr)
            raise
        finally:
            if keyboard:
                keyboard.release()
            if sys.platform=='win32' and args.overlay:
                try:
                    from PIL import ImageGrab
                    ImageGrab.grab(all_screens=True).save(root/'desktop.png')
                except Exception:pass
            if sys.platform.startswith('linux'):
                try:
                    import gi
                    gi.require_version('Gdk','3.0')
                    from gi.repository import Gdk
                    screen=Gdk.get_default_root_window()
                    Gdk.pixbuf_get_from_window(screen,0,0,screen.get_width(),screen.get_height()).savev(str(root/'desktop.png'),'png',[],[])
                except Exception: pass
            (root/'result.json').write_text(json.dumps(report,indent=2));process.terminate();process.wait(timeout=10)
            (root/'reaper-license.rk').unlink(missing_ok=True)
    print(json.dumps(report),flush=True)
if __name__=='__main__':main()
