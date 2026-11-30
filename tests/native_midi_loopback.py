"""Capture the Windows editor fixture's private virtual MIDI output."""

import ctypes as c
from ctypes import wintypes
import json
import math
import os
from pathlib import Path
import sys
import time


class OutputCaps(c.Structure):
    _fields_ = [("manufacturer", wintypes.WORD), ("device", wintypes.WORD), ("version", wintypes.DWORD),
                ("name", wintypes.WCHAR * 32), ("technology", wintypes.WORD), ("voices", wintypes.WORD),
                ("notes", wintypes.WORD), ("channels", wintypes.WORD), ("support", wintypes.DWORD)]


def render_voices(history, voice_base=0):
    held = {}
    for _, (status,key,velocity) in history:
        channel=status&15
        kind=status&240
        if kind==0x90 and velocity:
            held[channel,key]=velocity
        elif kind in (0x80,0x90):
            held.pop((channel,key),None)
        elif kind==0xb0 and key in (120,123):
            held={voice:level for voice,level in held.items() if voice[0]!=channel}
    voices=[]
    logical=[]
    mapped={(0,73):(voice_base+1,71),(0,74):(voice_base+2,71),(1,75):(voice_base+3,71)}
    frames=256
    for (channel,key),velocity in sorted(held.items()):
        identity,pitch=mapped.get((channel,key),(None,key)) if voice_base else (None,key)
        angular=2*math.pi*440*2**((pitch-69)/12)/48000
        energy=sum((velocity/127*math.sin(angular*i))**2 for i in range(frames))
        rms=math.sqrt(energy/frames)
        voices.append([channel,key,rms])
        if identity:
            logical.append([identity,0,pitch,rms])
    result={"sampleRate":48000,"frames":frames,"voices":voices}
    if voice_base:
        result["logicalVoices"]=logical
    return result


def main(directory, synth=False, name="ReaWeb SDK Private Preview", voice_base=0):
    root = Path(directory).resolve(strict=True)
    library = c.WinDLL(str(Path(os.environ["SystemRoot"]) / "System32/teVirtualMIDI64.dll"), use_last_error=True)
    callback_type = c.WINFUNCTYPE(None, c.c_void_p, c.POINTER(c.c_ubyte), c.c_uint32, c.c_size_t)
    messages = []
    start = time.perf_counter()

    @callback_type
    def receive(_port, buffer, size, _instance):
        if size == 3 and buffer and len(messages) < 2048:
            messages.append([time.perf_counter() - start, list(buffer[:size])])

    create = library.virtualMIDICreatePortEx2
    create.argtypes = [c.c_wchar_p, callback_type, c.c_size_t, c.c_uint32, c.c_uint32]
    create.restype = c.c_void_p
    close = library.virtualMIDIClosePort
    close.argtypes = [c.c_void_p]
    port = create(name, receive, 0, 1024, 0)
    if not port:
        raise c.WinError(c.get_last_error())
    try:
        midi = c.WinDLL("winmm")
        caps = OutputCaps()
        for _ in range(40):
            indices = [index for index in range(midi.midiOutGetNumDevs())
                       if not midi.midiOutGetDevCapsW(index, c.byref(caps), c.sizeof(caps)) and caps.name == name]
            if indices:
                break
            time.sleep(.125)
        if len(indices) != 1:
            raise RuntimeError(f"Expected a unique private MIDI output, found {indices}")
        (root / "virtual-output-ready.json").write_text(json.dumps({"index": indices[0], "name": name}))
        count = -1
        while time.perf_counter() - start < 120 and not (root / "virtual-output-stop").exists():
            snapshot = messages[:]
            if len(snapshot) != count:
                pending = root / "virtual-output.tmp"
                pending.write_text(json.dumps(snapshot))
                try:
                    pending.replace(root / "virtual-output.json")
                    if synth:
                        pending.write_text(json.dumps(render_voices(snapshot,voice_base)))
                        pending.replace(root / "virtual-synth.json")
                except PermissionError:
                    continue
                count = len(snapshot)
            time.sleep(.025)
    finally:
        close(port)
        (root / "virtual-output-closed").touch()


if __name__ == "__main__":
    directory = Path(sys.argv[1])
    synth = "--synth" in sys.argv[2:]
    name = "ReaWeb SDK Private Destination" if "--destination" in sys.argv[2:] else "ReaWeb SDK Private Preview"
    voice_base=(700 if "--destination" in sys.argv[2:] else 500) if "--voice-map" in sys.argv[2:] else 0
    main(directory, synth, name, voice_base)
    controlled = "--controlled-reconnect" in sys.argv[2:]
    if "--reconnect" in sys.argv[2:] or controlled:
        deadline = time.perf_counter() + 20
        while time.perf_counter() < deadline:
            if (directory / "virtual-output-reconnect").is_file():
                second = directory / "again"
                second.mkdir(exist_ok=True)
                main(second, synth, name, voice_base+100 if voice_base else 0)
                break
            time.sleep(.025)
    if controlled:
        deadline = time.perf_counter() + 20
        while not (directory / "virtual-output-return").exists() and time.perf_counter() < deadline:
            time.sleep(.025)
        if (directory / "virtual-output-return").exists():
            library = c.WinDLL(str(Path(os.environ["SystemRoot"]) / "System32/teVirtualMIDI64.dll"), use_last_error=True)
            callback_type = c.WINFUNCTYPE(None, c.c_void_p, c.POINTER(c.c_ubyte), c.c_uint32, c.c_size_t)
            callback = callback_type(lambda *_: None)
            create, close = library.virtualMIDICreatePortEx2, library.virtualMIDIClosePort
            create.argtypes = [c.c_wchar_p, callback_type, c.c_size_t, c.c_uint32, c.c_uint32]
            create.restype = c.c_void_p
            close.argtypes = [c.c_void_p]
            occupied = create("ReaWeb SDK Slot Occupier", callback, 0, 1024, 0)
            if not occupied:
                raise c.WinError(c.get_last_error())
            try:
                renewed = directory / "returned"
                renewed.mkdir(exist_ok=True)
                main(renewed, synth, name, voice_base+200 if voice_base else 0)
            finally:
                close(occupied)
