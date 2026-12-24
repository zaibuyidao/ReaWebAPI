import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.validate_app import validate


class MetadataTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix='reaweb-entry-')
        self.addCleanup(temporary.cleanup)
        self.entry = Path(temporary.name) / 'main.htm'

    def test_header_and_read_only_validation(self):
        self.entry.write_text('<head><title>Window</title><template><meta name=application-name content=bad></template>'
                              '<META CONTENT="Mix &amp; 音" NAME=application-name>'
                              '<meta name=reawebapi-version content=1.2.3-beta.2>'
                              '<meta name=author content=Alice></head><meta name=description content=ignored>', encoding='utf-8')
        before = self.entry.read_bytes()
        info, path = validate(self.entry)
        self.assertEqual(path, self.entry.resolve())
        self.assertEqual(info, dict(name='Mix & 音', version='1.2.3-beta.2', author='Alice', description=None))
        self.assertEqual(self.entry.read_bytes(), before)
        self.assertEqual(list(self.entry.parent.iterdir()), [self.entry])

    def test_fallback_and_invalid_fields(self):
        self.entry.write_text('<title>Title</title>')
        self.assertEqual(validate(self.entry)[0]['name'], 'Title')
        self.entry.write_text(' ' * 65536 + '<title>Late</title>')
        self.assertEqual(validate(self.entry)[0]['name'], self.entry.parent.name)
        for markup in ('<meta name=application-name content="">', '<meta name=reawebapi-version content=beta>'):
            self.entry.write_text(markup)
            warnings = []
            info, _ = validate(self.entry, warn=warnings.append)
            self.assertEqual(info['name'], self.entry.parent.name)
            self.assertIsNone(info['version'])
            self.assertEqual(len(warnings), 1)
        with self.assertRaises(ValueError):
            validate(self.entry.parent)

    def test_first_valid_fields_and_byte_limit(self):
        self.entry.write_text('<meta name=reawebapi-version content=invalid>'
                              '<meta name=reawebapi-version content=1.2.3-rc.1>'
                              '<meta name=author content="' + 'é' * 513 + '">'
                              '<meta name=author content="A&nbsp;B">'
                              '<meta name=description content="a > b &notit;">', encoding='utf-8')
        warnings = []
        info, _ = validate(self.entry, warn=warnings.append)
        self.assertEqual(info['version'], '1.2.3-rc.1')
        self.assertEqual(info['author'], 'A\xa0B')
        self.assertEqual(info['description'], 'a > b &notit;')
        self.assertEqual(len(warnings), 2)

    def test_shipped_metadata(self):
        for name in ('main-demo', 'templates/starter', 'templates/modern', 'runtime-features/isolation',
                     'runtime-features/runtime-demo', 'integrations/native-service', 'backends/lua-backend'):
            entry = ROOT / 'examples' / name / 'index.html'
            self.assertTrue(validate(entry)[0]['version'], name)
            self.assertFalse((entry.parent / 'app.json').exists())
