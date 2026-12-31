"""Opt-in, isolated REAPER file decoder test. Only generated signals are read."""
import argparse
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time
import wave


def fixtures(root, ffmpeg):
    rate = 48000
    # Both channels are periodic within one second. The readers verify frequency
    # and channel order even for lossy codecs with encoder delay.
    period = b''.join(struct.pack('<hh', round(12288 * math.sin(2 * math.pi * 440 * i / rate)),
                                  round(8192 * math.sin(2 * math.pi * 1100 * i / rate))) for i in range(rate))
    with wave.open(str(root / 'source.wav'), 'wb') as out:
        out.setparams((2, 2, rate, 0, 'NONE', ''))
        out.writeframes(period * 12)
    with wave.open(str(root / 'mono.wav'), 'wb') as out:
        out.setparams((1, 2, rate, 0, 'NONE', ''))
        out.writeframes(b''.join(period[i:i+2] for i in range(0, len(period), 4)))
    with wave.open(str(root / 'quad.wav'), 'wb') as out:
        out.setparams((4, 2, rate, 0, 'NONE', ''))
        out.writeframes(b''.join(period[i:i+4] + struct.pack('<hh', 2048, -4096) for i in range(0, len(period), 4)))
    formats = ['wav']
    if ffmpeg:
        for suffix, encoder in [('flac', 'flac'), ('mp3', 'libmp3lame'), ('aiff', 'pcm_s24be'),
                                ('ogg', 'libvorbis'), ('wv', 'wavpack')]:
            proc = subprocess.run([ffmpeg, '-v', 'error', '-i', str(root/'source.wav'), '-c:a', encoder,
                                   str(root/('source.' + suffix))])
            if proc.returncode == 0:
                formats.append(suffix)
    (root/'formats.json').write_text(json.dumps(formats))
    sparse_only(root)


def sparse_only(root):
    rate = 48000
    # RIFF PCM with one-second amplitude markers on both sides of the 2 GiB boundary.
    with (root/'long.wav').open('wb') as f:
        if sys.platform == 'win32':
            import ctypes
            import msvcrt
            size = ctypes.c_ulong()
            if not ctypes.windll.kernel32.DeviceIoControl(ctypes.c_void_p(msvcrt.get_osfhandle(f.fileno())),
                                                         0x900c4, None, 0, None, 0, ctypes.byref(size), None):
                raise OSError('Cannot create a sparse test WAV')
        size = 12600 * rate * 4
        f.write(struct.pack('<4sI4s4sIHHIIHH4sI', b'RIFF', size + 36, b'WAVE', b'fmt ', 16,
                            1, 2, rate, rate*4, 4, 16, b'data', size))
        for i, second in enumerate([0, 19, 1503, 9000, 11999, 12599], 1):
            f.seek(44 + second*rate*4)
            f.write(struct.pack('<hh', i*1024, -i*1024) * rate)


def run(args):
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    plugins = root/'UserPlugins'
    plugins.mkdir()
    if args.media:
        for path in args.media.iterdir():
            if path.name in {'formats.json', 'mono.wav', 'quad.wav'} or path.stem == 'source':
                shutil.copy2(path, root/path.name)
        sparse_only(root)
    else:
        fixtures(root, args.ffmpeg)
    empty = root/'EmptyVST'
    empty.mkdir()
    cfg = '[REAPER]\nerrnowarn=5\nshowlastproj=0\nloadlastproj=0\nsplash=0\nverchk=0\nhasrecentlyopened=1\nvst_scan=0\nvstfullstate=49989\n'
    cfg += f'vstpath={empty}\nvstpath64={empty}\n'
    if sys.platform == 'win32':
        cfg += '[audioconfig]\nmode=4\ndummy_srate=48000\ndummy_bsize=1024\n'
    elif sys.platform == 'darwin':
        cfg = cfg.replace('[REAPER]', '[reaper]')
        config = Path.home()/'Library/Application Support/REAPER/reaper.ini'
        if config.is_file():
            cfg += ''.join(line+'\n' for line in config.read_text('utf-8-sig', errors='replace').splitlines()
                           if line.lower().startswith('coreaudio'))
        cfg += '[audioconfig]\nmode=0\n'
    else:
        cfg += 'linux_audio_mode=3\nlinux_audio_srate=48000\nlinux_audio_bsize=1024\n'
    (root/'reaper.ini').write_text(cfg)
    (root/'ReaWebAPI.ini').write_text('[ReaWebAPI]\nIdleWebViews=0\n')
    extension = plugins/args.extension.name
    shutil.copy2(args.extension, extension)
    if sys.platform.startswith('linux'):
        for p in args.extension.parent.glob('reawebapi-webview-*'):
            shutil.copy2(p, plugins/p.name)
    if sys.platform == 'darwin':
        subprocess.run(['codesign', '--force', '--sign', '-', str(extension)], check=True)
    for name in ['one', 'two']:
        (root/(name+'.html')).write_text('<!doctype html><title>PCM check</title><script src="app.js"></script>')
    shutil.copyfile(Path(__file__).parent/'fixtures/audio_source.js', root/'app.js')
    effect = root/'Effects/SourceProbe'
    effect.mkdir(parents=True)
    (effect/'Probe.jsfx').write_text('desc:SourceProbe\nslider1:0<0,1,1>Mode\n@sample\nspl0=spl0;\n@gfx 400 260\n')
    (effect/'Probe.json').write_text(json.dumps({'schema':1, 'JSFX_WebUI':{'entry':'index.html'}}))
    (effect/'index.html').write_text(r"""<!doctype html><title>JSFX PCM</title><script>
(async () => {
  const root = @ROOT@;
  const result = {};
  try {
    await reaper.lifecycle.ready;
    const src = await reaper.audio.openSource(root+'/long.wav');
    const b = await src.readSamples({start:11999.25, frames:512});
    await src.close();
    result.passed = b.frames === 512 && b.samples[0] === 5/32 && b.samples[1] === -5/32;
  } catch (e) { result.error = String(e); }
  await reaper.fs.writeText(root+'/jsfx.json',JSON.stringify(result),{overwrite:true});
})();
</script>""".replace('@ROOT@', json.dumps(root.as_posix())), encoding='utf8')
    (root/'launch.lua').write_text(r"""
local root=debug.getinfo(1,'S').source:sub(2):match('^(.*[/\\])')
local function showProbe()
  reaper.InsertTrackAtIndex(0,false)
  local tr = reaper.GetTrack(0,0)
  reaper.SetMediaTrackInfo_Value(tr,'B_MAINSEND',0)
  local fx = reaper.TrackFX_AddByName(tr,'SourceProbe/Probe.jsfx',false,-1)
  if fx >= 0 then reaper.TrackFX_Show(tr,fx,3) end
  local f=io.open(root..'probe.txt','w')
  f:write(fx,' ',select(2,reaper.TrackFX_GetFXName(tr,fx,'')))
  f:close()
end
reaper.defer(showProbe)
for _,name in ipairs({'one','two'}) do
  local id=reaper.ReaWeb_Open(root..name..'.html')
  if id<=0 then local f=io.open(root..'error.txt','w');f:write(reaper.ReaWeb_GetLastError());f:close() end
end

""")
    command = [str(args.reaper.resolve()), '-newinst', '-cfgfile', str(root/'reaper.ini'),
               '-new', '-ignoreerrors', '-nosplash', str(root/'launch.lua')]
    env = os.environ.copy()
    if sys.platform != 'win32':
        env['HOME'] = str(root)
    with (root/'process.log').open('w', encoding='utf8') as log:
        process = subprocess.Popen(command, cwd=root, env=env, stdout=log, stderr=log)
        try:
            deadline = time.monotonic() + 170
            reports = [root/(name+'.json') for name in ('one','two','jsfx')]
            while process.poll() is None and time.monotonic() < deadline:
                if all(p.exists() and p.stat().st_size for p in reports) or (root/'error.txt').exists():
                    break
                time.sleep(.25)
            data = [json.loads(p.read_text('utf8')) if p.exists() else {'error':'No report'} for p in reports]
            print(json.dumps(data, ensure_ascii=False), flush=True)
            return all(r.get('passed') for r in data)
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=6)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            (root/'long.wav').unlink(missing_ok=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('reaper','extension','output'):
        parser.add_argument('--'+arg, type=Path, required=True)
    parser.add_argument('--ffmpeg', default=shutil.which('ffmpeg'))
    parser.add_argument('--media', type=Path, help='Use pre-generated codec fixtures')
    sys.exit(0 if run(parser.parse_args()) else 1)

