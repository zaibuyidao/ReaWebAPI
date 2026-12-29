"""Run Native Bridge acceptance in a fresh REAPER profile. Pass an installed REAPER, extension and seed profile."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    for arg in ("reaper", "extension", "seed", "work"):
        cli.add_argument(arg, type=Path)
    cli.add_argument("--repeats", type=int, default=3)
    cli.add_argument("--dialogs", action="store_true", help="Confirm native dialogs in the isolated host")
    cli.add_argument("--swap-entrypoints", action="store_true",
                     help="Route individually exercised operations through the other Native entrypoint")
    suites = cli.add_mutually_exclusive_group()
    suites.add_argument("--fx-contract", action="store_true", help="Exercise isolated track/take FX routing in both entrypoints")
    suites.add_argument("--media-contract", action="store_true", help="Exercise media objects, sources and accessors in both entrypoints")
    suites.add_argument("--project-contract", action="store_true", help="Exercise project editing and bitmap operations in both entrypoints")
    cli.add_argument("--wdl",type=Path,help="WDL include directory for the macOS dialog test extension")
    cli.add_argument("--registry-report", type=Path, help="Save the host's SDK descriptions after a successful run.")
    cli.add_argument("--batch-size", type=int, choices=(10, 20, 50, 100),
                     default=20 if sys.platform == "win32" else 100)
    args = cli.parse_args()
    src = Path(__file__).resolve().parents[1]
    profile = Path(tempfile.mkdtemp(prefix="native-", dir=args.work.resolve()))
    print(profile, flush=True)
    plugins = profile / "UserPlugins"
    plugins.mkdir()
    binary = Path(shutil.copy2(args.extension.resolve(), plugins))
    extension_digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    if sys.platform == "darwin":
        subprocess.run(["codesign", "--force", "--sign", "-", str(binary)], check=True)
        if args.dialogs and args.wdl:
            helper=plugins/"reaper_native_dialog_test.dylib"
            wdl = args.wdl.resolve()
            subprocess.run(["xcrun","clang++","-std=c++17","-fobjc-arc","-dynamiclib","-framework","Cocoa",
                            "-I"+str(wdl),"-I"+str(wdl/"WDL"),"-I"+str(src/"src/vendor/reaper-sdk/sdk"),
                            str(src/"tests/fixtures/native_dialog_mac.mm"),"-o",str(helper)],check=True)
            subprocess.run(["codesign","--force","--sign","-",str(helper)],check=True)
    if sys.platform.startswith("linux"):
        for dep in args.extension.resolve().parent.glob("reawebapi-*"):
            (plugins / dep.name).symlink_to(dep, target_is_directory=dep.is_dir())
    seed = args.seed.resolve()
    for name in ("reaper-license.rk", "reaper-install-rev.txt", "reaper-clap-win64.ini", "reaper-vstplugins64.ini"):
        if (seed / name).is_file():
            shutil.copy2(seed / name, profile)
    ini = "[reaper]\nloadlastproj=0\nnewprojdo=0\nshowlastproj=0\nsplash=0\nverchk=0\nerrnowarn=5\nhasrecentlyopened=1\nvst_scan=0\n"
    if sys.platform == "darwin":
        ini += "\n".join(s for s in (seed / "reaper.ini").read_text().splitlines() if s.startswith("coreaudio"))
    else:
        ini += "linux_audio_mode=3\nlinux_audio_srate=48000\nlinux_audio_bsize=512\nlinux_audio_nch_out=2\n[audioconfig]\nmode=4\n"
    config = profile / "reaper.ini"
    config.write_text(ini + "\n")
    (profile / "ReaWebAPI.ini").write_text(
        "[ReaWebAPI]\nIdleWebViews=0\n[Diagnostics]\nMode=Debug\nTargetKind=All\nCategories=128\n")
    app = profile / "Ordinary"
    app.mkdir()
    import struct
    import wave
    import zlib
    def chunk(tag, payload):
        return struct.pack(">I",len(payload))+tag+payload+struct.pack(">I",zlib.crc32(tag+payload))
    (app/"pixel.png").write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR",struct.pack(">2I5B",1,1,8,2,0,0,0)) +
                                 chunk(b"IDAT",zlib.compress(bytes([0,255,0,0]))) + chunk(b"IEND",b""))
    with wave.open(str(app / "tone.wav"), "wb") as wav:
        wav.setparams((1, 2, 48000, 1200, "NONE", ""))
        wav.writeframes(b"\x00\x20"*1200)
    fixture = src / "tests/fixtures/native_bridge.js"
    (app / "index.html").write_text('<meta charset="utf-8"><script type="module" src="./test.js"></script>')
    sys.path.insert(0, str(src))
    from tools.native_registry import inventory
    entries = inventory(src / "src/vendor/reaper-sdk/sdk/reaper_plugin_functions.h")
    matrix = {k: v["reason"] for k, v in entries.items()}
    scalar_inputs = {"MediaTrack*":"track", "MediaItem*":"item", "MediaItem_Take*":"take",
                     "PCM_source*":"source", "ReaProject*":"project", "int":"zero", "bool":"off", "double":"time"}
    stable_queries = """
        AnyTrackSolo CountMediaItems CountSelectedMediaItems CountSelectedTracks CountSelectedTracks2
        CountTakeEnvelopes CountTakes CountTCPFXParms CountTempoTimeSigMarkers CountTrackEnvelopes
        CountTrackMediaItems CountTracks CSurf_NumTracks CSurf_TrackToID GetAppVersion GetCursorPosition
        GetCursorPositionEx GetDisplayedMediaItemColor GetDisplayedMediaItemColor2 GetExePath
        GetGlobalAutomationOverride GetHZoomLevel GetLastColorThemeFile GetMasterMuteSoloFlags
        GetMasterTrackVisibility GetMaxMidiInputs GetMaxMidiOutputs GetMediaItemNumTakes GetMediaSourceNumChannels
        GetMediaSourceSampleRate GetNumAudioInputs GetNumAudioOutputs GetNumMIDIInputs GetNumMIDIOutputs
        GetNumRegionsOrMarkers GetNumTakeMarkers GetNumTracks GetOS GetProjectLength GetProjectTimeOffset
        GetResourcePath GetTakeName GetTakeNumStretchMarkers GetTrackAutomationMode GetTrackColor GetTrackDepth
        GetTrackNumMediaItems GetTrackNumSends IsDarkMode IsMediaItemSelected IsProjectDirty IsREAPER IsTrackSelected
        IsTrackVisible MediaItemDescendsFromTrack TakeFX_GetChainVisible TakeFX_GetCount TakeIsMIDI
        TimeMap2_GetDividedBpmAtTime TimeMap2_GetNextChangeTime TimeMap2_QNToTime TimeMap2_timeToQN
        TimeMap_GetDividedBpmAtTime TimeMap_QNToTime TimeMap_QNToTime_abs TimeMap_timeToQN TimeMap_timeToQN_abs
        TrackFX_GetChainVisible TrackFX_GetCount TrackFX_GetEnabled TrackFX_GetInstrument TrackFX_GetNumParams
        TrackFX_GetOffline TrackFX_GetOpen TrackFX_GetParamNormalized TrackFX_GetRecChainVisible TrackFX_GetRecCount
    """.split()
    readbacks = {name:[scalar_inputs[p["type"]] for p in entries[name]["parameters"]] for name in stable_queries}
    families = ("TrackFX_Get","TakeFX_Get","TrackFX_Format","TakeFX_Format","GetEnvelope","Envelope_",
                "GetMediaSource","TimeMap","MIDI_Get")
    dynamic = {"MIDI_GetRecentInputEvent","TrackFX_GetByName","TrackFX_GetEQ","TrackFX_GetEnvelope","TakeFX_GetEnvelope"}
    state_queries = """
        APIExists Audio_IsRunning CountAutomationItems CountEnvelopePoints CountEnvelopePointsEx CountProjectMarkers
        DB2SLIDER EnumPitchShiftModes EnumPitchShiftSubModes EnumProjectMarkers EnumProjectMarkers2 EnumProjectMarkers3
        EnumThemeColors FindTempoTimeSigMarker format_timestr format_timestr_len format_timestr_pos GetArmedCommand
        GetInputOutputLatency GetLastMarkerAndCurRegion GetMediaItemInfo_Value GetMediaItemTakeInfo_Value
        GetMIDIInputName GetMIDIInputNameNoAlias GetMIDIOutputName GetMIDIOutputNameNoAlias GetOutputLatency
        GetPreferredDiskReadMode GetPreferredDiskReadModePeak GetPreferredDiskWriteMode GetProjectPath GetProjectPathEx
        GetProjectTimeSignature GetProjectTimeSignature2 GetTCPFXParm GetTempoTimeSigMarker GetThemeColor
        GetToggleCommandState GetToggleCommandStateEx GetTrackMIDINoteName GetTrackMIDINoteNameEx GetTrackMIDINoteRange
        GetTrackName GetTrackReceiveName GetTrackReceiveUIMute GetTrackReceiveUIVolPan GetTrackSendName GetTrackSendUIMute
        GetTrackSendUIVolPan GetTrackState GetTrackUIMute GetTrackUIPan GetTrackUIVolPan HasTrackMIDIPrograms
        HasTrackMIDIProgramsEx IsInRealTimeAudio IsMediaExtension Master_GetPlayRate Master_GetPlayRateAtTime
        Master_GetTempo Master_NormalizePlayRate Master_NormalizeTempo MIDI_CountEvts MIDI_EnumSelCC MIDI_EnumSelEvts
        MIDI_EnumSelNotes MIDI_EnumSelTextSysexEvts mkpanstr mkvolpanstr mkvolstr parse_timestr parse_timestr_len
        parse_timestr_pos parsepanstr ScaleFromEnvelopeMode ScaleToEnvelopeMode SLIDER2DB SnapToGrid
        Undo_CanRedo2 Undo_CanUndo2 Undo_GetCurEntry Undo_GetEntryDesc Undo_GetEntryTime Undo_GetNumEntries Undo_IsEntryAltTree
    """.split()
    def argument(p):
        if p.get("encoding")=="bytes" and p["direction"]=="out": return "empty"
        if "capacityFor" in p: return "capacity"
        if p["direction"]=="out": return "empty"
        if p["name"]=="parmname": return "property"
        if p["name"]=="ident_str": return "identifier"
        if p["name"]=="autoitem_idx": return "underlying"
        if p["name"] in {"noteidx","ccidx","evtidx","textsyxidx"}: return "underlying"
        if p["name"]=="function_name": return "functionName"
        if p["name"]=="ext": return "extension"
        if p["name"]=="ini_key": return "colorName"
        if p["name"]=="command_id": return "command"
        if p["type"]=="const char*": return "numberText"
        if p["type"]=="char*": return "text"
        if p["type"]=="TrackEnvelope*": return "envelope"
        if p["type"].endswith("*") and "Optional" in p["name"]: return "empty"
        return scalar_inputs[p["type"]]
    for name,entry in entries.items():
        if name in state_queries or (name.startswith(families) and not entry.get("write") and name not in dynamic):
            readbacks[name]=[argument(p) for p in entry["parameters"]]
    settings = dict(repeats=args.repeats, batchSize=args.batch_size, matrix=matrix,readbacks=readbacks,
                    swapEntrypoints=args.swap_entrypoints, fxContract=args.fx_contract, mediaContract=args.media_contract,
                    projectContract=args.project_contract,
                    registryReport=bool(args.registry_report),
                    dialogTitle=profile.name if args.dialogs else None)
    (app / "test.js").write_text("const {repeats,batchSize,matrix,readbacks,swapEntrypoints,fxContract,mediaContract,projectContract,registryReport,dialogTitle}="+json.dumps(settings)+";\n" + fixture.read_text(encoding="utf-8"), encoding="utf-8")
    effect = profile / "Effects" / "NativeAcceptance"
    effect.mkdir(parents=True)
    (effect / "tone.jsfx").write_text("desc:Native Acceptance Tone\nslider1:0.5<0,1>Gain\n@sample\nspl0*=slider1; spl1*=slider1;\n")
    (effect / "tone.json").write_text('{"schema":1,"JSFX_WebUI":{"entry":"index.html"}}')
    shutil.copy2(src / "runtime/jsfx-webui.mjs", effect)
    (effect / "index.html").write_text("""<!doctype html><script type=module>
import {connectJSFX} from './jsfx-webui.mjs';
try {
 await connectJSFX();
 if(await reaper.native.has('GetTrackStateChunk') || await reaper.native.has('joystick_create') ||
    await reaper.native.has('SetThemeColor') || await reaper.native.has('PCM_Source_CreateFromFile') ||
    await reaper.native.has('SendMIDIMessageToHardware')) throw Error('Optional grant leaked');
 await reaper.fs.writeText('foreign.json',JSON.stringify(await reaper.native.run('return GetTrack(0, 0);')));
 const value = await reaper.native.run("const t=GetTrack(0,0);const n=TrackFX_GetCount(t);TrackFX_SetEnabled(t,0,true);return [CountTracks(0),n,TrackFX_GetEnabled(t,0)]");
 await reaper.fs.writeText("jsfx.json",JSON.stringify(value));
} catch(e) { await reaper.fs.writeText("jsfx.json",JSON.stringify(String(e))); }
</script>""")
    host_files = profile / "HostFiles"
    host_files.mkdir()
    outside = profile / "audio fixture.aiff"
    # A 1-channel AIFF exercises a host decoder outside the snapshot format and entry directory.
    frames=16000
    common=struct.pack(">hIh",1,frames,16)+bytes.fromhex("400eac44000000000000")
    sound=bytes(8)+struct.pack(">h",8192)*frames
    body=b"AIFFCOMM"+struct.pack(">I",len(common))+common+b"SSND"+struct.pack(">I",len(sound))+sound
    outside.write_bytes(b"FORM"+struct.pack(">I",len(body))+body)
    (host_files/"index.html").write_text('<script type="module">const file='+json.dumps(str(outside.resolve()))+""";
try {
  await reaper.lifecycle.ready;
  const api=reaper.native;
  const direct = (name,...args) => api.run(`return ${name}(...input);`, args);
  const src=await direct('PCM_Source_CreateFromFile',file);
  const info=await api.run("return [GetMediaSourceSampleRate(input),GetMediaSourceNumChannels(input),GetMediaSourceLength(input,null).returnValue]",src);
  if(info[0]!==44100 || info[1]!==1 || Math.abs(info[2]-16000/44100)>0.0001) throw Error(JSON.stringify(info));
  const another=await api.run("return PCM_Source_CreateFromFileEx(input,true)",file);
  if(!another || !await direct('file_exists',file)) throw Error('Host path unavailable');
  const track=await direct('GetTrack',0,0);
  const item=await direct('CreateNewMIDIItemInProj',track,12,13,null);
  const take=await direct('GetActiveTake',item);
  if(!await api.run("return SetMediaItemTake_Source(input.take,input.src)",{take,src})) throw Error('Source replacement failed');
  const attached=await direct('GetSetMediaItemTakeInfo',take,'P_SOURCE',another);
  if(await direct('GetMediaSourceSampleRate',attached)!==44100) throw Error('Source ownership transfer failed');
  const accessor=await direct('CreateTakeAudioAccessor',take);
  const start=await direct('GetAudioAccessorStartTime',accessor);
  const block=await api.run("return GetAudioAccessorSamples(input.accessor,44100,1,input.start,32,null)",{accessor,start});
  if(block.returnValue!==1 || block.out.samplebuffer.length!==32 || block.out.samplebuffer.some(x=>Math.abs(x-0.25)>0.001)) throw Error('AIFF sample readback');
  await direct('DestroyAudioAccessor',accessor);
  if(!await direct('DeleteTrackMediaItem',track,item)) throw Error('Fixture cleanup failed');
  await reaper.fs.writeText('result.json',JSON.stringify(info));
} catch(e) {await reaper.fs.writeText('result.json',JSON.stringify({error:String(e)}));}
</script>""",encoding="utf-8")
    denied = profile / "Denied"
    denied.mkdir()
    (denied / "index.html").write_text("""<script type=module>
try { await reaper.native.run("return 1"); } catch(e) {
await reaper.fs.writeText("denied.json",JSON.stringify([e.code,await reaper.native.has("CountTracks")]));}
</script>""")
    lua = profile / "launch.lua"
    lua.write_text("local root=[=[" + profile.as_posix() + "]=]\n" +
                   f"local repeats={args.repeats}\n" + (src / "tests/fixtures/native_bridge.lua").read_text(), encoding="utf-8")
    with (profile / "process.log").open("w") as log:
        process = subprocess.Popen([str(args.reaper.resolve()), "-newinst", "-cfgfile", str(config), "-new",
                                    "-ignoreerrors", "-nosplash", str(lua)], cwd=profile, stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 480
            dialogs = ["message", "inputs", "cancel"] if args.dialogs and not (sys.platform=="darwin" and args.wdl) else []
            while time.monotonic() < deadline:
                if dialogs:
                    from native_dialog_driver import answer
                    if answer(process.pid, profile.name + "-" + dialogs[0], dialogs[0] == "cancel"):
                        dialogs.pop(0)
                if (profile / "error.txt").exists():
                    raise RuntimeError((profile / "error.txt").read_text())
                if (app / "snapshot-check.json").is_file() and not (app / "snapshot-checked").exists():
                    snapshot = Path(json.loads((app / "snapshot-check.json").read_bytes()))
                    assert snapshot.is_file() and snapshot.parent.name.startswith("reaweb-media-")
                    if sys.platform != "win32":
                        assert snapshot.parent.stat().st_mode & 0o077 == 0, "PCM snapshot directory is shared"
                    (app / "snapshot-checked").touch()
                if (app / "report.json").exists():
                    report = json.loads((app / "report.json").read_bytes())
                    report["extensionSha256"] = extension_digest
                    if report.get("error"):
                        print(json.dumps(report), flush=True)
                        raise RuntimeError(report["error"])
                    if (denied / "denied.json").exists() and (effect / "jsfx.json").exists() and (app / "audio-after.json").exists():
                        assert json.loads((denied / "denied.json").read_bytes()) == ["PERMISSION_DENIED", False]
                        assert json.loads((effect / "jsfx.json").read_bytes()) == [3, 1, True]
                        report["hostFiles"]=json.loads((host_files/"result.json").read_bytes())
                        assert isinstance(report["hostFiles"],list), report["hostFiles"]
                        for phase in ("before", "after"):
                            report["audio-" + phase] = json.loads((app / f"audio-{phase}.json").read_bytes())
                        if (app/"snapshot-check.json").is_file():
                            snapshot = Path(json.loads((app/"snapshot-check.json").read_bytes()))
                            assert not snapshot.exists() and not snapshot.parent.exists(), "PCM snapshot was not released"
                        if args.registry_report:
                            descriptions = {}
                            for part in sorted(app.glob('sdk-registry-*.json')):
                                chunk = json.loads(part.read_bytes())
                                assert not (chunk.keys() & descriptions.keys()), part
                                descriptions.update(chunk)
                            assert descriptions.keys() == entries.keys(), 'Incomplete SDK descriptions'
                            samples = {}
                            for part in sorted(app.glob('sdk-samples-*.json')):
                                chunk = json.loads(part.read_bytes())
                                assert not (chunk.keys() & samples.keys()), part
                                samples.update(chunk)
                            args.registry_report.write_text(json.dumps(dict(host=report['host'], rows=descriptions,
                                samples=samples, extensionSha256=extension_digest), ensure_ascii=False), encoding='utf-8')
                        print(json.dumps(report), flush=True)
                        assert not dialogs, "Expected native dialogs did not open"
                        return
                if process.poll() is not None:
                    raise RuntimeError(f"Host exited with status {process.returncode}")
                time.sleep(.25)
            raise TimeoutError(str(profile))
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=8)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


if __name__ == "__main__":
    main()
