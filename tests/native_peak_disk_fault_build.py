"""Build a Windows test DLL with a one-shot write failure after 256 KiB of a PCM snapshot."""

import argparse
import re
import subprocess
from pathlib import Path


def compile_arguments(path):
    lines = path.read_text(encoding="utf-16").splitlines()
    for index, line in enumerate(lines[:-1]):
        if line.upper().endswith(r"\NATIVE_PEAK_ADAPTER.CPP") and line.startswith("^"):
            return lines[index + 1]
    raise RuntimeError("Build the x64 Release runtime before creating the fault DLL")


def replace_output(arguments, option, path):
    name = re.escape(option)
    updated, count = re.subn(name + r'"[^"]+"', lambda _: f'{option}"{path}"', arguments, count=1, flags=re.I)
    if count != 1:
        raise RuntimeError(f"Missing {option} in the release build command")
    return updated


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    build, output = args.build.resolve(), args.output.resolve()
    if output == build or output.is_relative_to(build / "Release"):
        raise ValueError("Use a separate directory for the fault DLL")
    output.mkdir(parents=True, exist_ok=True)
    source = Path(__file__).resolve().parents[1] / "src/runtime/native_peak_adapter.cpp"
    content = source.read_text(encoding="utf-8")
    call = "          output.write(buffer.data(),read);"
    if content.count(call) != 1:
        raise RuntimeError("The fault location no longer matches the snapshot writer")
    injected = r'''          static std::atomic<bool> injected{};
          if (size-remaining>=256*1024 && !injected.exchange(true)) {
            output.flush();
            if (!output) throw Error("NATIVE_RESOURCE","Could not flush snapshot before fault injection");
            std::vector<wchar_t> original(32768);
            const auto count=GetFinalPathNameByHandleW(input.get(),original.data(),static_cast<DWORD>(original.size()),0);
            if (!count || count>=original.size()) throw Error("NATIVE_RESOURCE","Could not locate snapshot fault receipt");
            std::ofstream receipt(fs::path(original.data()).parent_path()/"sdk-peak-fault.txt");
            receipt<<fs::file_size(file->file)<<' '<<ERROR_DISK_FULL;
            receipt.close();
            if (!receipt) throw Error("NATIVE_RESOURCE","Could not record snapshot fault");
            SetLastError(ERROR_DISK_FULL);
            output.setstate(std::ios::badbit);
          } else output.write(buffer.data(),read);'''
    instrumented = output / "native_peak_adapter.cpp"
    instrumented.write_text(content.replace(call, injected), encoding="utf-8")

    runtime_log = build / "reaweb_runtime.dir/Release/reaweb_runtime.tlog/CL.command.1.tlog"
    compile_cmd = compile_arguments(runtime_log)
    source_option = re.search(r'(?:"[^"\r\n]+\.CPP"|\S+\.CPP)$', compile_cmd, re.I)
    if not source_option or 'NATIVE_PEAK_ADAPTER.CPP' not in source_option[0].upper():
        raise RuntimeError("Unexpected source path in the release compile command")
    obj = output / "native_peak_fault.obj"
    compile_cmd = replace_output(compile_cmd[:source_option.start()], '/Fo', obj)
    compile_cmd = replace_output(compile_cmd, '/Fd', output / "native_peak_fault.pdb")
    compile_rsp = output / "compile.rsp"
    compile_rsp.write_text(f'{compile_cmd} "{instrumented}"\n', encoding="utf-8")
    subprocess.run(["cl.exe", f"@{compile_rsp}"], cwd=build, check=True)

    link_log = build / "reawebapi.dir/Release/reawebapi.tlog/link.command.1.tlog"
    groups = link_log.read_text(encoding="utf-16").split('^')
    link_cmd, = [group.split('\n', 1)[1].strip() for group in groups
                 if re.search(r'\bRELEASE\\REAWEB_RUNTIME\.LIB\b', group, re.I)]
    for option, name in (('/OUT:', 'reaper_reawebapi-x64.dll'),('/PDB:', 'native_peak_fault_link.pdb'),
                         ('/IMPLIB:', 'native_peak_fault.lib')):
        link_cmd = replace_output(link_cmd,option,output / name)
    link_rsp = output / "link.rsp"
    link_rsp.write_text(f'"{obj}"\n{link_cmd}\n', encoding="utf-8")
    subprocess.run(["link.exe", f"@{link_rsp}"], cwd=build, check=True)


if __name__ == "__main__":
    main()
