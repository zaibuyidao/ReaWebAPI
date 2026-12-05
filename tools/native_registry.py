"""Generate the SDK inventory and ABI-checked dispatch table from the official header."""
import argparse
import json
from pathlib import Path
import re

if __package__:
    from .native_policy import classify
else:
    from native_policy import classify

DECL = re.compile(r'([\w :*]+?)\s*\(\*REAPERAPI_FUNCNAME\((\w+)\)\)\((.*)\);', re.S)
ARG = re.compile(r'(.*?[\s*])(\w+)$')


def sdk_declarations(source):
    declarations = {}
    for name, block in re.findall(r'^#if defined\(REAPERAPI_WANT_(\w+)\)[^\n]*\n(.*?)^#endif', source, re.M | re.S):
        if "REAPERAPI_DEF" in block:
            code = re.sub(r'//[^\n]*|/\*.*?\*/', '', block, flags=re.S).replace("REAPERAPI_DEF", "").strip()
            declarations[name] = (code, block)
    exports = set(re.findall(r'\(void\s*\*\*\)&REAPERAPI_FUNCNAME\((\w+)\)', source))
    if not exports or exports != declarations.keys():
        raise ValueError(f"SDK export/declaration mismatch: {exports.symmetric_difference(declarations)}")
    return declarations


def signatures(header):
    return {name: {"signature": " ".join(code.split())}
            for name, (code, _) in sdk_declarations(header.read_text(encoding="utf-8")).items()}


def inventory(header):
    source = header.read_text(encoding="utf-8")
    result = {}
    for name, (code, block) in sdk_declarations(source).items():
        entry = result[name] = dict(name=name, signature=" ".join(code.split()))
        match = DECL.fullmatch(code)
        if not match or match[2] != name:
            raise ValueError(f"Cannot parse SDK declaration for {name}")
        args = []
        for arg in filter(None, match[3].split(",")):
            param = ARG.fullmatch(arg.strip())
            if not param or "(" in arg or "[" in arg:
                break
            typ, key = param[1].strip(), param[2]
            args.append(dict(type=typ, name=key, direction="in"))
        else:
            entry.update(returnType=match[1].strip(), parameters=args)
            classify(entry)
            if entry.get("returnEncoding") == "property-value":
                fields = {}
                for line in block.splitlines():
                    field = re.match(r"// ([A-Z][A-Z0-9_]*(?::[^ ]*)?)\s*:\s*(?:const )?(bool|char|int|float|double|GUID|MediaTrack|ReaProject|MediaItem|TrackEnvelope|PCM_source)\s*(\*?)", line)
                    if not field:
                        continue
                    key, typ, pointer = field.groups()
                    if key.startswith("P_") and typ == "char": typ = "text"
                    if typ == "int" and not pointer: typ = "integer-result"
                    fields[key.rstrip(":")] = typ
                if name == "GetSetMediaItemTakeInfo":
                    fields.update(P_TRACK="MediaTrack", P_ITEM="MediaItem")
                if name == "GetSetMediaTrackInfo" and "B_HEIGHTLOCK : bool * :" in block:
                    fields["B_HEIGHTLOCK"] = "bool"
                if name in {"GetSetMediaTrackInfo","GetSetTrackSendInfo"}:
                    fields["P_ENV"] = "TrackEnvelope"
                args[-1]["properties"] = fields
        if "returnType" not in entry:
            if name != "__mergesort" or match[3].replace(" ", "") != "void*base,size_tnmemb,size_tsize,int(*cmpfunc)(constvoid*,constvoid*),void*tmpspace":
                raise ValueError(f"Cannot parse SDK declaration for {name}")
            params = [("void*", "base"), ("size_t","nmemb"), ("size_t","size"),
                      ("int (*)(const void*,const void*)","cmpfunc"), ("void*","tmpspace")]
            entry.update(reason=None,write=False,run=True,requires=[],returnType="void",
                         parameters=[dict(type=t,name=k,direction="inout" if k=="base" else "in") for t,k in params],
                         constraint="Stable sort of fixed-width records by whole bytes ('asc' or 'desc'), up to 16 typed fields, or a synchronous JavaScript comparator defined inside run(). With host action access, {nativeComparator:id} uses a C++ comparator published by a native extension. Base accepts a byte array up to 64 KiB or a managed buffer range within its allocation. Pass null for host-owned scratch or a managed range disjoint from base. out.base returns the sorted copy, original handle or original range.")
        entry["sdkLine"] = source.count("\n", 0, source.index("#if defined(REAPERAPI_WANT_" + name + ")")) + 1
    return result


def manifest(entries):
    supported = sum(e["reason"] is None for e in entries.values())
    return dict(total=len(entries), registered=supported, supported=supported, excluded=len(entries)-supported, apis=entries)


def manifest_bytes(entries):
    return (json.dumps(manifest(entries), indent=2) + "\n").encode("utf-8")


def generate(entries, directory):
    supported = [name for name, e in entries.items() if e["reason"] is None]
    directory.mkdir(parents=True, exist_ok=True)
    (directory / "native-api.json").write_bytes(manifest_bytes(entries))
    # Keep the generated TU portable across MSVC's string-literal size limit.
    with (directory / "native_registry.inc").open("w", encoding="utf-8", newline="\n") as out:
        for name, e in entries.items():
            data = json.dumps(e, separators=(",", ":"))
            literals = ' '.join(f'R"sdk({data[start:start+8000]})sdk"' for start in range(0, len(data), 8000))
            fn = f'&invoke<decltype(sdk_{name})>' if name in supported else "nullptr"
            if e.get("registration"): fn = "&native_registration"
            out.write(f'{{"{name}", {literals}, {fn}}},\n')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("header", type=Path)
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    generate(inventory(args.header), args.directory)


if __name__ == "__main__":
    main()
