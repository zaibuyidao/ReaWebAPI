"""Stage the architecture-independent SDK/docs or create its standalone release ZIP."""
import argparse
import hashlib
import json
from pathlib import Path
import posixpath
import re
import sys
import zipfile

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.clean_retired_mirror import clean_stage
from tools import api_reference
from tools.native_registry import inventory, manifest_bytes
from tools.version import source_version

ROOT = Path(__file__).resolve().parents[1]


def is_distributable(path):
    return '.reawebapi' not in path.parts and path.name not in ('app.json', 'app-manifest.schema.json')


def payload(root, version, revision, reference=None):
    paths = {f'ReaWebAPI/SDK/{name}': root / 'runtime' / name for name in (
        'reaper.d.ts', 'runtime-api.d.ts', 'reaper.js', 'browser-files.mjs', 'browser-files.d.mts', 'jsfx-webui.mjs', 'jsfx-webui.d.mts', 'README.md', 'README.zh-CN.md')}
    paths['ReaWebAPI/docs/jsfx-webui.md'] = root / 'docs/jsfx-webui.md'
    for name in ('video-preview.md', 'video-preview.zh-CN.md'):
        paths[f'ReaWebAPI/docs/{name}'] = root / 'docs' / name
    for path in (root / 'examples/integrations/video-preview').iterdir():
        if path.is_file() and is_distributable(path):
            paths[f'ReaWebAPI/SDK/video-preview/{path.name}'] = path
    for name in ('realtime.md', 'realtime.zh-CN.md', 'window-overlay.md', 'window-overlay.zh-CN.md'):
        paths[f'ReaWebAPI/docs/{name}'] = root / 'docs' / name
    for name in ('reawebapi-native-transport.lua', 'index.html', 'README.md'):
        paths[f'ReaWebAPI/SDK/native-transport/{name}'] = root / 'examples/integrations/native-transport' / name
    paths['ReaWebAPI/docs/jsfx-native-channel.md'] = root / 'docs/jsfx-native-channel.md'
    paths['ReaWebAPI/docs/jsfx-webui.zh-CN.md'] = root / 'docs/jsfx-webui.zh-CN.md'
    paths['ReaWebAPI/docs/jsfx-native-channel.zh-CN.md'] = root / 'docs/jsfx-native-channel.zh-CN.md'
    paths['ReaWebAPI/SDK/jsfx/reaweb_jsfx.inc'] = root / 'runtime/jsfx/reaweb_jsfx.inc'
    for demo in ('analyzer', 'curve', 'resource', 'native-api'):
        directory = root / 'runtime/jsfx/examples' / demo
        for path in directory.iterdir():
            if path.is_file() and is_distributable(path):
                paths[f'ReaWebAPI/SDK/jsfx/examples/{demo}/{path.name}'] = path
        for name in ('jsfx-webui.mjs', 'jsfx-webui.d.mts', 'runtime-api.d.ts'):
            paths[f'ReaWebAPI/SDK/jsfx/examples/{demo}/{name}'] = root / 'runtime' / name
        paths[f'ReaWebAPI/SDK/jsfx/examples/{demo}/reaweb_jsfx.inc'] = root / 'runtime/jsfx/reaweb_jsfx.inc'
    paths['ReaWebAPI/SDK/tools/validate_app.py'] = root / 'tools/validate_app.py'
    paths['ReaWebAPI/docs/browser-media.md'] = root / 'docs/browser-media.md'
    for path in (root / 'examples/integrations/native-api').iterdir():
        if path.is_file() and is_distributable(path): paths[f'ReaWebAPI/SDK/native-api/{path.name}'] = path
    for name in ('file-export.md', 'file-export.zh-CN.md', 'native-api.md', 'native-api.zh-CN.md'):
        paths[f'ReaWebAPI/docs/{name}'] = root / 'docs' / name
    paths['ReaWebAPI/SDK/native/reaweb_service.h'] = root / 'src/public/reaweb_service.h'
    for name in ('reaweb_stream.h', 'reaweb_tasks.h', 'reaweb_pcm_sink.h', 'reaweb_pcm_source.h', 'reaweb_midi_endpoint.h', 'reaweb_native_objects.h'):
        paths[f'ReaWebAPI/SDK/native/{name}'] = root / 'src/public' / name
    paths['ReaWebAPI/SDK/native/stream_extension.cpp'] = root / 'tests/native_stream_extension.cpp'
    for name in ('native-streams.md', 'native-streams.zh-CN.md'):
        paths[f'ReaWebAPI/docs/{name}'] = root / 'docs' / name
    for name in ('reawebapi-native-stream.lua', 'index.html', 'README.md'):
        paths[f'ReaWebAPI/SDK/native-stream/{name}'] = root / 'examples/integrations/native-stream' / name
    paths['ReaWebAPI/SDK/native/test_extension.cpp'] = root / 'tests/native_service_extension.cpp'
    for name in ('external-clients.md', 'external-clients.zh-CN.md',
                 'external-native-protocol.md', 'external-native-protocol.zh-CN.md'):
        paths[f'ReaWebAPI/docs/{name}'] = root / 'docs' / name
    for demo, names in {
        'external-client': ('index.html', 'README.md'),
        'browser-rust-wasm': ('index.html', 'Cargo.toml', 'src/lib.rs',
                              'reaweb_remote.wasm', 'README.md'),
        'native-http-client': ('CMakeLists.txt', 'main.cpp', 'README.md'),
    }.items():
        for name in names:
            paths[f'ReaWebAPI/SDK/{demo}/{name}'] = root / 'examples/integrations' / demo / name
    paths['ReaWebAPI/docs/native-services.md'] = root / 'docs/native-services.md'
    paths['ReaWebAPI/docs/native-services.zh-CN.md'] = root / 'docs/native-services.zh-CN.md'
    for name in ('reawebapi-native-service.lua', 'reawebapi-native-service-coexist.lua', 'index.html', 'README.md'):
        paths[f'ReaWebAPI/SDK/native-service/{name}'] = root / 'examples/integrations/native-service' / name
    for name in ('reawebapi-lua-backend.lua', 'index.html', 'README.md'):
        paths[f'ReaWebAPI/SDK/lua-backend/{name}'] = root / 'examples/backends/lua-backend' / name
    for demo in ('eel-backend', 'eel-mixer'):
        for name in (f'reawebapi-{demo}.eel', 'index.html', 'README.md', 'README.zh-CN.md'):
            paths[f'ReaWebAPI/SDK/{demo}/{name}'] = root / 'examples/backends' / demo / name
    for name in ('reawebapi-runtime-demo.lua', 'index.html'):
        paths[f'ReaWebAPI/SDK/runtime-demo/{name}'] = root / 'examples/runtime-features/runtime-demo' / name
    for name in ('reawebapi-hidden-start.lua', 'index.html', 'README.md'):
        paths[f'ReaWebAPI/SDK/hidden-start/{name}'] = root / 'examples/runtime-features/hidden-start' / name
    for name in ('reawebapi-isolation.lua', 'index.html', 'worker.js', 'dependency.js', 'atomic.wasm', 'atomic.wat', 'README.md', 'README.zh-CN.md'):
        paths[f'ReaWebAPI/SDK/isolation/{name}'] = root / 'examples/runtime-features/isolation' / name
    for name in ('reawebapi-frameless-resizable.lua', 'reawebapi-frameless-fixed.lua', 'launch.lua', 'index.html', 'README.md'):
        paths[f'ReaWebAPI/SDK/frameless/{name}'] = root / 'examples/windows/frameless' / name
    for name in ('reawebapi-overlay.lua', 'restore-interaction.lua', 'close-overlay.lua', 'index.html', 'README.md', 'README.zh-CN.md'):
        paths[f'ReaWebAPI/SDK/overlay/{name}'] = root / 'examples/windows/overlay' / name
    for name in ('reawebapi-transparent.lua', 'index.html', 'README.md'):
        paths[f'ReaWebAPI/SDK/transparent/{name}'] = root / 'examples/windows/transparent' / name
    for name in ('reawebapi-starter.lua', 'index.html'):
        paths[f'ReaWebAPI/SDK/starter/{name}'] = root / 'examples/templates/starter' / name
    for name in ('reawebapi-web-runtime.lua', 'index.html', 'README.md', 'README.zh-CN.md',
                 'data/config.json', 'modules/空 格#%.js', 'workers/classic.js', 'workers/module.js'):
        paths[f'ReaWebAPI/SDK/web-runtime/{name}'] = root / 'examples/runtime-features/web-runtime' / name
    for name in ('README.md', 'README.zh-CN.md', 'reawebapi-modern.lua', 'reawebapi-modern-dev.lua', 'index.html',
                 'package.json', 'package-lock.json', 'tsconfig.json', 'build.mjs',
                 'src/main.ts', 'src/worker.ts', 'public/data.json'):
        paths[f'ReaWebAPI/SDK/modern/{name}'] = root / 'examples/templates/modern' / name
    for name in ('README.md', 'README.zh-CN.md', 'development.md', 'development.zh-CN.md', 'linux-webkit-runtime.md', 'linux-webkit-runtime.zh-CN.md', 'eel-backend-compatibility.md', 'eel-backend-compatibility.zh-CN.md', 'release-notes.zh-CN.md',
                 'devtools.md', 'devtools.zh-CN.md', 'diagnostics.md', 'diagnostics.zh-CN.md',
                 'host-api.md', 'host-api.zh-CN.md', 'runtime-api.md', 'runtime-api.zh-CN.md', 'runtime-api-inventory.md', 'permission-design.md', 'frontend.md', 'frontend.zh-CN.md', 'release-notes.md', 'source-layout.md', 'frame-timer-verification.md', 'frame-timer-verification.zh-CN.md'):
        paths[f'ReaWebAPI/docs/{name}'] = root / 'docs' / name
    paths['ReaWebAPI/SDK/tools/clean_retired_mirror.py'] = root / 'tools/clean_retired_mirror.py'
    for name in ('README.md', 'README.zh-CN.md', 'THIRD_PARTY.md', 'LICENSE.md', 'COPYING', 'COPYING.LESSER'):
        paths[f'ReaWebAPI/{name}'] = root / name
    # Resolve documentation links from source locations to their installed paths.
    installed_paths = {}
    for name, path in paths.items():
        installed_paths.setdefault(path.resolve(), name)
    files = {"ReaWebAPI/native-api.json": manifest_bytes(inventory(api_reference.SDK_HEADER))}
    for name, path in paths.items():
        content = path.read_bytes()
        if path.suffix == '.md':
            text = content.decode('utf-8-sig')
            def installed_link(match):
                target = match.group(1)
                if re.match(r'\w+://', target) or target.startswith('#'):
                    return match.group(0)
                page, separator, anchor = target.partition('#')
                installed = installed_paths.get((path.parent / page).resolve())
                if installed is None:
                    return match.group(0)
                relative = posixpath.relpath(installed, posixpath.dirname(name))
                return '](' + relative + separator + anchor + ')'
            text = re.sub(r'\]\(([^)]+)\)', installed_link, text)
            if name in ('ReaWebAPI/docs/release-notes.md', 'ReaWebAPI/docs/release-notes.zh-CN.md'):
                text = re.sub(r'\A# ReaWebAPI[ \t]*\r?\n', f'# ReaWebAPI v{version}\n', text, count=1)
            content = text.encode('utf-8')
        elif name in ('ReaWebAPI/SDK/modern/tsconfig.json', 'ReaWebAPI/SDK/runtime-demo/index.html'):
            # Source examples are nested; packaged examples remain beside the SDK declarations.
            content = content.replace(b'../../../runtime/', b'../')
        files[name] = content
    files[api_reference.INSTALLED] = reference if reference is not None else api_reference.render(version, revision)
    metadata = dict(version=version, revision=revision)
    files['ReaWebAPI/SDK/BUILD.json'] = (json.dumps(metadata, indent=2) + '\n').encode()
    return files


def stage_sdk(stage, version, revision='local', root=ROOT, reference=None):
    files = payload(root, version, revision, reference)
    # Remove the old packaged copy when an install prefix is reused. Source notes stay local.
    for pattern in ('VALIDATION*.md', 'SMOKE_TEST*.md', '*-isolation-validation*.md'):
        for path in (stage / 'ReaWebAPI/docs').glob(pattern):
            path.unlink()
    kept = clean_stage(stage)
    if kept:
        raise ValueError(f"Unexpected retired paths in staging tree: {kept}")
    for directory in ('ReaWebAPI/SDK/video-preview', 'Scripts/ReaWebAPI/Example/video-preview'):
        (stage / directory / 'ReaWebAPI_VideoPreview.lua').unlink(missing_ok=True)
    # Remove only previously packaged assets when reusing a staging directory.
    demos = stage / 'Scripts/ReaWebAPI/Example'
    sdk = stage / 'ReaWebAPI/SDK'
    for directory in (demos, sdk):
        for name in ('eel-backend', 'eel-mixer', 'lua-backend', 'browser-rust-wasm',
                     'external-client', 'native-service', 'native-transport', 'frameless', 'transparent'):
            for asset in ('app.js', 'style.css'):
                (directory / name / asset).unlink(missing_ok=True)
        (directory / 'external-client/control.js').unlink(missing_ok=True)
    for name in ('app.js', 'style.css', 'logo.svg'):
        (demos / name).unlink(missing_ok=True)
    for name in ('starter/app.js', 'starter/style.css', 'starter/jsconfig.json', 'modern/src/style.css',
                 'runtime-demo/app.js', 'runtime-demo/style.css', 'isolation/app.js',
                 'web-runtime/app.js', 'web-runtime/style.css', 'web-runtime/ui.js'):
        (sdk / name).unlink(missing_ok=True)
    for name, content in files.items():
        path = stage / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)


def build_sdk(directory, version, revision='local', root=ROOT, reference=None):
    files = payload(root, version, revision, reference)
    files['SHA256SUMS.txt'] = ''.join(f'{hashlib.sha256(data).hexdigest()}  {name}\n'
                                    for name, data in sorted(files.items())).encode('utf-8')
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / f'ReaWebAPI-SDK-v{version}.zip'
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as archive:
        for name, data in sorted(files.items()):
            info = zipfile.ZipInfo(name)
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, data)
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument('--stage', type=Path, help='Merge SDK/docs into an install prefix')
    target.add_argument('--output', type=Path, help='Write the standalone SDK ZIP to this directory')
    parser.add_argument('--revision', default=api_reference.revision_id())
    parser.add_argument('--reference', type=Path, help='Verified reference artifact directory')
    args = parser.parse_args()
    version = source_version()
    reference = api_reference.checked(args.reference, version, args.revision) if args.reference else None
    if args.stage:
        stage_sdk(args.stage, version, args.revision, reference=reference)
        print(f'Staged SDK and documentation for v{version}')
    else:
        print(build_sdk(args.output, version, args.revision, reference=reference))


if __name__ == '__main__':
    main()
