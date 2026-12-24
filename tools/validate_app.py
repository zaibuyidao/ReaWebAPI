"""Read-only SDK preflight for local HTML entries. Does not start a WebView."""
import argparse
import codecs
from html import unescape
from html.entities import html5
from pathlib import Path
import re
import sys


# Keep the SDK's bounded header scan in step with src/web/app_name.hpp. HTMLParser
# decodes attributes before callbacks, losing the context for ambiguous entities.
_ASCII_SPACE = re.compile(r'[ \t\r\n\f]+')
_REFERENCE = re.compile(r'&(?:#([xX][0-9a-fA-F]+|[0-9]+);?|([a-zA-Z0-9]{1,32};?))')
_TAG = re.compile(r'<(/?)([a-zA-Z!?][^ \t\r\n\f/>]*)(?=[ \t\r\n\f/>])')
_TAG_END = re.compile(r"""(?:[^>"']|"[^"]*"|'[^']*')*>""")
_ATTR = re.compile(r"""([^ \t\r\n\f/=]+)(?:[ \t\r\n\f]*=[ \t\r\n\f]*(?:"([^"]*)"|'([^']*)'|([^ \t\r\n\f]+)))?""")
_RAW = {'title', 'script', 'style', 'noscript', 'textarea', 'iframe', 'xmp', 'noembed', 'noframes'}
_FIELDS = {'application-name', 'reawebapi-version', 'author', 'description'}


def header_text(raw, attribute=False):
    def decode(match):
        number, name = match.groups()
        if number:
            base = 16 if number[0] in 'xX' else 10
            digits = (number[1:] if base == 16 else number).lstrip('0')
            code = int(digits or '0', base) if len(digits) <= 8 else 0
            if not code or code > 0x10ffff or 0xd800 <= code <= 0xdfff:
                return '\ufffd'
            return unescape(f'&#{code};') if 0x80 <= code < 0xa0 else chr(code)
        for size in range(len(name), 0, -1):
            prefix = name[:size]
            if prefix in html5:
                after = raw[match.start() + size + 1:match.start() + size + 2]
                if attribute and not prefix.endswith(';') and re.match('[a-zA-Z0-9=]', after):
                    break
                return html5[prefix] + name[size:]
        return match[0]

    value = _ASCII_SPACE.sub(' ', _REFERENCE.sub(decode, raw)).strip(' ')
    return value if '\0' not in value and len(value.encode('utf-8')) <= 1024 else ''


def metadata(html, warn):
    fields = {}
    pos = depth = 0
    while (start := _TAG.search(html, pos)):
        if html.startswith('<!--', start.start()):
            end = html.find('-->', start.start() + 4)
            if end < 0:
                break
            pos = end + 3
            continue
        closing, tag = start[1], start[2].lower()
        end = _TAG_END.match(html, start.end())
        if not end:
            break
        pos = end.end()
        if tag == 'template':
            depth = max(0, depth + (-1 if closing else 1))
        elif not depth and ((closing and tag == 'head') or (not closing and tag == 'body')):
            break
        elif closing:
            continue
        elif tag == 'meta' and not depth:
            props = {}
            for key, double, single, bare in _ATTR.findall(html[start.end():pos - 1]):
                props.setdefault(key.lower(), double or single or bare)
            name = header_text(props.get('name', ''), True).lower()
            if name not in _FIELDS:
                continue
            value = header_text(props.get('content', ''), True)
            if not value or (name == 'reawebapi-version' and (len(value) > 128 or not re.fullmatch(
                    r'[0-9]+\.[0-9]+\.[0-9]+(?:-[A-Za-z0-9.-]+)?', value))):
                warn(f'Ignored invalid {name} in HTML header')
                continue
            fields.setdefault(name, value)
        elif tag in _RAW:
            close = re.compile(r'</' + tag + r'(?=[ \t\r\n\f/>])', re.ASCII | re.I).search(html, pos)
            if not close or not (end := _TAG_END.match(html, close.end())):
                break
            if tag == 'title' and not depth and 'title' not in fields:
                value = header_text(html[pos:close.start()])
                if value:
                    fields['title'] = value
                elif html[pos:close.start()].strip(' \t\r\n\f'):
                    warn('Ignored invalid title in HTML header')
            pos = end.end()
    return fields


def validate(path, *, warn=lambda message: None):
    entry = Path(path).resolve(strict=True)
    if not entry.is_file() or entry.suffix.lower() not in ('.html', '.htm'):
        raise ValueError('Expected an HTML or HTM entry file')
    with entry.open('rb') as source:
        data = source.read(65536)
    html = codecs.getincrementaldecoder('utf-8-sig')().decode(data, final=len(data) < 65536)
    fields = metadata(html, warn)
    return dict(name=fields.get('application-name') or fields.get('title') or entry.parent.name,
                version=fields.get('reawebapi-version'), author=fields.get('author'),
                description=fields.get('description')), entry


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('entry', type=Path)
    args = parser.parse_args()
    try:
        info, target = validate(args.entry, warn=lambda message: print(f'Warning: {message}', file=sys.stderr))
    except (OSError, ValueError) as error:
        parser.exit(2, f'Invalid App entry: {error}\n')
    print(f'Validated {info["name"]} {info["version"] or ""} ({target})')
