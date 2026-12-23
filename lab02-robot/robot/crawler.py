"""Многопоточный поисковый робот. Запуск: python -m robot.crawler configs/pilot.yaml."""

import argparse
from collections import Counter
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from contextlib import contextmanager
import hashlib
import json
import math
import os
from pathlib import Path
import re
import sys
import threading
import time
from urllib.parse import urljoin, urlsplit, urlunsplit
import xml.etree.ElementTree as ET

from bson import BSON
from bs4 import BeautifulSoup
from pymongo import MongoClient, ReturnDocument
from pymongo.errors import PyMongoError
from pymongo.write_concern import WriteConcern
import yaml

from robot.articles import EXTRACTION_REVISION, extract
from robot.sources import document_rules_hash, validate_source
from robot.topic import in_topic
from robot.transport import Transport, Robots, FetchError, decode_html

from robot.paths import ROOT


def normalize(url, base=None, rewrites=None):
    u = urlsplit(urljoin(base or "", url.strip()))

    if u.scheme not in ("http", "https") or not u.hostname or u.username or u.password:
        raise ValueError("Недопустимый URL")

    host = u.hostname.lower().encode("idna").decode("ascii")

    if ":" in host:
        host = f"[{host}]"

    if u.port and (u.scheme, u.port) not in (("http", 80), ("https", 443)):
        host += f":{u.port}"

    normalized = urlunsplit((u.scheme.lower(), host, u.path or "/", u.query, ""))

    for rule in rewrites or []:
        normalized = re.sub(rule["pattern"], rule["replacement"], normalized)

    # После замен вновь проверить схему, хост и отсутствие учётных данных.
    return normalize(normalized) if rewrites else normalized


def load_config(path):
    with open(path, encoding="utf-8") as f:
        cfg = yaml.safe_load(f)

    if (
        not isinstance(cfg, dict)
        or not isinstance(cfg.get("db"), dict)
        or not isinstance(cfg.get("logic"), dict)
    ):
        raise ValueError("Конфиг должен содержать секции db и logic")

    db, logic = cfg["db"], cfg["logic"]

    if not db.get("uri") or not re.fullmatch(r"[A-Za-z0-9_-]+", db.get("name", "")):
        raise ValueError("Нужны db.uri и корректное db.name")

    defaults = {
        "delay": 1.0,
        "threads": 1,
        "timeout": 30,
        "max_bytes": 8_000_000,
        "max_attempts": 3,
        "retry_delay": 5,
        "recheck_seconds": 86400,
        "min_words": 1000,
        "max_articles_per_source": 100,
        "max_discovery_per_source": 12,
        "max_queue_per_source": 5000,
        "max_depth": 3,
        "max_tasks": 1500,
        "target_documents_per_source": 0,
        "target_accepted_total": 0,
        "user_agent": "MAI-IR-Lab2/1.0",
        "log": "logs/crawl.jsonl",
        "summary": "results/run.json",
    }

    for key, value in defaults.items():
        logic.setdefault(key, value)

    for key in ("delay", "retry_delay"):
        if (
            not isinstance(logic[key], (int, float))
            or isinstance(logic[key], bool)
            or not math.isfinite(logic[key])
            or logic[key] < 0
        ):
            raise ValueError(f"logic.{key} должен быть неотрицательным числом")

    for key in (
        "threads",
        "timeout",
        "max_bytes",
        "max_attempts",
        "recheck_seconds",
        "min_words",
        "max_discovery_per_source",
        "max_queue_per_source",
        "max_depth",
        "max_tasks",
    ):
        if (
            not isinstance(logic[key], int)
            or isinstance(logic[key], bool)
            or logic[key] <= 0
        ):
            raise ValueError(f"logic.{key} должен быть положительным целым числом")

    if logic["max_bytes"] > 8_000_000:
        raise ValueError("max_bytes не больше 8000000: запас для лимита BSON")

    max_articles = logic["max_articles_per_source"]

    if (
        not isinstance(max_articles, int)
        or isinstance(max_articles, bool)
        or max_articles < 0
    ):
        raise ValueError("max_articles_per_source должен быть целым числом >= 0")

    if (
        not isinstance(logic["target_documents_per_source"], int)
        or logic["target_documents_per_source"] < 0
    ):
        raise ValueError("target_documents_per_source должен быть целым числом >= 0")

    target = logic["target_accepted_total"]

    if not isinstance(target, int) or isinstance(target, bool) or target < 0:
        raise ValueError("target_accepted_total должен быть целым числом >= 0")

    if not isinstance(cfg.get("sources"), list) or not cfg["sources"]:
        raise ValueError("Нужен непустой список sources")

    names = set()

    for source in cfg["sources"]:
        validate_source(source)

        if source["name"] in names:
            raise ValueError("Повторное имя источника")

        names.add(source["name"])

        if not isinstance(source.get("seeds"), list) or not source["seeds"]:
            raise ValueError("Каждому источнику нужны hosts и seeds")

        for seed in source["seeds"]:
            if not isinstance(seed, dict):
                raise ValueError("Начальный URL должен содержать url и kind")

            if not isinstance(seed.get("url"), str):
                raise ValueError("Начальный URL должен быть строкой")

            normalize(seed["url"])

            if seed.get("kind") not in ("article", "catalog", "sitemap"):
                raise ValueError("Неверный вид начального URL")

    for key in ("log", "summary"):
        p = (ROOT / logic[key]).resolve()

        if not p.is_relative_to(ROOT):
            raise ValueError("Выходные пути должны быть внутри папки лабораторной")

    return cfg


@contextmanager
def single_process():
    """Один робот из этой папки: исключаем сброс чужого активного задания."""

    path = ROOT / "robot" / "crawler.lock"

    path.parent.mkdir(parents=True, exist_ok=True)

    with path.open("a+b") as f:
        if path.stat().st_size == 0:
            f.write(b"0")

            f.flush()

        f.seek(0)

        if os.name == "nt":
            import msvcrt

            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl

            fcntl.flock(f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)

        try:
            yield
        finally:
            f.seek(0)

            if os.name == "nt":
                msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(f.fileno(), fcntl.LOCK_UN)


class Crawler:
    def __init__(self, cfg):
        self.cfg, self.logic = cfg, cfg["logic"]

        self.sources = {s["name"]: s for s in cfg["sources"] if s["enabled"]}

        self.client = MongoClient(cfg["db"]["uri"], serverSelectionTimeoutMS=5000)

        self.client.admin.command("ping")

        self.db = self.client.get_database(
            cfg["db"]["name"], write_concern=WriteConcern(w=1, j=True)
        )

        self.queue, self.docs = self.db.queue, self.db.documents

        self.queue.create_index("url", unique=True)

        self.queue.create_index([("status", 1), ("next_at", 1), ("priority", 1)])

        self.queue.create_index(
            [("status", 1), ("priority", 1), ("next_at", 1), ("_id", 1)],
            name="ready_by_priority",
        )

        # Покрывающие индексы для scripts/status: без них агрегация читает
        # полные документы с html/raw_body и сканирует очередь целиком.
        self.queue.create_index(
            [("source", 1), ("kind", 1), ("status", 1)],
            name="source_kind_status",
        )

        self.queue.create_index([("source", 1), ("status", 1)], name="source_status")

        self.docs.create_index("url", unique=True)

        self.docs.create_index("sha256_text")

        self.docs.create_index("status")

        self.docs.create_index([("source", 1), ("url", 1)], name="source_urls")

        self.docs.create_index([("source", 1), ("status", 1)], name="source_status")

        # Кеш нужен только для назначения приоритета; индекс покрывает чтение URL.
        self.saved_urls = {
            row["url"]
            for row in self.docs.find(
                {"source": {"$in": list(self.sources)}}, {"url": 1, "_id": 0}
            )
        }

        self.http = Transport(self.logic, ROOT)

        self.robots = {}

        self.state_lock = threading.Lock()

        self.log_lock = threading.Lock()

        self.robots_lock = threading.Lock()

        self.queue_lock = threading.Lock()

        self.saved_lock = threading.Lock()

        self.docs_lock = threading.Lock()

        self.counts = Counter()

        self.article_counts, self.discovery_counts = Counter(), Counter()

        self.started = time.time()

        self.stop_reason = "not_started"

        self.queue_sizes = {
            name: self.queue.count_documents({"source": name}) for name in self.sources
        }

        self.log_path = ROOT / self.logic["log"]

        self.log_path.parent.mkdir(parents=True, exist_ok=True)

    def _lock(self, name):
        lock = getattr(self, name, None)

        if lock is None:
            lock = threading.Lock()

            setattr(self, name, lock)

        return lock

    def event(self, event, **fields):
        row = {"time": int(time.time()), "event": event, **fields}

        line = json.dumps(row, ensure_ascii=False)

        with self._lock("log_lock"):
            with self.log_path.open("a", encoding="utf-8") as f:
                f.write(line + "\n")

            print(line, flush=True)

        with self._lock("state_lock"):
            self.counts[event] += 1

    def classify(self, source, url):
        if urlsplit(url).netloc.lower() not in source["hosts"]:
            return None

        path = urlsplit(url).path

        if any(re.search(p, path) for p in source.get("exclude_patterns", [])):
            return None

        target = path + ("?" + urlsplit(url).query if urlsplit(url).query else "")

        if any(re.search(p, target) for p in source.get("article_patterns", [])):
            return "article"

        if any(re.search(p, target) for p in source.get("discovery_patterns", [])):
            return "sitemap" if path.endswith((".xml", ".xml.gz")) else "catalog"

        return None

    def enqueue(self, source, url, kind=None, depth=0):
        try:
            url = normalize(url, rewrites=source.get("url_rewrites"))

            classified = self.classify(source, url)

            max_depth = source.get("max_depth", self.logic["max_depth"])

            if not classified or (kind and kind != classified) or depth > max_depth:
                return

            with self._lock("queue_lock"):
                if (
                    self.queue_sizes[source["name"]]
                    >= self.logic["max_queue_per_source"]
                ):
                    return

                result = self.queue.update_one(
                    {"url": url},
                    {
                        "$setOnInsert": {
                            "url": url,
                            "source": source["name"],
                            "kind": classified,
                            "depth": depth,
                            "status": "pending",
                            "next_at": 0,
                            "attempts": 0,
                            "priority": self.task_priority(classified, url),
                        }
                    },
                    upsert=True,
                )

                if result.upserted_id is not None:
                    self.queue_sizes[source["name"]] += 1
        except ValueError:
            return

    def rules(self, url, source=None):
        u = urlsplit(url)

        origin = f"{u.scheme}://{u.netloc}"

        with self._lock("robots_lock"):
            if origin not in self.robots:
                source_delay = source.get("delay") if source is not None else None

                code, headers, raw = self.http.get(
                    origin + "/robots.txt", source_delay=source_delay
                )

                if code in (404, 410):
                    text = ""
                elif code == 200:
                    text = raw.decode("utf-8", "replace")
                elif code in (401, 403):
                    text = "User-agent: *\nDisallow: /"
                else:
                    raise FetchError(f"robots.txt недоступен: HTTP {code}")

                folder = ROOT / "results" / "robots"

                folder.mkdir(parents=True, exist_ok=True)

                (
                    folder / (hashlib.sha256(origin.encode()).hexdigest()[:16] + ".txt")
                ).write_text(text, encoding="utf-8")

                self.robots[origin] = Robots(text, self.logic["user_agent"])

                self.event("robots", origin=origin, status=code)

            return self.robots[origin]

    def fetch(self, task, conditional):
        url, source = task["url"], self.sources[task["source"]]

        headers = dict(conditional)

        for _ in range(6):
            if self.classify(source, url) != task["kind"]:
                raise FetchError("Перенаправление за пределы допустимых страниц", True)

            rules = self.rules(url, source)

            if not rules.allowed(url):
                raise FetchError("Запрещено robots.txt", True)

            code, response, raw = self.http.get(
                url, headers, rules.delay, source_delay=source.get("delay")
            )

            with self._lock("state_lock"):
                self.counts["page_requests"] += 1

            if code in (301, 302, 303, 307, 308):
                if not response.get("location"):
                    raise FetchError("Перенаправление без Location", True)

                next_url = normalize(
                    response["location"], url, source.get("url_rewrites")
                )

                if next_url != url:
                    headers = {}  # Валидаторы относятся к прежнему адресу.

                url = next_url

                continue

            if code not in (200, 304):
                raise FetchError(
                    f"HTTP {code}", 400 <= code < 500 and code not in (408, 429)
                )

            return url, code, response, raw

        raise FetchError("Слишком много перенаправлений", True)

    def discover(self, task, final_url, html):
        source = self.sources[task["source"]]

        if task["kind"] == "sitemap":
            try:
                tree = ET.fromstring(html)
            except ET.ParseError as exc:
                raise FetchError("Некорректная карта сайта", True) from exc

            links = [
                e.text for e in tree.iter() if e.tag.split("}")[-1] == "loc" and e.text
            ]
        else:
            soup = BeautifulSoup(html, "html.parser")

            links = [a["href"] for a in soup.select("a[href]")]

        for link in links:
            try:
                self.enqueue(
                    source, normalize(link, final_url), depth=task["depth"] + 1
                )
            except ValueError:
                continue

    def process(self, task):
        source = self.sources[task["source"]]

        rules_hash = document_rules_hash(source, self.logic["min_words"])

        old = (
            self.docs.find_one({"url": task["url"]})
            if task["kind"] == "article"
            else None
        )

        conditional = {}

        for field, header in (
            ("etag", "If-None-Match"),
            ("last_modified", "If-Modified-Since"),
        ):
            if old and old.get("source_rules_sha256") == rules_hash and old.get(field):
                conditional[header] = old[field]

        final_url, code, headers, raw = self.fetch(task, conditional)

        now = int(time.time())

        if code == 304:
            if not old:
                raise FetchError("304 без сохранённого документа", True)

            self.docs.update_one(
                {"url": task["url"]}, {"$set": {"last_checked_at": now}}
            )

            self.event("not_modified_304", source=task["source"], url=task["url"])
        else:
            content_type = headers.get("content-type", "").lower()

            if (
                task["kind"] == "article"
                and content_type
                and not any(
                    t in content_type for t in ("text/html", "application/xhtml+xml")
                )
            ):
                raise FetchError("Ответ не является HTML", True)

            html = decode_html(raw, headers)

            if task["kind"] != "article":
                self.discover(task, final_url, html)

                self.event("discovered", source=task["source"], url=task["url"])
            else:
                try:
                    article = extract(source, html)
                except ValueError as exc:
                    raise FetchError(str(exc), True) from exc

                digest = hashlib.sha256(raw).hexdigest()

                text_hash = hashlib.sha256(article["text"].encode("utf-8")).hexdigest()

                update = {
                    "last_checked_at": now,
                    "etag": headers.get("etag"),
                    "last_modified": headers.get("last-modified"),
                }

                if (
                    old
                    and old["sha256_html"] == digest
                    and old.get("source_rules_sha256") == rules_hash
                ):
                    self.docs.update_one({"url": task["url"]}, {"$set": update})

                    self.event(
                        "not_modified_hash", source=task["source"], url=task["url"]
                    )
                else:
                    with self._lock("docs_lock"):
                        duplicate = self.docs.find_one(
                            {"sha256_text": text_hash, "url": {"$ne": task["url"]}},
                            {"url": 1},
                        )

                        status = (
                            "off_topic"
                            if not in_topic(article["title"], task["url"], source)
                            else (
                                "duplicate"
                                if duplicate
                                else (
                                    "accepted"
                                    if article["words"] >= self.logic["min_words"]
                                    else "short"
                                )
                            )
                        )

                        doc = {
                            "url": task["url"],
                            "final_url": final_url,
                            "source": task["source"],
                            "html": html,
                            "raw_body": raw,
                            "fetched_at": (
                                old["fetched_at"]
                                if old and old["sha256_html"] == digest
                                else now
                            ),
                            "sha256_html": digest,
                            "sha256_text": text_hash,
                            "raw_bytes": len(raw),
                            "text_bytes": len(article["text"].encode("utf-8")),
                            "encoding_content_type": headers.get("content-type"),
                            "status": status,
                            "min_words": self.logic["min_words"],
                            "extraction_revision": EXTRACTION_REVISION,
                            "source_rules_sha256": rules_hash,
                            "duplicate_of": duplicate["url"] if duplicate else None,
                            **article,
                            **update,
                        }

                        # raw_body сохраняет исходные байты; html — декодированную строку для разбора.
                        if len(BSON.encode(doc)) >= 16 * 1024 * 1024:
                            raise FetchError(
                                "Документ превышает предел BSON; сохранённая версия не изменена",
                                True,
                            )

                        self.docs.replace_one({"url": task["url"]}, doc, upsert=True)

                    self.event(
                        "updated" if old else "saved",
                        source=task["source"],
                        url=task["url"],
                        status=status,
                        words=article["words"],
                        raw_bytes=len(raw),
                        text_changed=bool(old and old["sha256_text"] != text_hash),
                    )

        if task["kind"] == "article":
            with self._lock("saved_lock"):
                self.saved_urls.add(task["url"])

        # Запись документа подтверждена до завершения задания. Повтор после сбоя безопасен.
        self.queue.update_one(
            {"_id": task["_id"]},
            {
                "$set": {
                    "status": "done",
                    "attempts": 0,
                    "last_error": None,
                    "next_at": now + self.logic["recheck_seconds"],
                    "priority": self.task_priority(task["kind"], task["url"]),
                }
            },
        )

    def task_priority(self, kind, url):
        """0 — новая статья, 1 — каталог/карта, 2 — сохранённая статья."""

        if kind == "article":
            with self._lock("saved_lock"):
                return 2 if url in self.saved_urls else 0

        return 1

    def select_task(self, clauses):
        """Одним запросом взять готовое задание с минимальным priority."""

        return self.queue.find_one_and_update(
            {
                "status": {"$in": ["pending", "retry", "done"]},
                "next_at": {"$lte": time.time()},
                "$or": clauses,
            },
            {"$set": {"status": "running"}},
            sort=[("priority", 1), ("next_at", 1), ("_id", 1)],
            return_document=ReturnDocument.AFTER,
        )

    def task_clauses(self):
        clauses = []

        max_articles = self.logic["max_articles_per_source"]

        with self._lock("state_lock"):
            article_counts = dict(self.article_counts)
            discovery_counts = dict(self.discovery_counts)

        for name in self.sources:
            target = self.logic["target_documents_per_source"]

            stored = self.docs.count_documents({"source": name}) if target else 0

            if not max_articles or article_counts.get(name, 0) < max_articles:
                clause = {"source": name, "kind": "article"}

                if target and stored >= target:
                    # После достижения общего объёма допускаем только проверку сохранённых страниц.
                    clause["url"] = {
                        "$in": [
                            d["url"]
                            for d in self.docs.find({"source": name}, {"url": 1})
                        ]
                    }

                clauses.append(clause)

            enough_links = (
                target
                and (
                    stored
                    + self.queue.count_documents(
                        {
                            "source": name,
                            "kind": "article",
                            "status": {"$in": ["pending", "retry", "running"]},
                        }
                    )
                )
                >= target
            )

            if (
                not enough_links
                and discovery_counts.get(name, 0)
                < self.logic["max_discovery_per_source"]
            ):
                clauses.append(
                    {"source": name, "kind": {"$in": ["catalog", "sitemap"]}}
                )

        return clauses

    def fail_task(self, task, exc):
        attempts = task["attempts"] + 1

        status = (
            "failed"
            if exc.permanent or attempts >= self.logic["max_attempts"]
            else "retry"
        )

        self.queue.update_one(
            {"_id": task["_id"]},
            {
                "$set": {
                    "status": status,
                    "attempts": attempts,
                    "last_error": str(exc),
                    "next_at": time.time() + self.logic["retry_delay"] * attempts,
                }
            },
        )

        self.event(
            status,
            source=task["source"],
            url=task["url"],
            error=str(exc),
            attempts=attempts,
        )

    def process_task(self, task):
        try:
            self.process(task)
        except FetchError as exc:
            self.fail_task(task, exc)

    def run(self):
        recovered = self.queue.update_many(
            {"status": "running", "source": {"$in": list(self.sources)}},
            {"$set": {"status": "pending", "next_at": 0}},
        ).modified_count

        if recovered:
            self.event("recovered", count=recovered)

        for source in self.sources.values():
            for seed in source["seeds"]:
                self.enqueue(source, seed["url"], seed["kind"])

        processed = 0

        target_accepted = self.logic["target_accepted_total"]
        max_tasks = self.logic["max_tasks"]

        self.stop_reason = "max_tasks"

        executor = ThreadPoolExecutor(
            max_workers=self.logic["threads"], thread_name_prefix="crawler"
        )

        futures = set()

        try:
            while True:
                # Счётчик берём из базы: учитываем прежние запуски и сохранение перед сбоем.
                if (
                    target_accepted
                    and self.docs.count_documents({"status": "accepted"})
                    >= target_accepted
                ):
                    self.stop_reason = "target_reached"

                    break

                if processed >= max_tasks:
                    self.stop_reason = "max_tasks"

                    break

                while len(futures) < self.logic["threads"] and processed < max_tasks:
                    clauses = self.task_clauses()

                    if not clauses:
                        break

                    task = self.select_task(clauses)

                    if not task:
                        break

                    processed += 1

                    with self._lock("state_lock"):
                        (
                            self.article_counts
                            if task["kind"] == "article"
                            else self.discovery_counts
                        )[task["source"]] += 1

                    futures.add(executor.submit(self.process_task, task))

                if not futures:
                    clauses = self.task_clauses()

                    if not clauses:
                        self.stop_reason = "source_run_limits"

                        break

                    # Ждать близкий повтор только при отсутствии любых готовых заданий.
                    retry = self.queue.find_one(
                        {"status": "retry", "$or": clauses}, sort=[("next_at", 1)]
                    )

                    if (
                        retry
                        and retry["next_at"] - time.time()
                        <= self.logic["retry_delay"] * self.logic["max_attempts"]
                    ):
                        time.sleep(min(1.0, max(0.05, retry["next_at"] - time.time())))

                        continue

                    self.stop_reason = "no_ready_tasks"

                    break

                done, futures = wait(futures, return_when=FIRST_COMPLETED)

                try:
                    for future in done:
                        future.result()
                except Exception as exc:
                    self.stop_reason = "worker_error"

                    self.event("worker_error", error=str(exc))

                    raise
        finally:
            executor.shutdown(wait=True)

        accepted = self.docs.count_documents({"status": "accepted"})

        # Цель могла быть достигнута ровно последним заданием разрешённого запуска.
        if target_accepted and accepted >= target_accepted:
            self.stop_reason = "target_reached"

            self.event(
                "target_reached", target=target_accepted, accepted_total=accepted
            )

        self.event(
            "finished",
            processed_tasks=processed,
            stop_reason=self.stop_reason,
            accepted_total=accepted,
        )

    def summary(self, interrupted=False):
        data = {
            "started_at": int(self.started),
            "finished_at": int(time.time()),
            "elapsed_seconds": round(time.time() - self.started, 3),
            "interrupted": interrupted,
            "threads": self.logic["threads"],
            "events": dict(self.counts),
            "article_attempts": dict(self.article_counts),
            "db": self.cfg["db"]["name"],
            "sources": {},
            "stop_reason": "interrupted" if interrupted else self.stop_reason,
            "target_accepted_total": self.logic["target_accepted_total"],
            "accepted_total": self.docs.count_documents({"status": "accepted"}),
        }

        data["target_reached"] = bool(
            data["target_accepted_total"]
            and data["accepted_total"] >= data["target_accepted_total"]
        )

        for name in self.sources:
            docs = list(
                self.docs.find(
                    {"source": name},
                    {"status": 1, "words": 1, "raw_bytes": 1, "text_bytes": 1},
                )
            )

            data["sources"][name] = {
                "documents": len(docs),
                "statuses": dict(Counter(d["status"] for d in docs)),
                "raw_bytes": sum(d["raw_bytes"] for d in docs),
                "text_bytes": sum(d["text_bytes"] for d in docs),
                "words": sum(d["words"] for d in docs),
                "queue": dict(
                    Counter(
                        d["status"]
                        for d in self.queue.find({"source": name}, {"status": 1})
                    )
                ),
            }

        stats = self.db.command("dbStats")

        data["storage"] = {
            k: stats[k] for k in ("dataSize", "storageSize", "indexSize")
        }

        path = ROOT / self.logic["summary"]

        path.parent.mkdir(parents=True, exist_ok=True)

        path.write_text(
            json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8"
        )


def main():
    parser = argparse.ArgumentParser(description="Поисковый робот ЛР № 2")

    parser.add_argument("config", help="Путь к YAML-конфигу")

    args = parser.parse_args()

    robot = None

    try:
        cfg = load_config(args.config)

        with single_process():
            robot = Crawler(cfg)

            interrupted = False

            try:
                robot.run()
            except KeyboardInterrupt:
                interrupted = True

                robot.event("interrupted")
            finally:
                robot.summary(interrupted)

                robot.client.close()

        return 130 if interrupted else 0
    except (
        ValueError,
        OSError,
        KeyError,
        TypeError,
        yaml.YAMLError,
        PyMongoError,
    ) as exc:
        print(f"Ошибка: {exc}", file=sys.stderr)

        if robot:
            robot.client.close()

        return 1


if __name__ == "__main__":
    sys.exit(main())
