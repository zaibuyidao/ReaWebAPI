"""Assemble ReaPack binaries and the Demo, then optionally publish a complete release."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time
from urllib.parse import quote
import zipfile

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools import api_reference
from tools.native_registry import inventory, manifest_bytes
from tools.clean_retired_mirror import RETIRED
from tools.package_sdk import build_sdk
from tools.version import source_version

TARGETS = [
    ('windows', 'x64', 'win64', 'reaper_reawebapi-x64.dll'),
    ('macos', 'arm64', 'darwin-arm64', 'reaper_reawebapi-arm64.dylib'),
    ('macos', 'x86_64', 'darwin64', 'reaper_reawebapi-x86_64.dylib'),
    ('linux', 'x86_64', 'linux64', 'reaper_reawebapi-x86_64.so'),
    ('linux', 'aarch64', 'linux-aarch64', 'reaper_reawebapi-aarch64.so'),
]


def native_files():
    for platform, arch, reapack, binary in TARGETS:
        yield reapack, binary
        if platform == 'linux':
            yield reapack, f'reawebapi-webview-{arch}'
            yield reapack, f'reawebapi-video-{arch}/reawebapi-video-{arch}.so'


def version_notes(version):
    text = (Path(__file__).resolve().parents[1] / 'docs/release-notes.md').read_text(encoding='utf-8')
    # The unversioned heading describes this checkout. Published titles and
    # packaged notes receive their version from CMake, without a second edit.
    match = re.search(r'^# ReaWebAPI(?: v' + re.escape(version) + r')?[ \t]*\r?\n(.*?)(?=^# |\Z)',
                      text, re.MULTILINE | re.DOTALL)
    if not match:
        raise ValueError(f'Missing release notes for v{version}')
    return match.group(1).strip()


def release_body(repo, version):
    chinese = (Path(__file__).resolve().parents[1] / 'docs/release-notes.zh-CN.md').read_text(encoding='utf-8').split('\n', 1)[1].strip()
    base = f'https://github.com/{repo}/releases/download/v{version}'
    platforms = [('Windows x64', 'windows-x64'), ('macOS ARM64', 'macos-arm64'),
                 ('macOS Intel', 'macos-x86_64'), ('Linux x64', 'linux-x86_64'),
                 ('Linux ARM64', 'linux-aarch64')]
    downloads = '\n'.join(f'- [{label}]({base}/ReaWebAPI-{target}-v{version}.zip)' for label, target in platforms)
    return (version_notes(version) + '\n\n## 简体中文\n\n' + chinese + '\n\n## Downloads / 下载\n\n' + downloads + '\n\n' +
            f'[SDK]({base}/ReaWebAPI-SDK-v{version}.zip) · '
            f'[ReaPack]({base}/ReaWebAPI-ReaPack-v{version}.zip) · '
            f'[SHA-256]({base}/SHA256SUMS.txt)\n\n'
            'Platform packages include the extension, SDK and examples. Extract into the REAPER resource directory and restart REAPER. '
            'On Linux, keep the matching WebKit helper beside the extension with execute permission, and retain the `reawebapi-video-<arch>/` and bundled `reawebapi-webkit-<arch>/` subdirectories.\n\n'
            '平台安装包包含扩展、SDK 和示例。解压到 REAPER 资源目录后重启。'
            'Linux 的同架构 WebKit 辅助程序与扩展放在同一目录，并赋予执行权限，保留 `reawebapi-video-<arch>/` 与随包提供的 `reawebapi-webkit-<arch>/` 子目录。\n\n'
            'The SDK provides type declarations and templates. The ReaPack package provides binaries, the Demo, offline API reference and repository metadata.\n\n'
            'SDK 提供类型声明和开发模板，ReaPack 包提供二进制文件、Demo、离线 API 手册和仓库索引元数据。\n\n'
            f'[API Reference](https://{repo.split("/")[0]}.github.io/{repo.split("/")[1]}/reawebapihelp.html) · '
            f'[Documentation / 文档](https://github.com/{repo}#readme)\n')


def demo_entries(directory):
    if not directory.is_dir():
        raise ValueError(f'Missing Demo directory: {directory}')
    # ReaPack ships only the main Demo, not the other example applications.
    names = ('ReaWebAPI_Demo.lua', 'app.js', 'app.json', 'index.html', 'logo.svg', 'style.css')
    entries = [directory / name for name in names]
    for path in entries:
        if not path.is_file():
            raise ValueError(f'Missing Demo file: {path.name}')
    return entries


HELP_LAUNCHER = 'ReaWebAPI - API Reference.lua'


def web_entries(demo_directory, reference, sdk_manifest=None):
    files = {path.name: path.read_bytes() for path in demo_entries(demo_directory)}
    files['api-reference/native-api.json'] = (manifest_bytes(inventory(api_reference.SDK_HEADER))
                                              if sdk_manifest is None else sdk_manifest)
    files['api-reference/' + HELP_LAUNCHER] = (api_reference.TEMPLATES / HELP_LAUNCHER).read_bytes()
    files['api-reference/' + api_reference.NAME] = reference
    return files


def descriptor(version, demo_directory=None, entries=None):
    if demo_directory is None:
        demo_directory = Path(__file__).resolve().parents[1] / 'examples/main-demo'
    if entries is None:
        entries = web_entries(demo_directory, b"", b"")
    lines = ['@description ReaWebAPI: Web Runtime for REAPER', f'@version {version}', '@author zaibuyidao',
             '@link https://github.com/zaibuyidao/ReaWebAPI', '@provides']
    for platform, name in native_files():
        url = f'https://raw.githubusercontent.com/zaibuyidao/ReaScripts/$commit/ReaWebAPI/extension/{quote(name, safe="/")}'
        lines.append(f'  [{platform} extension] {name} {url}')
    for name in entries:
        # An .ext package defaults to extension targets, so the launcher also
        # needs an explicit script type for Action List registration.
        options = 'script main' if name.endswith('.lua') else 'script nomain'
        url = f'https://raw.githubusercontent.com/zaibuyidao/ReaScripts/$commit/ReaWebAPI/web/{quote(name, safe="/")}'
        lines.append(f'  [{options}] web/{name} {url}')
    changes = re.split(r'^## (?:更新|简体中文)\s*$', version_notes(version), maxsplit=1, flags=re.MULTILINE)[0]
    lines += ['@changelog'] + ['  ' + line for line in re.findall(r'^- (.+)$', changes, re.MULTILINE)]
    return '\n'.join(lines) + '\n'


def build_reapack(directory, version, reference):
    reapack = directory / f'ReaWebAPI-ReaPack-v{version}.zip'
    with zipfile.ZipFile(reapack, 'w', zipfile.ZIP_DEFLATED, strict_timestamps=False) as archive:
        archive.write(api_reference.ROOT / 'src/runtime/licenses/quickjs-ng.txt', 'licenses/quickjs-ng.txt')
        entries = web_entries(api_reference.ROOT / 'examples/main-demo', reference)
        archive.writestr('ReaWebAPI.ext', descriptor(version, entries=entries).encode('utf-8'))
        for name, contents in entries.items():
            archive.writestr('web/' + name, contents)
        for _, name in native_files():
            # Preserve executable permission even when Actions normalized downloaded files to 0644.
            info = zipfile.ZipInfo(f'extension/{name}')
            info.create_system = 3
            info.external_attr = 0o100755 << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, (directory / Path(name).name).read_bytes())
    return reapack


def assemble(directory, version, revision, reference=None):
    assets = []
    for platform, arch, _, binary in TARGETS:
        files = [binary] + ([f'reawebapi-webview-{arch}', f'reawebapi-video-{arch}/reawebapi-video-{arch}.so'] if platform == 'linux' else [])
        bundle = directory / f'ReaWebAPI-{platform}-{arch}-v{version}.zip'
        with zipfile.ZipFile(bundle) as archive:
            if any(name.endswith(('.clap', '/ReaWebAPI_InstallVideoBackend.lua', '/CLAP-LICENSE.txt', '/licenses/clap.txt'))
                   for name in archive.namelist()):
                raise ValueError(f'Obsolete video companion in bundle: {bundle.name}')
            if set(RETIRED).intersection(archive.namelist()):
                raise ValueError(f"Retired mirror files in bundle: {bundle.name}")
            metadata = json.loads(archive.read('ReaWebAPI/BUILD.json'))
            expected = dict(version=version, platform=platform, architecture=arch, revision=revision, extension=binary)
            if metadata != expected:
                raise ValueError(f'Build metadata mismatch: {bundle.name}')
            page = archive.read(api_reference.INSTALLED)
            if reference is None:
                api_reference.validate_page(page, version, revision)
                reference = page
            if page != reference:
                raise ValueError(f'API reference mismatch: {bundle.name}')
            for name in files:
                file = directory / Path(name).name
                if not file.is_file() or not file.stat().st_size or archive.read(f'UserPlugins/{name}') != file.read_bytes():
                    raise ValueError(f'Missing or mismatched native asset: {name}')
                assets.append(file)
        assets.append(bundle)
    reapack = build_reapack(directory, version, reference)
    assets += [reapack, build_sdk(directory, version, revision, reference=reference)]
    checksums = directory / 'SHA256SUMS.txt'
    checksums.write_text(''.join(f'{hashlib.sha256(file.read_bytes()).hexdigest()}  {file.name}\n'
                                for file in sorted(assets)), encoding='ascii')
    return assets + [checksums]


def gh(*args):
    return subprocess.run(['gh', *args], text=True, capture_output=True, encoding='utf-8', check=True).stdout


def find_release(repo, tag):
    try:
        return json.loads(gh('api', f'repos/{repo}/releases/tags/{tag}'))
    except subprocess.CalledProcessError as error:
        if 'HTTP 404' not in (error.stderr or ''):
            raise
    # The by-tag endpoint can omit drafts. Reuse a draft left by an interrupted upload.
    pages = json.loads(gh('api', f'repos/{repo}/releases?per_page=100', '--paginate', '--slurp'))
    return next((item for page in pages for item in page if item['tag_name'] == tag), None)


def publish_once(repo, version, revision, assets):
    tag = f'v{version}'
    release = find_release(repo, tag)
    if release and not release['draft']:
        print(f'{tag} is already published. Increment the version for new binaries.')
        return 'skipped'
    # Refuse to attach new binaries to an existing tag for a different commit.
    try:
        tagged = json.loads(gh('api', f'repos/{repo}/commits/{tag}'))['sha']
    except subprocess.CalledProcessError as error:
        if 'HTTP 404' not in (error.stderr or '') and 'HTTP 422' not in (error.stderr or ''):
            raise
        tagged = revision
    if tagged != revision or (release and release['target_commitish'] != revision):
        raise ValueError(f'{tag} points to a different commit. Use a new version.')
    notes = assets[0].parent / 'release-notes.md'
    notes.write_text(release_body(repo, version), encoding='utf-8', newline='\n')
    if not release:
        gh('release', 'create', tag, '--repo', repo, '--target', revision, '--draft',
           '--title', f'ReaWebAPI {tag}', '--notes-file', str(notes))
    else:
        gh('release', 'edit', tag, '--repo', repo, '--title', f'ReaWebAPI {tag}', '--notes-file', str(notes))
    gh('release', 'upload', tag, '--repo', repo, '--clobber', *(str(file) for file in assets))
    # Publish only after every expected asset has been uploaded successfully.
    gh('release', 'edit', tag, '--repo', repo, '--draft=false', '--latest')
    print(f'Published https://github.com/{repo}/releases/tag/{tag}')
    return 'published'


def publish(repo, version, revision, assets):
    tag = f'v{version}'
    ref = os.environ.get('GITHUB_REF', '')
    if ref.startswith('refs/tags/') and ref != f'refs/tags/{tag}':
        raise ValueError(f'Tag {ref} does not match CMake version {tag}')
    for attempt in range(3):
        try:
            return publish_once(repo, version, revision, assets)
        except subprocess.CalledProcessError as error:
            detail = (error.stderr or error.stdout or str(error)).strip()
            print(f'GitHub release attempt {attempt + 1} failed: {detail}', file=sys.stderr, flush=True)
            transient = re.search(r'HTTP (?:429|5\d\d)\b|timed? out|timeout|connection reset|'
                                  r'connection refused|unexpected EOF|TLS handshake|temporary failure', detail, re.I)
            # Re-read release state before retrying: the server may have accepted a failed request.
            if attempt == 2 or not transient:
                raise
            delay = 5 * (attempt + 1)
            print(f'Retrying release publication in {delay}s.', file=sys.stderr, flush=True)
            time.sleep(delay)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--assets', type=Path, required=True)
    parser.add_argument('--revision', required=True)
    parser.add_argument('--reference', type=Path)
    parser.add_argument('--publish', action='store_true')
    parser.add_argument('--repo', default=os.environ.get('GITHUB_REPOSITORY'))
    args = parser.parse_args()
    version = source_version()
    reference = api_reference.checked(args.reference, version, args.revision) if args.reference else None
    assets = assemble(args.assets, version, args.revision, reference)
    print(f'Prepared v{version}: {len(assets)} release assets', flush=True)
    if args.publish:
        if not args.repo:
            parser.error('--repo is required when publishing')
        status = publish(args.repo, version, args.revision, assets)
        if output := os.environ.get('GITHUB_OUTPUT'):
            with open(output, 'a', encoding='utf-8') as stream:
                print(f'status={status}\ntag=v{version}', file=stream)


if __name__ == '__main__':
    main()
