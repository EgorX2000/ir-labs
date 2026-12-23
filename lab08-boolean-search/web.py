from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import parse_qs, urlparse, urlencode
import html
import subprocess
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parent
INDEX = os.environ.get('BOOLEAN_INDEX', str(
    ROOT.parent / 'lab07-boolean-index' / 'index.bin'))
EXE = os.environ.get('BOOLEAN_EXE', str(ROOT / 'build' / 'boolean-search.exe'))
PER_PAGE = 50


class H(BaseHTTPRequestHandler):
    def do_GET(self):
        qs = parse_qs(urlparse(self.path).query)
        q = qs.get('q', [''])[0]
        page = max(0, int(qs.get('page', ['0'])[0]))

        offset = page * PER_PAGE
        limit = PER_PAGE + 1
        result = subprocess.run(
            [EXE, '--index', INDEX, '--limit',
                str(limit), '--offset', str(offset)],
            input=q + '\n',
            text=True,
            capture_output=True,
            encoding='utf-8',
            errors='replace'
        )

        if result.returncode:
            rows = []
            has_next = False
            b = '<p><b>Ошибка поиска:</b> ' + \
                html.escape(
                    result.stderr or 'не удалось запустить поисковую программу') + '</p>'
        else:
            z = result.stdout.splitlines()
            all_rows = [
                r.split('\t', 2)
                for r in z
                if len(r.split('\t', 2)) == 3 and r.split('\t', 2)[0].isdigit()
            ]
            rows = all_rows[:PER_PAGE]
            has_next = len(all_rows) > PER_PAGE
            b = '<p>No results found.</p>' if not rows and q.strip() else ''

        b = (
            '<meta charset="utf-8"><form><input name="q" value="' +
            html.escape(q) + '"><button>Search</button></form>'
            + b
            + ''.join('<p><a href="' +
                      html.escape(r[2]) + '">' + html.escape(r[1]) + '</a></p>' for r in rows)
        )

        if page > 0:
            b += f'<a href="/?{urlencode({"q": q, "page": page - 1})}">Previous</a> '
        if has_next:
            b += f'<a href="/?{urlencode({"q": q, "page": page + 1})}">Next</a>'

        self.send_response(200)
        self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.end_headers()
        self.wfile.write(b.encode())


HTTPServer(('127.0.0.1', 8080), H).serve_forever()
