"""HTTP через системный curl с проверкой TLS и ручной обработкой редиректов."""

import re
import subprocess
import tempfile
import threading
import time
from pathlib import Path
from urllib.parse import urlsplit


class FetchError(Exception):
    def __init__(self, message, permanent=False):
        super().__init__(message)

        self.permanent = permanent


class Transport:
    def __init__(self, logic, root):
        self.logic = logic

        self.tmp = root / "tmp" / "http"

        self.tmp.mkdir(parents=True, exist_ok=True)

        self.last = {}

        self.locks = {}

        self.locks_lock = threading.Lock()

    def origin_lock(self, origin):
        with self.locks_lock:
            return self.locks.setdefault(origin, threading.Lock())

    def get(self, url, headers=None, extra_delay=0, source_delay=None):
        origin = urlsplit(url).netloc

        configured_delay = self.logic["delay"] if source_delay is None else source_delay

        delay = max(configured_delay, extra_delay)

        # Интервал считается между стартами запросов к одному хосту.
        # Сам запрос выполняется уже без блокировки, поэтому ответы могут идти параллельно.
        with self.origin_lock(origin):
            wait = self.last.get(origin, 0) + delay - time.monotonic()

            time.sleep(max(0, wait))

            self.last[origin] = time.monotonic()

        with tempfile.TemporaryDirectory(dir=self.tmp) as folder:
            body, head = Path(folder) / "body", Path(folder) / "headers"

            command = [
                "curl.exe",
                "--silent",
                "--show-error",
                "--compressed",
                "--max-time",
                str(self.logic["timeout"]),
                "--max-filesize",
                str(self.logic["max_bytes"]),
                "--user-agent",
                self.logic["user_agent"],
                "--dump-header",
                str(head),
                "--output",
                str(body),
                "--write-out",
                "%{http_code}",
                "--proto",
                "=http,https",
                "--noproxy",
                "localhost,127.0.0.1",
            ]

            if self.logic.get("ssl_revoke_best_effort", False):
                # Schannel: терпимость только к недоступному серверу списка отзывов.
                # Проверка цепочки сертификата и имени хоста остаётся включённой.
                command += ["--ssl-revoke-best-effort"]

            for key, value in (headers or {}).items():
                if "\r" in str(value) or "\n" in str(value):
                    raise FetchError("Некорректный HTTP-заголовок", True)

                command += ["--header", f"{key}: {value}"]

            command += [url]

            try:
                result = subprocess.run(
                    command, capture_output=True, timeout=self.logic["timeout"] + 5
                )
            except subprocess.TimeoutExpired as exc:
                raise FetchError("Тайм-аут curl") from exc

            if result.returncode:
                raise FetchError(
                    result.stderr.decode("utf-8", "replace")[:300],
                    result.returncode == 63,
                )

            status = int(result.stdout.decode("ascii"))

            raw = body.read_bytes() if body.exists() else b""

            if len(raw) > self.logic["max_bytes"]:
                raise FetchError("Превышен предел размера ответа", True)

            # Возможны ответы proxy CONNECT и 100 Continue; нужны последние заголовки.
            blocks = re.split(rb"\r?\n\r?\n", head.read_bytes())

            valid = [b for b in blocks if b.startswith(b"HTTP/")]

            response_headers = {}

            for line in valid[-1].splitlines()[1:] if valid else []:
                if b":" in line:
                    key, value = line.split(b":", 1)

                    response_headers[key.decode("ascii").lower()] = value.decode(
                        "latin1"
                    ).strip()

            return status, response_headers, raw


def decode_html(raw, headers):
    content_type = headers.get("content-type", "")

    charset = re.search(r"charset\s*=\s*[\"']?([\w-]+)", content_type, re.I)

    if not charset:
        charset = re.search(
            r"charset\s*=\s*[\"']?([\w-]+)", raw[:4096].decode("ascii", "ignore"), re.I
        )

    encoding = charset.group(1) if charset else "utf-8"

    try:
        return raw.decode(encoding)
    except (UnicodeDecodeError, LookupError):
        from bs4 import UnicodeDammit

        text = UnicodeDammit(raw, is_html=True).unicode_markup

        if text is None:
            raise FetchError("Не удалось определить кодировку", True)

        return text


class Robots:
    """Основные правила REP: группы, Allow/Disallow, * и $, longest match."""

    def __init__(self, text, agent):
        groups, agents, rules, delay = [], [], [], 0

        seen_rules = False

        for line in text.splitlines() + ["User-agent: __end__"]:
            line = line.split("#", 1)[0].strip()

            if ":" not in line:
                continue

            key, value = (p.strip() for p in line.split(":", 1))

            key = key.lower()

            if key == "user-agent":
                if seen_rules:
                    groups.append((agents, rules, delay))

                    agents, rules, delay, seen_rules = [], [], 0, False

                agents.append(value.lower())
            elif agents and key in ("allow", "disallow", "crawl-delay"):
                seen_rules = True

                if key == "crawl-delay":
                    try:
                        delay = max(delay, float(value))
                    except ValueError:
                        pass
                elif value:
                    rules.append((value, key == "allow"))

        name = agent.lower().split("/", 1)[0]

        matches = [
            (
                max((len(a) if a != "*" else 0) for a in aa if a == "*" or a in name),
                rr,
                dd,
            )
            for aa, rr, dd in groups
            if any(a == "*" or a in name for a in aa)
        ]

        best = max((x[0] for x in matches), default=-1)

        self.rules = [r for n, rr, dd in matches if n == best for r in rr]

        self.delay = max((dd for n, rr, dd in matches if n == best), default=0)

    def allowed(self, url):
        u = urlsplit(url)

        path = u.path or "/"

        if u.query:
            path += "?" + u.query

        matches = []

        for rule, allow in self.rules:
            end = rule.endswith("$")

            value = rule[:-1] if end else rule

            pattern = "^" + re.escape(value).replace(r"\*", ".*") + ("$" if end else "")

            if re.search(pattern, path):
                matches.append((len(value.replace("*", "")), allow))

        return max(matches, default=(0, True))[1]
