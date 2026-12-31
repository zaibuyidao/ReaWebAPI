"""Regression checks for the offline Help generator and prebuilt page validation."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools import api_reference as ref


class ReferenceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.version = ref.source_version()
        cls.revision = 'help-test'
        cls.page = ref.render(cls.version, cls.revision)
        cls.entries = ref.validate_page(cls.page, cls.version, cls.revision)

    def test_jsfx_contract(self):
        items = {e['id']: e for e in self.entries}
        methods = {key.removeprefix('service.jsfx.') for key in items if key.startswith('service.jsfx.')}
        self.assertEqual(methods, ref.jsfx_service_names())
        self.assertTrue({'getIdentity', 'getEditorSize', 'setEditorSize', 'setParam', 'openStream'} <= methods)
        for key in ('jsfx.connectJSFX', 'type.JSFXConnection.editor.setSize',
                    'type.JSFXConnection.streams.open', 'type.JSFXResources.readChunk'):
            self.assertTrue(items[key]['signatures'])
        identity = items['type.JSFXConnection.getIdentity']
        self.assertEqual(identity['signatures'][0]['result'], 'Promise<JSFXIdentity>')
        self.assertIn('type.JSFXIdentity', identity['related'])
        self.assertIn('service.jsfx.getIdentity', identity['related'])
        for key in ('runtime.debug.getDiagnostics', 'host.ReaWeb_GetDiagnostics', identity['id']):
            self.assertIn('guide.diagnostics', items[key]['related'])

    def test_bilingual_summaries(self):
        items = {e['name']: e for e in self.entries}
        for name, (en, zh) in ref.translations('descriptions.tsv', 2).items():
            with self.subTest(name=name):
                self.assertEqual((items[name]['en'], items[name]['zh']), (en, zh))
                self.assertTrue(en.endswith('.'))
                self.assertTrue(zh.endswith('。'))
        for comment, (zh,) in ref.translations('comments.zh-CN.tsv', 1).items():
            with self.subTest(comment=comment):
                self.assertTrue(zh.endswith('。'))

    def test_audio_source_help(self):
        items = {e['id']: e for e in self.entries}
        opener = items['runtime.audio.openSource']
        self.assertIn('type.ReaWebAudioSource', opener['related'])
        for name in ('ReaWebAudioSource', 'ReaWebAudioSource.closed', 'ReaWebAudioBlock', 'ReaWebAudioReadOptions'):
            for lang in ('en', 'zh'):
                self.assertTrue(items['type.' + name][lang])
        for method, term in [('readSamples', 'startFrame'), ('readChunks', 'chunkFrames'), ('close', 'AUDIO_ABORTED')]:
            entry = items['type.ReaWebAudioSource.' + method]
            self.assertIn(opener['id'], entry['related'])
            self.assertIn('source.' + method + '(', opener['examples']['js'])
            for lang in ('detailEn', 'detailZh'):
                self.assertIn(term, ' '.join(entry[lang]))
        for lang in ('detailEn', 'detailZh'):
            self.assertIn('capabilities.runtime.audio.fileSources', ' '.join(opener[lang]))

    def test_missing_service_entry(self):
        entries = [e for e in self.entries if e['id'] != 'service.jsfx.getIdentity']
        with self.assertRaisesRegex(ValueError, 'missing.*getIdentity'):
            ref.verify_contents(self.page, entries)

    def test_inconsistent_index_data(self):
        with self.assertRaisesRegex(ValueError, 'Duplicate API anchors'):
            ref.verify_contents(self.page, self.entries + [self.entries[0]])
        broken = dict(self.entries[0], related=['missing.entry'])
        with self.assertRaisesRegex(ValueError, 'Broken Help links'):
            ref.verify_contents(self.page, [broken, *self.entries[1:]])
        with self.assertRaisesRegex(ValueError, 'Missing Help entries.*JSFXIdentity'):
            ref.verify_contents(self.page, [e for e in self.entries if e['id'] != 'type.JSFXIdentity'])

    def test_duplicate_and_incomplete_translations(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(ref, 'TEMPLATES', Path(tmp)):
            for text in ('method\tEnglish\t\n', 'method\tEnglish\t中文\n' * 2):
                (Path(tmp) / 'test.tsv').write_text(text, encoding='utf-8')
                with self.assertRaisesRegex(ValueError, 'translation for method'):
                    ref.translations('test.tsv', 2)

    def test_prebuilt_checks_content_even_with_matching_digest(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)

            def write(page):
                (folder / ref.NAME).write_bytes(page)
                manifest = dict(version=self.version, revision=self.revision, sha256=hashlib.sha256(page).hexdigest())
                (folder / 'reference.json').write_text(json.dumps(manifest), encoding='utf-8')

            write(self.page)
            self.assertEqual(ref.checked(folder, self.version, self.revision), self.page)
            with self.assertRaisesRegex(ValueError, 'revision'):
                ref.checked(folder, self.version, 'wrong-revision')
            (folder / ref.NAME).write_bytes(self.page + b' ')
            with self.assertRaisesRegex(ValueError, 'sha256'):
                ref.checked(folder, self.version, self.revision)
            identity = self.page.index(b'<article id="type.JSFXIdentity">')
            for before, after, error in [
                (b'<article id="type.JSFXIdentity">', b'<article id="type.JSFXConnection">', 'one article'),
                (b'href="#guide.diagnostics"', b'href="#missing"', 'index'),
                (b'<p class="zh" lang="zh">', b'<p>', 'zh description'),
                (b'<p class="en" lang="en">', b'<p>', 'en description'),
                (b'</article>', b'<a href="#missing">See also</a></article>', 'Broken Help links'),
            ]:
                with self.subTest(error=error):
                    start = identity if before.startswith(b'<p ') else 0
                    self.assertIn(before, self.page[start:])
                    write(self.page[:start] + self.page[start:].replace(before, after, 1))
                    with self.assertRaisesRegex(ValueError, error):
                        ref.checked(folder, self.version, self.revision)


if __name__ == '__main__':
    unittest.main()
