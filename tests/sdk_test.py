import hashlib
import json
from pathlib import Path
import posixpath
import re
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.package_sdk import build_sdk, payload
from tools.clean_retired_mirror import RETIRED, clean_stage


def check_links(files):
    for path, data in files.items():
        if not path.endswith('.md'):
            continue
        text = data.decode('utf-8-sig')
        for target in re.findall(r'\]\(([^)]+)\)', text):
            if re.match(r'\w+://', target):
                continue
            page, _, anchor = target.partition('#')
            name = posixpath.normpath(posixpath.join(posixpath.dirname(path), page)) if page else path
            assert name in files, f'{path}: missing link target {target}'
            if anchor:
                headings = re.findall(r'^#+\s+(.+)$', files[name].decode('utf-8-sig'), re.M)
                slugs = {re.sub(r'[^\w\s-]', '', h.strip().lower()).replace(' ', '-') for h in headings}
                assert anchor in slugs, f'{path}: missing anchor {target}'


class SdkTests(unittest.TestCase):
    def test_complete_reference_and_source_links(self):
        files = {p.relative_to(ROOT).as_posix(): p.read_bytes() for directory in ('docs', 'runtime', 'api', 'examples')
                 for p in (ROOT / directory).rglob('*') if p != ROOT / 'docs/VALIDATION.md'
                 and not p.is_relative_to(ROOT / 'docs/proposals')
                 and 'node_modules' not in p.parts and 'dist' not in p.parts and p.is_file() and p.suffix in ('.md', '.ts', '.mts', '.js', '.mjs', '.json', '.lua', '.html', '.css')}
        files.update({n: (ROOT / n).read_bytes() for n in ('README.md', 'README.zh-CN.md', 'THIRD_PARTY.md', 'LICENSE.md', 'COPYING', 'COPYING.LESSER')})
        files.update({n: (ROOT / n).read_bytes() for n in ('src/public/reaweb_service.h', 'src/public/reaweb_stream.h', 'src/public/reaweb_tasks.h', 'tests/native_service_extension.cpp', 'tests/native_stream_extension.cpp')})
        for name in ('browser-rust-wasm/src/lib.rs', 'native-http-client/main.cpp'):
            path = 'examples/integrations/' + name
            files[path] = (ROOT / path).read_bytes()
        check_links(files)

    def test_sdk_does_not_require_local_validation(self):
        read_bytes = Path.read_bytes

        def read_without_validation(path):
            if path.parent == ROOT / 'docs' and (path.name.startswith(('VALIDATION', 'SMOKE_TEST')) or '-isolation-validation' in path.name):
                raise FileNotFoundError(path)
            return read_bytes(path)

        with patch.object(Path, 'read_bytes', read_without_validation):
            files = payload(ROOT, '0.1.8.3', 'test-sdk')
        self.assertFalse(any(name.startswith('ReaWebAPI/docs/') and
                             ('-isolation-validation' in name or Path(name).name.startswith(('VALIDATION', 'SMOKE_TEST')))
                             for name in files))
        check_links(files)

    def test_upgrade_preserves_modified_files_and_user_content(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            old = root / 'previous.zip'
            with zipfile.ZipFile(old, 'w') as archive:
                for name in RETIRED:
                    archive.writestr(name, b'old release')
            with zipfile.ZipFile(old) as archive:
                archive.extractall(root)
                modified = root / RETIRED[0]
                modified.write_bytes(b'user changes')
                user_file = root / 'ReaWebAPI/SDK/api/custom.json'
                user_file.write_bytes(b'user data')
                self.assertEqual(clean_stage(root, archive), [RETIRED[0]])
                self.assertEqual(modified.read_bytes(), b'user changes')
                self.assertEqual(user_file.read_bytes(), b'user data')
                self.assertFalse(any((root / name).exists() for name in RETIRED[1:]))

    def test_standalone_sdk_content_links_and_checksums(self):
        with tempfile.TemporaryDirectory() as directory:
            archive = build_sdk(Path(directory), '0.1.8.3', 'test-sdk')
            self.assertEqual(archive.name, 'ReaWebAPI-SDK-v0.1.8.3.zip')
            with zipfile.ZipFile(archive) as z:
                files = {name: z.read(name) for name in z.namelist()}
                self.assertFalse(any(name.startswith('ReaWebAPI/docs/') and
                             ('-isolation-validation' in name or Path(name).name.startswith(('VALIDATION', 'SMOKE_TEST')))
                             for name in files))
                self.assertFalse(any(name.startswith('UserPlugins/') or name.endswith(('.dll', '.so', '.dylib')) for name in files))
                metadata = json.loads(files['ReaWebAPI/SDK/BUILD.json'])
                self.assertEqual(metadata['version'], '0.1.8.3')
                for notes in ('release-notes.md', 'release-notes.zh-CN.md'):
                    content = files['ReaWebAPI/docs/' + notes]
                    self.assertRegex(content, rb'\A# ReaWebAPI\r?\n', notes)
                    self.assertNotRegex(content, rb'\bv?\d+\.\d+\.\d+', notes)
                self.assertNotIn('externalAPI', metadata)
                self.assertTrue(set(RETIRED).isdisjoint(files))
                self.assertEqual(metadata['revision'], 'test-sdk')
                self.assertIn('ReaWebAPI/SDK/web-runtime/modules/空 格#%.js', files)
                self.assertIn(b'type="module"', files['ReaWebAPI/SDK/web-runtime/index.html'])
                self.assertIn('ReaWebAPI/SDK/runtime-api.d.ts', files)
                for path in ('external-client/index.html', 'browser-rust-wasm/src/lib.rs',
                             'browser-rust-wasm/Cargo.toml', 'native-http-client/main.cpp',
                             'native-http-client/CMakeLists.txt'):
                    self.assertIn('ReaWebAPI/SDK/' + path, files)
                self.assertTrue(files['ReaWebAPI/SDK/browser-rust-wasm/reaweb_remote.wasm'].startswith(b'\0asm'))
                for suffix in ('', '.zh-CN'):
                    self.assertIn(b'native.batch', files[f'ReaWebAPI/docs/external-native-protocol{suffix}.md'])
                manual = files['ReaWebAPI/docs/reawebapihelp.html'].decode()
                data = manual.split('<script type="application/json" id="reference-data">', 1)[1].split('</script>', 1)[0]
                entries = {entry['id']: entry for entry in json.loads(data)['entries']}
                guide = entries['guide.jsfx-webui']
                self.assertIn('type.JSFXWebUIAssociation', guide['related'])
                association = entries['type.JSFXWebUIAssociation']
                self.assertIn('guide.jsfx-webui', association['related'])
                sample = json.loads(guide['examples']['JSON'])['JSFX_WebUI']
                self.assertEqual(sample['entry'], 'index.html')
                self.assertEqual(sample['crossOriginIsolation'], 'required')
                for field in ('dawKeyboard', 'crossOriginIsolation', 'videoHighRefreshRate'):
                    self.assertIn(field, association['definitions'][0])
                    self.assertIn(field, sample)
                self.assertIn('ReaWebAPI/docs/runtime-api-inventory.md', files)
                self.assertIn('ReaWebAPI/SDK/runtime-demo/index.html', files)
                self.assertEqual({Path(name).name for name in files if name.startswith('ReaWebAPI/SDK/native-stream/')},
                                 {'index.html', 'reawebapi-native-stream.lua', 'README.md'})
                self.assertEqual({Path(name).name for name in files if name.startswith('ReaWebAPI/SDK/native-transport/')},
                                 {'index.html', 'reawebapi-native-transport.lua', 'README.md'})
                self.assertIn('ReaWebAPI/SDK/lua-backend/reawebapi-lua-backend.lua', files)
                for demo in ('eel-backend', 'eel-mixer'):
                    for name in (f'reawebapi-{demo}.eel', 'index.html', 'README.md', 'README.zh-CN.md'):
                        content = (ROOT / 'examples/backends' / demo / name).read_bytes()
                        if name.endswith('.md'):
                            content = content.replace(b'../../../docs/', b'../../docs/')
                        self.assertEqual(files[f'ReaWebAPI/SDK/{demo}/{name}'], content)
                for demo in ('analyzer', 'curve', 'resource', 'native-api'):
                    folder = f'ReaWebAPI/SDK/jsfx/examples/{demo}'
                    self.assertIn(b'JSFXWebUIAssociation', files[f'{folder}/jsfx-webui.d.mts'])
                    ui = json.loads(files[f'{folder}/{demo}.json'])['JSFX_WebUI']
                    self.assertIs(ui['dawKeyboard'], True)
                    self.assertEqual(ui['crossOriginIsolation'], 'off')
                    self.assertIs(ui['videoHighRefreshRate'], False)
                preview = 'ReaWebAPI/SDK/video-preview/'
                for name in ('README.md', 'reawebapi-video-preview.lua'):
                    self.assertIn(b'v0.3.10.19', files[preview + name])
                self.assertIn(b'"videoHighRefreshRate":true', files[preview + 'reawebapi-video-preview.lua'])
                self.assertIn('ReaWebAPI/SDK/tools/validate_app.py', files)
                self.assertFalse(any(name.endswith(('/app.json', '/app-manifest.schema.json')) or '/.reawebapi/' in name for name in files))
                for app in ('starter', 'runtime-demo', 'web-runtime', 'modern', 'lua-backend', 'eel-backend', 'eel-mixer', 'native-service'):
                    page = files[f'ReaWebAPI/SDK/{app}/index.html']
                    self.assertIn(b'name="application-name"', page)
                    self.assertIn(b'name="reawebapi-version"', page)
                for name in ('LICENSE.md', 'COPYING', 'COPYING.LESSER', 'THIRD_PARTY.md'):
                    self.assertEqual(files[f'ReaWebAPI/{name}'], (ROOT / name).read_bytes())
                for line in files['SHA256SUMS.txt'].decode().splitlines():
                    digest, name = line.split('  ', 1)
                    self.assertEqual(hashlib.sha256(files[name]).hexdigest(), digest)
                check_links(files)
                for app in ('eel-backend', 'eel-mixer', 'lua-backend', 'browser-rust-wasm', 'external-client',
                            'native-service', 'isolation', 'runtime-demo', 'web-runtime', 'starter', 'frameless', 'transparent'):
                    prefix = f'ReaWebAPI/SDK/{app}/'
                    page = files[prefix + 'index.html']
                    for title in (b'<!-- CSS /', b'<!-- HTML /', b'<!-- JavaScript /'):
                        self.assertIn(title, page)
                    self.assertNotRegex(page, rb'<script[^>]+src=|<link[^>]+stylesheet')
                    self.assertFalse(any(prefix + old in files for old in ('app.js', 'ui.js', 'control.js', 'style.css')))
                self.assertIn(b'native.run', files['ReaWebAPI/SDK/external-client/index.html'])
                self.assertEqual(files['ReaWebAPI/SDK/starter/index.html'], (ROOT / 'examples/templates/starter/index.html').read_bytes())
                modern = json.loads(files['ReaWebAPI/SDK/modern/tsconfig.json'])
                self.assertIn('../*.d.ts', modern['include'])
                self.assertIn(b'path="../reaper.d.ts"', files['ReaWebAPI/SDK/runtime-demo/index.html'])


if __name__ == '__main__':
    unittest.main()
