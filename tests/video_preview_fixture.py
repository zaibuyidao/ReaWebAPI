"""Stage dependencies for disposable REAPER video tests."""
from pathlib import Path
import shutil


def stage_linux_video_runtime(extension: Path, plugins: Path):
    arch = extension.name.removeprefix('reaper_reawebapi-').removesuffix('.so')
    helper = extension.parent / ('reawebapi-webview-' + arch)
    shutil.copy2(helper, plugins / helper.name)
    runtime = extension.parent / ('reawebapi-webkit-' + arch)
    if runtime.is_dir():
        (plugins / runtime.name).symlink_to(runtime.resolve(), target_is_directory=True)
    video = extension.parent / ('reawebapi-video-' + arch)
    if video.is_dir():
        shutil.copytree(video, plugins / video.name)


def stage_video_preview_renderers(app: Path):
    html = (Path(__file__).resolve().parents[1] / 'examples/integrations/video-preview/index.html').read_text(encoding='utf-8')
    _, script_tag, source = html.partition('<script type="module" id="video-preview-js">')
    renderers, app_marker, _ = source.partition('\n// BEGIN app\n')
    if not script_tag or not app_marker:
        raise ValueError('Video Preview renderer code is missing')
    (app / 'video-preview.js').write_text(renderers, encoding='utf-8')
