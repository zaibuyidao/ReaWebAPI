"""Stage Video Preview renderers without the example's REAPER-facing UI."""
from pathlib import Path


def stage_video_preview_renderers(app: Path):
    html = (Path(__file__).resolve().parents[1] / 'examples/integrations/video-preview/index.html').read_text(encoding='utf-8')
    _, script_tag, source = html.partition('<script type="module" id="video-preview-js">')
    renderers, app_marker, _ = source.partition('\n// BEGIN app\n')
    if not script_tag or not app_marker:
        raise ValueError('Video Preview renderer code is missing')
    (app / 'video-preview.js').write_text(renderers, encoding='utf-8')
