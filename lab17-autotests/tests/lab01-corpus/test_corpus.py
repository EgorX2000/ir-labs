"""Offline checks of three extractors, filtering, and statistics."""
import io
import json
from pathlib import Path
import sys
import shutil
import subprocess
import tempfile
import unittest
from contextlib import redirect_stdout
from unittest.mock import patch
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import corpus

class CorpusTests(unittest.TestCase):
    def test_extract_three_sites(self):
        samples = {
            'ixbt': '<div id="publication-42"><p>Текст <b>статьи</b>.</p></div>',
            'overclockers': '<div itemprop="articleBody"><p>Текст <b>статьи</b>.</p></div>',
            'ichip': '<div class="article-content__body" itemprop="articleBody"><p>Текст <b>статьи</b>.</p></div>',
        }
        for source, block in samples.items():
            with self.subTest(source=source):
                html = '<h1>Название</h1><nav>Меню</nav>' + block + '<aside>Реклама</aside>'
                result = corpus.extract(source, html)
                self.assertEqual(result['title'], 'Название')
                self.assertEqual(result['words'], 2)
                self.assertNotIn('Меню', result['text'])
                self.assertNotIn('Реклама', result['text'])

    def test_contents_and_author_are_excluded(self):
        oc = '<h1>Плата</h1><div itemprop="articleBody"><h3>Оглавление</h3><ul><li>Повтор раздела</li></ul><h3>Вступление</h3><p>Реальный текст.</p></div>'
        self.assertNotIn('Повтор раздела', corpus.extract('overclockers', oc)['text'])
        ichip = '<h1>Плата</h1><div class="article-content__body" itemprop="articleBody"><div class="article-content__container"><p>Реальный текст.</p></div><div class="article-content__container"><p>Автор и похожие статьи.</p></div></div>'
        self.assertEqual(corpus.extract('ichip', ichip)['text'].strip(), 'Реальный текст.')

    def test_word_rule_and_missing_block(self):
        self.assertEqual(corpus.word_count('Wi-Fi, Ryzen 5 и ёж, café'), 5)
        for source in corpus.SOURCES:
            with self.subTest(source=source):
                with self.assertRaisesRegex(ValueError, 'article_block_missing'):
                    corpus.extract(source, '<h1>Страница проверки</h1>')

    def test_real_saved_examples(self):
        examples = {
            'ixbt': '6a0a578eedb5e043',
            'overclockers': 'dd44f5630294dba6',
            'ichip': '3b28ca9993e23a42',
        }
        for source, docid in examples.items():
            with self.subTest(source=source):
                path = corpus.RAW / (docid + '.html')
                self.assertTrue(path.exists())
                result = corpus.extract(source, path.read_bytes())
                self.assertTrue(result['title'])
                self.assertGreaterEqual(result['words'], 1000)
                self.assertNotIn('\ufffd', result['text'][:1000])

    def test_cli_and_saved_byte_sizes(self):
        """CLI statistics and every saved sample agree with physical UTF-8 files."""
        for path in corpus.META.glob('*.json'):
            row = json.loads(path.read_text(encoding='utf-8'))
            if row.get('representation') != 'http_response' or row.get('source') not in corpus.SOURCES:
                continue
            text_file = corpus.TEXT / (row['id'] + '.txt')
            raw_file = corpus.RAW / (row['id'] + '.html')
            self.assertEqual(row['text_bytes'], text_file.stat().st_size)
            self.assertEqual(row['raw_bytes'], raw_file.stat().st_size)
        with tempfile.TemporaryDirectory(dir=corpus.ROOT / 'tmp') as td:
            root = Path(td)
            shutil.copy2(corpus.ROOT / 'corpus.py', root / 'corpus.py')
            (root / 'results').mkdir()
            (root / 'data' / 'meta').mkdir(parents=True)
            url = 'https://www.ixbt.com/platform/example.html'
            (root / 'results' / 'manifest.json').write_text(json.dumps([{'source':'ixbt','url':url}]),encoding='utf-8')
            row = {'source':'ixbt','url':url,'status':'accepted','representation':'http_response',
                   'raw_bytes':100,'text_bytes':20,'words':1000,'sha256_text':'example'}
            (root / 'data' / 'meta' / 'example.json').write_text(json.dumps(row),encoding='utf-8')
            proc = subprocess.run([sys.executable,str(root / 'corpus.py'),'stats'],
                                  cwd=root,capture_output=True,text=True,check=True)
            summary = json.loads((root / 'results' / 'stats.json').read_text(encoding='utf-8'))
            self.assertEqual(summary['sources']['all']['raw_bytes'],100)
            self.assertEqual(summary['sources']['all']['mean_text_bytes'],20)
            self.assertIn('"accepted": 1',proc.stdout)

    def test_duplicate_short_error(self):
        (corpus.ROOT / 'tmp').mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=corpus.ROOT / 'tmp') as td:
            base = Path(td)
            results, raw, texts, meta = [base / name for name in ('results','raw','texts','meta')]
            results.mkdir()
            urls = [f'https://www.ixbt.com/platform/test-{i}.html' for i in range(4)]
            (results / 'manifest.json').write_text(json.dumps([{'source':'ixbt','url':u} for u in urls]))
            long = ('<h1>Тест</h1><div id="publication-1"><p>' + 'слово '*1000 + '</p></div>').encode()
            short = '<div id="publication-1"><p>коротко</p></div>'.encode()
            def fetch(url):
                if url == urls[3]: raise RuntimeError('HTTP 503')
                return short if url == urls[2] else long
            with patch.object(corpus,'RESULTS',results), patch.object(corpus,'RAW',raw), \
                 patch.object(corpus,'TEXT',texts), patch.object(corpus,'META',meta), \
                 patch.object(corpus,'SOURCES',('ixbt',)), patch.object(corpus,'download',side_effect=fetch), \
                 patch.object(corpus.time,'sleep',return_value=None), redirect_stdout(io.StringIO()):
                corpus.collect(4,1000,0)
            statuses=[json.loads(p.read_text())['status'] for p in meta.glob('*.json')]
            self.assertCountEqual(statuses,['accepted','duplicate','short','error'])
            with patch.object(corpus,'RESULTS',results), patch.object(corpus,'META',meta), \
                 patch.object(corpus,'SOURCES',('ixbt',)), redirect_stdout(io.StringIO()):
                summary=corpus.stats()['sources']['all']
            self.assertEqual(summary['saved'],3)
            self.assertEqual(summary['accepted'],1)
            self.assertEqual(summary['status']['error'],1)

if __name__ == '__main__': unittest.main()
