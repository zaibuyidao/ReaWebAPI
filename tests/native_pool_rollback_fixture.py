"""Build a disposable plugin that rejects the second write to a two-member MIDI pool."""

import argparse
from pathlib import Path
import shlex
import subprocess


def instrument(source):
    text = source.read_text(encoding="utf-8")
    start = text.index("Json stop_midi_write(")
    end = text.index("\nint midi_preparation_revision(", start)
    transaction = text[start:end]

    def replace_once(old, new):
        nonlocal transaction
        if transaction.count(old) != 1:
            raise ValueError(f"Cannot locate the MIDI transaction anchor {old!r}")
        transaction = transaction.replace(old, new, 1)

    replace_once("    bool accepted=true;\n", """    bool accepted=true;
    std::string fixture;
""")
    replace_once("      if (source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr)<=0) {", """      if (i==1 && session.split_cycles && session.pooled && session.members.size()==2) {
        std::vector<char> writer(before.size());
        int writer_size=static_cast<int>(writer.size());
        const bool writer_read=get(session.take,writer.data(),&writer_size) &&
          writer_size>=0 && writer_size<=static_cast<int>(writer.size());
        unsigned read=0, changed=0, same_as_writer=0;
        for (const auto& [take,member_item]:session.members) {
          int size=static_cast<int>(verify.size());
          if (!get(take,verify.data(),&size) || size<0 || size>static_cast<int>(verify.size())) continue;
          ++read;
          if (size!=bytes || (size && std::memcmp(verify.data(),before.data(),size)!=0)) ++changed;
          if (writer_read && size==writer_size && (!size || std::memcmp(verify.data(),writer.data(),size)==0)) ++same_as_writer;
        }
        fixture=" [pool rollback fixture: "+std::to_string(read)+" "+std::to_string(changed)+" "+
          std::to_string(same_as_writer)+"]";
        accepted=false;
        break;
      }
      if (source->Extended(PCM_SOURCE_EXT_ADDMIDIEVENTS,&write,nullptr,nullptr)<=0) {""")
    replace_once('recovered ? "REAPER rejected a MIDI block and the take was restored" :\n'
                 '      "REAPER rejected a MIDI block and could not restore the take"',
                 'std::string(recovered ? "REAPER rejected a MIDI block and the take was restored" :\n'
                 '      "REAPER rejected a MIDI block and could not restore the take")+fixture')
    return text[:start] + transaction + text[end:]


def build_fixture(build, out):
    runtime = build / "CMakeFiles/reaweb_runtime.dir"
    flags = dict(line.split(" = ", 1) for line in (runtime / "flags.make").read_text().splitlines()
                 if line.startswith(("CXX_DEFINES = ", "CXX_INCLUDES = ", "CXX_FLAGS = ")))
    recipe, = [line.strip() for line in (runtime / "build.make").read_text().splitlines()
               if line.startswith("\t") and " -c " in line and "native_api.cpp.o -c " in line]
    for name, value in flags.items():
        recipe = recipe.replace(f"$({name})", value)
    compile_args = shlex.split(recipe)
    source = Path(compile_args[-1])
    out.mkdir(parents=True, exist_ok=True)
    modified = out / source.name
    modified.write_text(instrument(source), encoding="utf-8")
    object_file = out / "native_api.cpp.o"
    compile_args[compile_args.index("-o") + 1] = str(object_file)
    compile_args[compile_args.index("-MF") + 1] = str(out / "native_api.cpp.o.d")
    compile_args[-1:] = ["-iquote", str(source.parent), str(modified)]
    subprocess.run(compile_args, cwd=build, check=True)

    archive = out / "libreaweb_runtime.a"
    archive.unlink(missing_ok=True)
    for recipe in (runtime / "link.txt").read_text().splitlines():
        args = shlex.split(recipe)
        if not args:
            continue
        args = [str(archive) if arg == archive.name else str(object_file)
                if arg.endswith("/native_api.cpp.o") else arg for arg in args]
        subprocess.run(args, cwd=build, check=True)

    linker, = (build / "CMakeFiles/reawebapi.dir/link.txt").read_text().splitlines()
    args = shlex.split(linker)
    output_index = args.index("-o") + 1
    plugin = out / Path(args[output_index]).name
    args[output_index] = str(plugin)
    args[args.index(archive.name)] = str(archive)
    subprocess.run(args, cwd=build, check=True)
    for helper in build.glob("reawebapi-webview-*"):
        link = out / helper.name
        if not link.exists():
            link.symlink_to(helper, target_is_directory=helper.is_dir())
    return plugin


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="configured Unix Makefiles build directory")
    parser.add_argument("out", type=Path, help="separate directory for the instrumented files")
    args = parser.parse_args()
    if args.out.resolve() == args.build.resolve():
        parser.error("the instrumented output must be separate from the build directory")
    print(build_fixture(args.build.resolve(), args.out.resolve()), flush=True)
