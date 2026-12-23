"""Local web form for lab 13. Calls the C++ CLI; does not implement ranking."""

import html
import os
import subprocess
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlencode, urlparse

ROOT = Path(__file__).resolve().parent.parent
INDEX = os.environ.get(
    "LAB13_INDEX",
    str(ROOT.parent / "lab11-compression" / "results" / "index-v2-gamma.bin"),
)
EXE = os.environ.get("LAB13_EXE", str(ROOT / "build" / "lab13-search.exe"))
PER_PAGE = 50


def run_search(query, offset, limit):
    command = [EXE, "--index", INDEX, "--limit", str(limit), "--offset", str(offset)]
    try:
        result = subprocess.run(
            command,
            input=query + "\n",
            text=True,
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            timeout=60,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        return None, str(exc)
    if result.returncode:
        return None, result.stderr or "search program failed"
    return result.stdout, ""


def parse_output(stdout):
    count = None
    rows = []
    error = ""
    for line in stdout.splitlines():
        parts = line.split("\t")
        if parts[0] == "COUNT" and len(parts) == 2:
            count = parts[1]
        elif parts[0] == "ERROR" and len(parts) >= 2:
            error = parts[1]
        elif parts[0] == "RANK" and len(parts) >= 12:
            rows.append(
                {
                    "rank": parts[1],
                    "score": parts[3],
                    "docid": parts[5],
                    "extid": parts[7],
                    "title": parts[9],
                    "url": parts[11],
                }
            )
    return count, rows, error


class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        query_string = parse_qs(urlparse(self.path).query)
        query = query_string.get("q", [""])[0]
        page = max(0, int(query_string.get("page", ["0"])[0] or "0"))
        offset = page * PER_PAGE

        count = None
        rows = []
        error = ""
        if query.strip():
            stdout, failure = run_search(query, offset, PER_PAGE + 1)
            if failure:
                error = failure
            else:
                count, rows, error = parse_output(stdout)

        has_next = len(rows) > PER_PAGE
        rows = rows[:PER_PAGE]

        body = [
            '<!doctype html><meta charset="utf-8">',
            "<title>ЛР 13 — TF-IDF</title>",
            "<h1>Ранжированный поиск TF-IDF</h1>",
            '<form><input name="q" size="70" value="',
            html.escape(query),
            '"><button>Найти</button></form>',
        ]
        if error:
            body.append("<p><b>Ошибка:</b> " + html.escape(error) + "</p>")
        elif query.strip():
            body.append(
                "<p>Кандидатов: "
                + html.escape(count or "0")
                + "</p>"
            )
            if not rows:
                body.append("<p>Ничего не найдено.</p>")
            for row in rows:
                body.append(
                    '<p><b>'
                    + html.escape(row["rank"])
                    + '.</b> <a href="'
                    + html.escape(row["url"])
                    + '">'
                    + html.escape(row["title"])
                    + "</a> <small>score "
                    + html.escape(row["score"])
                    + ", docID "
                    + html.escape(row["docid"])
                    + "</small></p>"
                )

        if page > 0:
            body.append(
                '<a href="/?'
                + urlencode({"q": query, "page": page - 1})
                + '">Назад</a> '
            )
        if has_next:
            body.append(
                '<a href="/?'
                + urlencode({"q": query, "page": page + 1})
                + '">Далее</a>'
            )

        payload = "".join(body).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)


if __name__ == "__main__":
    HTTPServer(("127.0.0.1", 8080), Handler).serve_forever()
