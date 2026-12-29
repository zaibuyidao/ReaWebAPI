"""Exercise ordinary Web, JSFX WebUI and default Native access in REAPER."""
import argparse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time


ORDINARY = """<script type="module">
import {checkEmbeds} from './embeds.js';
const check=(ok,message)=>{if (!ok) throw Error(message)};
try {
  await reaper.lifecycle.ready;
  check(await reaper.native.run('return CountTracks(0);')===1,'Native read via ordinary Web');
  const stage=await reaper.fs.readText('stage');
  if(stage==='1') await checkEmbeds();
  const window=reaper.window;
  check(!await window.isDocked(),'initial window is docked');
  check(await window.setDocked(true) && await window.isDocked(),'dock readback');
  await reaper.fs.writeText('docked-'+stage,'true');
  while (!(await reaper.fs.stat('undock-'+stage)).exists)
    await new Promise(resolve=>setTimeout(resolve,50));
  check(!await window.setDocked(false) && !await window.isDocked(),'undock readback');
  await reaper.fs.writeText('floating-'+stage,'true');
  while (!(await reaper.fs.stat('close-'+stage)).exists)
    await new Promise(resolve=>setTimeout(resolve,50));
  await window.close();
} catch(error) {
  await reaper.fs.writeText('error',JSON.stringify([error.code,error.message]));
}
</script>
"""

JSFX = """<script type="module">
import {connectJSFX} from './jsfx-webui.mjs';
import {checkEmbeds} from './embeds.js';
try {
  const fx=await connectJSFX();
  const params=fx.params;
  for (;;) {
    const stage=await reaper.fs.readText('stage');
    if(fx.active && !(await reaper.fs.stat('edited-'+stage)).exists) {
      const identity=await fx.getIdentity();
      if(identity.fxGuid.length!==16 || identity.fxLocation!=='track' || identity.fxIndex!==0 ||
          identity.sessionId!==params.snapshot.sessionId || identity.activation!==params.snapshot.activation)
        throw Error('Unexpected FX instance identity');
      if(stage==='1') await checkEmbeds();
      const volume=await reaper.native.run('const track=GetTrack(0,0); SetMediaTrackInfo_Value(track,"D_VOL",.875); return GetMediaTrackInfo_Value(track,"D_VOL")');
      if(volume!==.875 || !await reaper.native.has('Main_OnCommand')) throw Error('Default Native access in JSFX');
      const before=(await params.getState()).parameters[0].normalized;
      if(Math.abs(before-.25)>1e-6) throw Error('Initial JSFX parameter '+before);
      await params.beginEdit(0);
      await params.set(0,.6);
      await params.set(0,.8);
      await params.endEdit();
      const after=(await params.getState()).parameters[0].normalized;
      if(Math.abs(after-.8)>1e-6) throw Error('Edited JSFX parameter '+after);
      await reaper.fs.writeText('edited-'+stage,JSON.stringify([before,after]));
      if(stage==='2') break;
    }
    await new Promise(resolve=>setTimeout(resolve,100));
  }
} catch(error) {
  await reaper.fs.writeText('error',JSON.stringify([error.code,error.message]));
}
</script>
"""

TOOL = """<script type="module">
const check = (ok, message) => { if (!ok) throw Error(message); };
const native = reaper.native;
const direct = (api, ...args) => native.run(`return ${api}(...input);`, args);
const metrics = async () => (await reaper.debug.getDiagnostics()).nativeBridge;
async function rejects(callback, code = 'PERMISSION_DENIED') {
  try { await callback(); }
  catch (error) { if (error.code === code) return; throw error; }
  throw Error('Expected ' + code);
}
async function waitFor(path) {
  while (!(await reaper.fs.stat(path)).exists) await new Promise(resolve => setTimeout(resolve, 50));
}
try {
  check(typeof native.call === 'undefined', 'Only run executes SDK functions');
  await rejects(() => native.run({api:'CountTracks',args:[0]}), 'INVALID_ARGUMENT');
  const previous = sessionStorage.getItem('track-before-reload');
  if (!previous) {
    sessionStorage.setItem('track-before-reload', JSON.stringify(await native.run('return GetTrack(0, 0);')));
    location.reload();
  } else {
    const before = await metrics();
    check(await native.run('return CountTracks(0);') === 1, 'Direct read after reload');
    const afterDirect = await metrics();
    if (MEASURE) check(afterDirect.calls === before.calls + 1 && afterDirect.initMs === before.initMs, 'Direct execution started QuickJS');
    const counts = await native.run('const counts = []; for (let i = 0; i < 2; i++) counts.push(CountTracks(0)); return counts;');
    check(counts.length === 2 && counts.every(count => count === 1), 'Script loop read after reload');
    const afterScript = await metrics();
    if (MEASURE) check(afterScript.calls === afterDirect.calls + 2 && afterScript.initMs > afterDirect.initMs, 'Script execution did not report QuickJS initialization');
    else {
      const snapshot = await reaper.debug.getDiagnostics();
      check([before, afterDirect, afterScript].every(m => Object.values(m).every(n => n === 0)), 'Native diagnostics active in Off');
      check(!snapshot.bridgeHealth.enabled && snapshot.bridgeHealth.categories === 0 && !snapshot.recentLogs.length &&
        !Object.keys(snapshot.startup.milestones).length, 'Window diagnostics active in Off');
      setTimeout(() => { throw Error('Off test error'); }, 0);
    }
    check(await native.run('const CountTracks = () => 42; return CountTracks(0);') === 42, 'Local name was not respected');
    check(await native.run('return typeof r;') === 'undefined', 'Legacy script binding is still present');
    await reaper.fs.writeText('execution-paths.json', JSON.stringify({
      directInitMs: afterDirect.initMs - before.initMs,
      scriptInitMs: afterScript.initMs - afterDirect.initMs
    }));
    await rejects(() => direct('GetMediaTrackInfo_Value', JSON.parse(previous), 'D_VOL'), 'INVALID_HANDLE');
    const track = await direct('GetTrack', 0, 0);
    check(await direct('SetMediaTrackInfo_Value', track, 'D_VOL', .5), 'Direct write');
    const volume = await native.run('if (GetMediaTrackInfo_Value(input, "D_VOL") !== .5) return null; SetMediaTrackInfo_Value(input, "D_VOL", .75); return GetMediaTrackInfo_Value(input, "D_VOL")', track);
    check(volume === .75, 'run read and write');
    check(await native.has('ExecProcess') && await native.has('Main_OnCommand'), 'Default action access');
    const chunk = await native.run('return GetTrackStateChunk(input, null, 16384, false)', track);
    check(chunk.returnValue && chunk.out.strNeedBig.includes('<TRACK'), 'Default project-state access');
    await reaper.fs.writeText('default-access', 'true');
    await waitFor('limit');
    check(await direct('CountTracks', 0) === 1 && await native.run('return CountTracks(0) + 0;') === 1, 'Read and run override');
    const limitedTrack = await direct('GetTrack', 0, 0);
    await rejects(() => direct('SetMediaTrackInfo_Value', limitedTrack, 'D_VOL', .25));
    await rejects(() => native.run('const track = input; return SetMediaTrackInfo_Value(track, "D_VOL", .25);', limitedTrack));
    check(await reaper.window.open('limited.html', {hidden:true}) > 0, 'Open a limited window');
    await waitFor('limited-ok');
    await reaper.fs.writeText('explicit-access', 'true');
    await waitFor('revoke');
    await rejects(() => direct('CountTracks', 0));
    await rejects(() => native.run('return CountTracks(0)'));
    check(await reaper.window.open('disabled.html') > 0, 'Open a disabled window');
    await waitFor('disabled-ok');
    await reaper.fs.writeText('revoked', 'true');
    await waitFor('restore');
    check(await direct('CountTracks', 0) === 1 && await native.has('Main_OnCommand'), 'Restore default access');
    await reaper.fs.writeText('restored', 'true');
  }
} catch (error) {
  await reaper.fs.writeText('error', JSON.stringify([error.code,error.message]));
}
</script>
"""

CHILD = """<script type="module">
try {
  const kind = location.pathname.split('/').pop().split('.')[0];
  const native = reaper.native;
  if (await native.has('CountTracks') !== (kind === 'limited') || await native.has('Main_OnCommand')) {
    throw Error('Child permission escalation');
  }
  await reaper.fs.writeText(kind + '-ok', 'true');
  await reaper.window.close();
} catch (error) {
  await reaper.fs.writeText('error', JSON.stringify([error.code,error.message]));
}
</script>
"""

EMBEDS = """
export async function checkEmbeds() {
  const local = document.createElement('iframe');
  local.src = './embedded.html';
  const external = document.createElement('iframe');
  external.src = EXTERNAL_URL;
  const diagram = document.createElement('object');
  diagram.type = 'image/svg+xml';
  diagram.data = './diagram.svg';
  let localOK = false;
  let externalOK = false;
  function receive(event) {
    if (event.source === local.contentWindow && event.data === 'local-native-ready') localOK = true;
    if (event.source === external.contentWindow && event.origin === new URL(external.src).origin &&
        event.data === 'external-isolated') externalOK = true;
  }
  addEventListener('message', receive);
  document.body.append(local, diagram, external);
  try {
    const deadline = performance.now() + 8000;
    while (performance.now() < deadline) {
      if (localOK && externalOK && diagram.contentDocument?.getElementById('diagram-ready')) {
        await reaper.fs.writeText('embedding-ok', 'true');
        return;
      }
      await new Promise(resolve => setTimeout(resolve, 50));
    }
    throw Error(JSON.stringify({localOK, externalOK, svg: !!diagram.contentDocument?.getElementById('diagram-ready')}));
  } finally {
    removeEventListener('message', receive);
  }
}
"""
EMBEDDED = """<script type="module">
if (window !== parent && typeof window.reaper === 'undefined' &&
    await parent.reaper.native.run('return CountTracks(0);') === 1 &&
    await parent.reaper.native.run('return CountTracks(0) + 0;') === 1) {
  parent.postMessage('local-native-ready', '*');
}
</script>"""
EXTERNAL = b"""<script>
let hasParentBridge = false;
try { hasParentBridge = !!parent.reaper; } catch (error) {}
if (window !== parent && typeof window.reaper === 'undefined' && !hasParentBridge) {
  parent.postMessage('external-isolated', '*');
}
</script>"""


class ExternalFrame(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(EXTERNAL)))
        self.end_headers()
        self.wfile.write(EXTERNAL)

    def log_message(self, *args):
        pass

HOST = r"""
local function write(name, text)
  local file=assert(io.open(root.."/"..name,"w"))
  file:write(text)
  file:close()
end
local function exists(name)
  local file=io.open(root.."/"..name,"r")
  if not file then return false end
  file:close()
  return true
end
local function check_value(track, fx, expected)
  local actual = reaper.TrackFX_GetParamNormalized(track,fx,0)
  assert(math.abs(actual-expected)<1e-6,"Host readback "..actual.." expected "..expected)
end
local function run()
  reaper.InsertTrackAtIndex(0,false)
  local track=assert(reaper.GetTrack(0,0))
  local fx=reaper.TrackFX_AddByName(track,"LegacyWebUI/slider.jsfx",false,-1)
  assert(fx>=0,"Legacy JSFX did not load")
  assert(reaper.TrackFX_SetParamNormalized(track,fx,0,.25))
  local web="Ordinary/"
  local jsfx="Effects/LegacyWebUI/"
  local sequence=1
  local phase="opening"
  local function open_web()
    write(web.."stage",tostring(sequence))
    local id=reaper.ReaWeb_Open(root.."/"..web.."index.html")
    assert(id>0,reaper.ReaWeb_GetLastError())
    return id
  end
  local id=open_web()
  local function tick()
    if phase=="opening" and exists(web.."docked-"..sequence) then
      assert(reaper.ReaWeb_IsOpen(id) and reaper.ReaWeb_IsDocked(id),"Host did not report docked window")
      write(web.."undock-"..sequence,"true")
      phase="docked"
    elseif phase=="docked" and exists(web.."floating-"..sequence) then
      assert(reaper.ReaWeb_IsOpen(id) and not reaper.ReaWeb_IsDocked(id),"Host did not report floating window")
      write(web.."close-"..sequence,"true")
      phase="closing"
    elseif phase=="closing" and not reaper.ReaWeb_IsOpen(id) then
      if sequence==1 then
        sequence=2
        id=open_web()
        phase="opening"
      else
        sequence=1
        write(jsfx.."stage","1")
        reaper.TrackFX_Show(track,fx,3)
        phase="jsfx opening"
      end
    elseif phase=="jsfx opening" and exists(jsfx.."edited-"..sequence) then
      assert(reaper.TrackFX_GetOpen(track,fx),"Host did not report open FX editor")
      assert(reaper.GetMediaTrackInfo_Value(track,"D_VOL")==.875,"JSFX Native write host readback")
      check_value(track,fx,.8)
      local undo=reaper.Undo_CanUndo2(0)
      assert(undo and #undo>0,"No undo entry for edit")
      assert(reaper.Undo_DoUndo2(0)==1,"REAPER Undo failed")
      check_value(track,fx,.25)
      assert(reaper.Undo_DoRedo2(0)==1,"REAPER Redo failed")
      check_value(track,fx,.8)
      assert(reaper.Undo_DoUndo2(0)==1,"Second REAPER Undo failed")
      check_value(track,fx,.25)
      reaper.TrackFX_Show(track,fx,2)
      phase="jsfx closing"
    elseif phase=="jsfx closing" and not reaper.TrackFX_GetOpen(track,fx) then
      if sequence==1 then
        sequence=2
        write(jsfx.."stage","2")
        reaper.TrackFX_Show(track,fx,3)
        phase="jsfx opening"
      else
        write("result.json",('{"host":"%s","ordinaryOpenDockUndockClose":2,"jsfxOpenEditUndoRedoClose":2}'):format(reaper.GetAppVersion()))
        return
      end
    end
    reaper.defer(function()
      local ok,err=xpcall(tick,debug.traceback)
      if not ok then write("error.txt",phase..": "..err) end
    end)
  end
  tick()
end
local function check_tool()
  reaper.InsertTrackAtIndex(0,false)
  local track=assert(reaper.GetTrack(0,0))
  local path=root.."/Tool/index.html"
  local options='{"instanceKey":"permissions"}'
  local tool=reaper.ReaWeb_Open(path,"permissions")
  assert(tool>0,reaper.ReaWeb_GetLastError())
  assert(reaper.ReaWeb_OpenEx(path,options)==tool)
  local limited,revoked,restored=false,false,false
  local function tick()
    if not limited and exists("Tool/default-access") then
      assert(reaper.GetMediaTrackInfo_Value(track,"D_VOL")==.75,"Native write host readback")
      assert(reaper.ReaWeb_GrantNative(path,5),reaper.ReaWeb_GetLastError())
      write("Tool/limit","true")
      limited=true
    elseif limited and not revoked and exists("Tool/explicit-access") then
      assert(reaper.GetMediaTrackInfo_Value(track,"D_VOL")==.75,"Restricted writes changed the track")
      assert(reaper.ReaWeb_GrantNative(path,0),reaper.ReaWeb_GetLastError())
      write("Tool/revoke","true")
      revoked=true
    elseif revoked and not restored and exists("Tool/revoked") then
      assert(reaper.ReaWeb_GrantNative(path,32767),reaper.ReaWeb_GetLastError())
      write("Tool/restore","true")
      restored=true
    elseif restored and exists("Tool/restored") then
      assert(reaper.ReaWeb_Close(tool))
      reaper.DeleteTrack(track)
      run()
      return
    end
    reaper.defer(function()
      local ok,err=xpcall(tick,debug.traceback)
      if not ok then write("error.txt",err) end
    end)
  end
  tick()
end
local ok,err=xpcall(check_tool,debug.traceback)
if not ok then write("error.txt",err) end
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("reaper", "extension", "seed", "work"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--diagnostics-off", action="store_true", help="Check JSFX identity and native execution with diagnostics disabled")
    args = parser.parse_args()
    profile = Path(tempfile.mkdtemp(prefix="legacy-webui-", dir=args.work.resolve()))
    print(profile, flush=True)
    plugins = profile / "UserPlugins"
    plugins.mkdir()
    binary = Path(shutil.copy2(args.extension.resolve(), plugins))
    if sys.platform == "darwin":
        subprocess.run(["codesign", "--force", "--sign", "-", str(binary)], check=True)
    elif sys.platform.startswith("linux"):
        for dependency in args.extension.resolve().parent.glob("reawebapi-*"):
            (plugins / dependency.name).symlink_to(dependency, target_is_directory=dependency.is_dir())
    for name in ("reaper-license.rk", "reaper-install-rev.txt", "reaper-vstplugins64.ini", "reaper-clap-win64.ini"):
        source = args.seed / name
        if source.is_file():
            shutil.copy2(source, profile)
    ini = "[reaper]\nloadlastproj=0\nnewprojdo=0\nshowlastproj=0\nsplash=0\nverchk=0\nerrnowarn=5\nhasrecentlyopened=1\nvst_scan=0\n"
    if sys.platform == "darwin":
        ini += "\n".join(line for line in (args.seed / "reaper.ini").read_text().splitlines() if line.startswith("coreaudio"))
    else:
        ini += "linux_audio_mode=3\nlinux_audio_srate=48000\nlinux_audio_bsize=512\nlinux_audio_nch_out=2\n[audioconfig]\nmode=4\n"
    config = profile / "reaper.ini"
    config.write_text(ini + "\n")
    diagnostics = "Mode=Off" if args.diagnostics_off else "Mode=Debug\nTargetKind=All\nCategories=128"
    (profile / "ReaWebAPI.ini").write_text(f"[Diagnostics]\n{diagnostics}\n")
    ordinary = profile / "Ordinary"
    ordinary.mkdir()
    (ordinary / "index.html").write_text(ORDINARY, encoding="utf-8")
    tool = profile / "Tool"
    tool.mkdir()
    (tool / "index.html").write_text(TOOL.replace("MEASURE", json.dumps(not args.diagnostics_off)), encoding="utf-8")
    for name in ("limited", "disabled"):
        (tool / f"{name}.html").write_text(CHILD, encoding="utf-8")
    effect = profile / "Effects" / "LegacyWebUI"
    effect.mkdir(parents=True)
    (effect / "slider.jsfx").write_text("desc:Legacy WebUI Acceptance\nslider1:0.25<0,1,0.01>Gain\n@sample\nspl0*=slider1; spl1*=slider1;\n")
    (effect / "slider.json").write_text('{"schema":1,"JSFX_WebUI":{"entry":"index.html"}}')
    shutil.copy2(Path(__file__).resolve().parents[1] / "runtime/jsfx-webui.mjs", effect)
    (effect / "index.html").write_text(JSFX, encoding="utf-8")
    server = ThreadingHTTPServer(("127.0.0.1", 0), ExternalFrame)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    url = json.dumps(f"http://127.0.0.1:{server.server_port}/external.html")
    for app in (ordinary, effect):
        (app / "embeds.js").write_text(EMBEDS.replace("EXTERNAL_URL", url), encoding="utf-8")
        (app / "embedded.html").write_text(EMBEDDED, encoding="utf-8")
        (app / "diagram.svg").write_text('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 48 24"><rect id="diagram-ready" width="48" height="24" fill="green"/></svg>', encoding="utf-8")
    script = profile / "launch.lua"
    script.write_text("local root=[=[" + profile.as_posix() + "]=]\n" + HOST, encoding="utf-8")
    with (profile / "process.log").open("w") as log:
        process = subprocess.Popen([str(args.reaper.resolve()), "-newinst", "-cfgfile", str(config), "-new",
                                    "-ignoreerrors", "-nosplash", str(script)], cwd=profile, stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline:
                for error in (profile / "error.txt", ordinary / "error", effect / "error", tool / "error"):
                    if error.is_file():
                        raise RuntimeError(error.read_text())
                result = profile / "result.json"
                if result.is_file():
                    report = json.loads(result.read_bytes())
                    for attempt in (1, 2):
                        report[f"jsfxEdit{attempt}"] = json.loads((effect / f"edited-{attempt}").read_bytes())
                    report["nativeAccess"] = {name: (tool / name).read_text() == "true" for name in
                                              ("default-access", "limited-ok", "disabled-ok", "explicit-access", "revoked", "restored")}
                    assert all(report["nativeAccess"].values())
                    report["nativeExecution"] = json.loads((tool / "execution-paths.json").read_bytes())
                    assert all((app / "embedding-ok").read_text() == "true" for app in (ordinary, effect))
                    report["embeddedOrdinaryAndJsfx"] = True
                    if args.diagnostics_off:
                        assert not (profile / "ReaWebAPI/Diagnostics").exists()
                        report["diagnosticsOff"] = True
                    print(json.dumps(report), flush=True)
                    return
                if process.poll() is not None:
                    raise RuntimeError(f"REAPER exited with status {process.returncode}")
                time.sleep(.2)
            raise TimeoutError(f"No report from {profile}")
        finally:
            server.shutdown()
            server.server_close()
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    main()
