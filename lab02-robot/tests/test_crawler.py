"""Проверки основного CLI с настоящей MongoDB и управляемым HTTP-сервером."""

from collections import Counter
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import subprocess
import sys
import threading
import time
import unittest
import uuid

from pymongo import MongoClient
import yaml

from robot.paths import ROOT
from robot.crawler import normalize
from robot.transport import Robots

state = {"version": 1, "hits": Counter(), "times": [], "paths": [], "error": False}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        state["hits"][self.path] += 1

        state["times"].append(time.monotonic())

        state["paths"].append(self.path)

        if self.path == "/robots.txt":
            return self.reply(
                200,
                b"User-agent: *\nDisallow: /blocked\nAllow: /blocked/open\n",
                "text/plain",
            )

        if self.path == "/catalog":
            html = '<a href="/a#one">A</a><a href="/a#two">A again</a><a href="/blocked">B</a><a href="https://example.org/a">outside</a>'

            return self.reply(200, html.encode())

        if self.path == "/map.xml":
            body = f'<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9"><url><loc>http://127.0.0.1:{self.server.server_port}/a</loc></url></urlset>'

            return self.reply(200, body.encode(), "application/xml")

        if self.path == "/catalog-order":
            html = (
                '<a href="/order-map.xml">Карта</a><a href="/batch/good/2">Статья</a>'
            )

            return self.reply(200, html.encode("utf-8"))

        if self.path == "/order-map.xml":
            body = f"<urlset><url><loc>http://127.0.0.1:{self.server.server_port}/batch/good/3</loc></url></urlset>"

            return self.reply(200, body.encode(), "application/xml")

        if self.path == "/missing":
            return self.reply(404, b"missing")

        if self.path == "/redirect":
            self.send_response(302)

            self.send_header("Location", "https://example.org/a")

            self.end_headers()

            return

        if self.path == "/rewrite-redirect":
            self.send_response(302)

            self.send_header("Location", "/pages/a/1")

            self.end_headers()

            return

        if self.path == "/temporary" and state["hits"][self.path] < 3:
            return self.reply(503, b"temporary")

        if self.path == "/binary":
            return self.reply(200, b"not html", "application/pdf")

        if self.path == "/slow":
            time.sleep(1.5)

        if state["error"]:
            return self.reply(500, b"error")

        if self.path == "/batch/custom-layout":
            html = (
                '<h1>Заголовок вне статьи</h1><h2 class="headline">Обзор компьютера</h2>'
                '<time datetime="2026-10-08">8 октября</time>'
                '<div class="custom-body"><p>Компьютер процессор память результаты.</p>'
                '<div class="advert"><p>Реклама магазина купить сейчас.</p></div>'
                "<h3>Содержание</h3><ul><li>Служебное меню статьи</li></ul>"
                "<p>Проверка скорости работы системы.</p></div>"
            )

            return self.reply(200, html.encode("utf-8"))

        if self.path.startswith("/batch/"):
            title = "Обзор компьютера"

            if self.path == "/batch/short":
                text = "Коротко."
            else:
                text = f"Обзор компьютера процессора памяти результаты испытаний {self.path}."

            if self.path == "/batch/off-topic":
                title = "Обзор пылесоса"

            html = (
                f"<h1>{title}</h1><article><p>{text}</p></article>"
                f'<div id="publication-test"><p>{text}</p></div>'
            )

            return self.reply(200, html.encode("utf-8"))

        etag = f'"v{state["version"]}"'

        if self.path == "/a" and self.headers.get("If-None-Match") == etag:
            return self.reply(304, b"", etag=etag)

        html = f'<html><h1>Тестовая статья</h1><nav>лишнее</nav><article><p>Компьютер процессор память версия {state["version"]}.</p><script>лишнее</script></article></html>'

        return self.reply(
            200, html.encode("utf-8"), etag=etag if self.path == "/a" else None
        )

    def reply(self, code, body, content_type="text/html; charset=utf-8", etag=None):
        self.send_response(code)

        self.send_header("Content-Type", content_type)

        if etag:
            self.send_header("ETag", etag)

        self.send_header("Content-Length", str(len(body)))

        self.end_headers()

        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            pass


class Integration(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.client = MongoClient(
            "mongodb://127.0.0.1:27018", serverSelectionTimeoutMS=2000
        )

        cls.client.admin.command("ping")

        cls.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)

        threading.Thread(target=cls.server.serve_forever, daemon=True).start()

        cls.origin = f"http://127.0.0.1:{cls.server.server_port}"

        cls.folder = ROOT / "tmp" / "tests"

        cls.folder.mkdir(parents=True, exist_ok=True)

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()

        cls.server.server_close()

        cls.client.close()

    def setUp(self):
        state.update(version=1, hits=Counter(), times=[], paths=[], error=False)

        self.name = "lab2_test_" + uuid.uuid4().hex

        self.db = self.client[self.name]

        self.path = self.folder / (self.name + ".yaml")

    def tearDown(self):
        # Имя создано тестом; рабочую базу этот код не принимает.
        if not self.name.startswith("lab2_test_"):
            raise RuntimeError("Отказ удаления нетестовой базы")

        self.client.drop_database(self.name)

    def config(self, paths=("/a",), **options):
        logic = {
            "delay": 0.02,
            "retry_delay": 0,
            "timeout": 5,
            "min_words": 2,
            "recheck_seconds": 3600,
            "max_articles_per_source": 10,
            "target_accepted_total": 10,
            "summary": "tmp/tests/summary.json",
            "log": "tmp/tests/events.jsonl",
        }

        logic.update(options)

        cfg = {
            "db": {"uri": "mongodb://127.0.0.1:27018", "name": self.name},
            "logic": logic,
            "sources": [
                {
                    "name": "test",
                    "extraction": {"content_selector": "article"},
                    "topic": {"exclude_title_patterns": ["пылесос"]},
                    "hosts": [self.origin.split("//")[1]],
                    "article_patterns": [
                        r"^/(a|b|blocked|missing|temporary|binary|slow|redirect)$",
                        r"^/batch/[^?]+$",
                    ],
                    "discovery_patterns": [r"^/(catalog|map\.xml)$"],
                    "seeds": [
                        {
                            "url": self.origin + p,
                            "kind": (
                                "catalog"
                                if p == "/catalog"
                                else "sitemap" if p == "/map.xml" else "article"
                            ),
                        }
                        for p in paths
                    ],
                }
            ],
        }

        self.path.write_text(yaml.safe_dump(cfg, allow_unicode=True), encoding="utf-8")

        return cfg

    def source_rules(self, name):
        from robot.crawler import load_config

        cfg = load_config(ROOT / "configs/full.yaml")

        return next(source for source in cfg["sources"] if source["name"] == name)

    def run_cli(self):
        proc = subprocess.run(
            [sys.executable, "-X", "utf8", "-m", "robot.crawler", str(self.path)],
            cwd=ROOT,
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=40,
        )

        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

        return proc

    def due(self):
        self.db.queue.update_many({"status": "done"}, {"$set": {"next_at": 0}})

    def test_01_config_validation(self):
        self.path.write_text("db: {}\nlogic: {}", encoding="utf-8")

        p = subprocess.run(
            [sys.executable, "-X", "utf8", "-m", "robot.crawler", str(self.path)],
            cwd=ROOT,
            capture_output=True,
        )

        self.assertEqual(p.returncode, 1)

        p = subprocess.run(
            [sys.executable, "-m", "robot.crawler"], cwd=ROOT, capture_output=True
        )

        self.assertEqual(p.returncode, 2)

    def test_02_saved_fields_utf8_and_no_duplicates(self):
        self.config(("/a#part1", "/a#part2"))

        self.run_cli()

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({}), 1)

        row = self.db.documents.find_one()

        self.assertEqual(row["url"], self.origin + "/a")

        self.assertIsInstance(row["fetched_at"], int)

        self.assertIn("Компьютер", row["text"])

        self.assertNotIn("лишнее", row["text"])

        self.assertIn("<nav>", row["html"])

        self.assertIsInstance(row["raw_body"], bytes)

        self.assertEqual(state["hits"]["/a"], 1)

    def test_03_discovery_and_robots(self):
        self.config(("/catalog", "/map.xml"))

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({}), 1)

        self.assertEqual(state["hits"]["/blocked"], 0)

        self.assertEqual(
            self.db.queue.find_one({"url": self.origin + "/blocked"})["status"],
            "failed",
        )

        self.assertFalse(self.db.queue.find_one({"url": "https://example.org/a"}))

    def test_04_not_modified_304(self):
        self.config()

        self.run_cli()

        old = self.db.documents.find_one()

        self.due()

        p = self.run_cli()

        self.assertIn("not_modified_304", p.stdout)

        self.assertEqual(self.db.documents.find_one()["fetched_at"], old["fetched_at"])

    def test_05_changed_document(self):
        self.config()

        self.run_cli()

        old = self.db.documents.find_one()

        state["version"] = 2

        self.due()

        p = self.run_cli()

        row = self.db.documents.find_one()

        self.assertIn('"event": "updated"', p.stdout)

        self.assertNotEqual(old["sha256_html"], row["sha256_html"])

        self.assertIn("версия 2", row["text"])

        self.assertEqual(self.db.documents.count_documents({}), 1)

    def test_06_hash_without_validators(self):
        self.config(("/b",))

        self.run_cli()

        self.due()

        self.assertIn("not_modified_hash", self.run_cli().stdout)

    def test_07_retry_and_permanent_error(self):
        self.config(("/temporary", "/missing", "/binary", "/redirect"))

        self.run_cli()

        self.assertEqual(state["hits"]["/temporary"], 3)

        self.assertEqual(state["hits"]["/missing"], 1)

        self.assertEqual(self.db.documents.count_documents({}), 1)

        self.assertEqual(self.db.queue.count_documents({"status": "failed"}), 3)

    def test_08_error_does_not_overwrite_document(self):
        self.config()

        self.run_cli()

        old = self.db.documents.find_one()

        state["error"] = True

        self.due()

        self.run_cli()

        self.assertEqual(
            self.db.documents.find_one()["sha256_html"], old["sha256_html"]
        )

        self.assertEqual(state["hits"]["/a"], 4)

    def test_09_stop_before_save_and_resume(self):
        self.config(("/slow",))

        p = subprocess.Popen(
            [sys.executable, "-m", "robot.crawler", str(self.path)],
            cwd=ROOT,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )

        try:
            deadline = time.time() + 10

            while state["hits"]["/slow"] == 0 and time.time() < deadline:
                time.sleep(0.02)

            self.assertGreater(state["hits"]["/slow"], 0)
        finally:
            p.terminate()

            p.wait(timeout=10)

        self.assertEqual(self.db.documents.count_documents({}), 0)

        self.assertEqual(self.db.queue.find_one()["status"], "running")

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({}), 1)

        self.assertEqual(self.db.queue.find_one()["status"], "done")

    def test_10_crash_after_save_before_queue_commit(self):
        self.config()

        # Управляемый сбой ровно между подтверждённой записью документа и завершением очереди.
        driver = """import os,sys
from pymongo.synchronous.collection import Collection
original=Collection.update_one
def injected(self, query, update, *a, **kw):
    if self.name == 'queue' and update.get('$set',{}).get('status') == 'done':
        os._exit(77)
    return original(self,query,update,*a,**kw)
Collection.update_one=injected
from robot import crawler
sys.exit(crawler.main())
"""

        p = subprocess.run(
            [sys.executable, "-c", driver, str(self.path)],
            cwd=ROOT,
            capture_output=True,
            timeout=15,
        )

        self.assertEqual(p.returncode, 77, p.stderr)

        self.assertEqual(self.db.documents.count_documents({}), 1)

        self.assertEqual(self.db.queue.find_one()["status"], "running")

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({}), 1)

        self.assertEqual(self.db.queue.find_one()["status"], "done")

    def test_11_delay_and_short_documents(self):
        self.config(("/a", "/b"), delay=0.1, min_words=1000)

        self.run_cli()

        gaps = [b - a for a, b in zip(state["times"], state["times"][1:])]

        self.assertTrue(all(g > 0.085 for g in gaps), gaps)

        self.assertEqual(self.db.documents.count_documents({"status": "short"}), 1)

        self.assertEqual(self.db.documents.count_documents({"status": "duplicate"}), 1)

    def test_12_normalize_and_robots_rules(self):
        self.assertEqual(
            normalize("../page?a=1#part", "https://EXAMPLE.org/path/a"),
            "https://example.org/page?a=1",
        )

        rules = Robots(
            "User-agent: *\nDisallow: /private*\nAllow: /private/open$\nCrawl-delay: 2",
            "MAI-IR-Lab2/1.0",
        )

        self.assertFalse(rules.allowed("https://site/private/x"))

        self.assertTrue(rules.allowed("https://site/private/open"))

        self.assertFalse(rules.allowed("https://site/private/open/more"))

        self.assertEqual(rules.delay, 2)

    def test_13_total_target_and_timeout(self):
        self.config(("/a", "/b"), target_documents_per_source=1)

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({}), 1)

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({}), 1)

        # Отдельно демонстрируем предел времени и единственную разрешённую попытку.
        self.config(
            ("/slow",), target_documents_per_source=0, timeout=1, max_attempts=1
        )

        self.run_cli()

        self.assertEqual(
            self.db.queue.find_one({"url": self.origin + "/slow"})["status"], "failed"
        )

    def test_14_single_process_lock(self):
        from robot.crawler import single_process

        self.config()

        with single_process():
            p = subprocess.run(
                [sys.executable, "-m", "robot.crawler", str(self.path)],
                cwd=ROOT,
                capture_output=True,
                timeout=10,
            )

            self.assertEqual(p.returncode, 1)

        self.assertEqual(self.db.documents.count_documents({}), 0)

    def test_15_ichip_multiple_text_containers(self):
        from robot.articles import extract

        html = '<h1>Обзор</h1><div class="article-content__body" itemprop="articleBody"><div class="article-content__container"><p>Начало статьи</p></div><div class="article-content__container"><h2>Результаты</h2><p>Конец статьи</p></div><div class="article-content__tags"><p>Лишние теги</p></div></div>'

        row = extract(self.source_rules("ichip"), html)

        self.assertIn("Начало статьи", row["text"])

        self.assertIn("Конец статьи", row["text"])

        self.assertNotIn("Лишние теги", row["text"])

    def test_16_skip_discovery_when_frontier_sufficient(self):
        self.config(("/catalog", "/a"), target_documents_per_source=1)

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({}), 1)

        self.assertEqual(state["hits"]["/catalog"], 0)

    def test_17_topic_filter(self):
        from robot.topic import in_topic as check_topic

        source = self.source_rules("ixbt")

        def in_topic(title, url):
            return check_topic(title, url, source)

        self.assertFalse(
            in_topic("Обзор новых моделей устройств для уборки", "https://site/uborki")
        )

        self.assertFalse(
            in_topic("Тестирование робота-пылесоса", "https://site/review")
        )

        self.assertTrue(in_topic("Обзор видеокарты MSI GeForce", "https://site/video"))

        self.assertTrue(in_topic("Компьютер для чайников", "https://site/pc"))

        self.assertFalse(
            in_topic("Как выбрать кондиционер для дома", "https://site/advice")
        )

        self.assertFalse(in_topic("Проверяем кухонный миксер", "https://site/advice"))

        self.assertTrue(
            in_topic("Как установить водяное охлаждение процессора", "https://site/pc")
        )

    def test_18_accepted_target_validation(self):
        cfg = self.config()

        for value in (-1, True, "10", 1.5):
            with self.subTest(value=value):
                cfg["logic"]["target_accepted_total"] = value

                self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

                proc = subprocess.run(
                    [
                        sys.executable,
                        "-X",
                        "utf8",
                        "-m",
                        "robot.crawler",
                        str(self.path),
                    ],
                    cwd=ROOT,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    timeout=10,
                )

                self.assertEqual(proc.returncode, 1)

                self.assertIn("target_accepted_total", proc.stderr)

    def test_19_accepted_target_filter_resume_and_no_extra_requests(self):
        paths = (
            "/a",
            "/b",
            "/batch/short",
            "/batch/off-topic",
            "/batch/good/1",
            "/batch/good/2",
            "/batch/good/3",
        )

        cfg = self.config(paths, target_accepted_total=3, min_words=3, max_tasks=5)

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({"status": "accepted"}), 2)

        self.assertEqual(self.db.documents.count_documents({"status": "short"}), 1)

        self.assertEqual(self.db.documents.count_documents({"status": "off_topic"}), 1)

        self.assertEqual(self.db.documents.count_documents({"status": "duplicate"}), 1)

        cfg["logic"]["max_tasks"] = 20

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({"status": "accepted"}), 3)

        self.assertEqual(self.db.documents.count_documents({}), 6)

        self.assertEqual(state["hits"]["/batch/good/3"], 0)

        self.assertEqual(self.db.queue.count_documents({"status": "running"}), 0)

        summary = json.loads(
            (ROOT / cfg["logic"]["summary"]).read_text(encoding="utf-8")
        )

        self.assertEqual(summary["accepted_total"], 3)

        self.assertTrue(summary["target_reached"])

        self.assertEqual(summary["stop_reason"], "target_reached")

        self.due()  # Даже просроченные проверки не запускаются, когда цель уже достигнута.

        hits = state["hits"].copy()

        self.run_cli()

        self.assertEqual(state["hits"], hits)

        # Если снизить цель ниже существующего объёма, данные не удаляются.
        cfg["logic"]["target_accepted_total"] = 2

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.run_cli()

        self.assertEqual(state["hits"], hits)

        self.assertEqual(self.db.documents.count_documents({"status": "accepted"}), 3)

    def test_20_accepted_target_ten_across_sources(self):
        cfg = self.config(
            tuple(f"/batch/good/{n}" for n in range(1, 6)), target_accepted_total=10
        )

        source = dict(
            cfg["sources"][0],
            name="second_site",
            seeds=[
                {"url": self.origin + f"/batch/good/{n}", "kind": "article"}
                for n in range(6, 13)
            ],
        )

        cfg["sources"].append(source)

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({"status": "accepted"}), 10)

        self.assertEqual(self.db.documents.count_documents({"source": "test"}), 5)

        self.assertEqual(
            self.db.documents.count_documents({"source": "second_site"}), 5
        )

        self.assertEqual(state["hits"]["/batch/good/11"], 0)

        self.assertEqual(state["hits"]["/batch/good/12"], 0)

    def test_21_accepted_target_zero_is_disabled(self):
        self.config(("/batch/good/1", "/batch/good/2"), target_accepted_total=0)

        proc = self.run_cli()

        self.assertEqual(self.db.documents.count_documents({"status": "accepted"}), 2)

        self.assertNotIn('"event": "target_reached"', proc.stdout)

    def test_22_accepted_target_on_last_allowed_task(self):
        cfg = self.config(
            ("/batch/good/1", "/batch/good/2"), target_accepted_total=1, max_tasks=1
        )

        self.run_cli()

        summary = json.loads(
            (ROOT / cfg["logic"]["summary"]).read_text(encoding="utf-8")
        )

        self.assertEqual(summary["stop_reason"], "target_reached")

        self.assertTrue(summary["target_reached"])

        self.assertEqual(state["hits"]["/batch/good/2"], 0)

    def test_23_expanded_archive_url_filters(self):
        from robot.crawler import Crawler, load_config

        cfg = load_config(ROOT / "configs/full.yaml")

        robot = Crawler.__new__(Crawler)

        sources = {s["name"]: s for s in cfg["sources"]}

        for url in (
            "https://www.ixbt.com/articles/current",
            "https://www.ixbt.com/articles/current/",
            "https://www.ixbt.com/articles/current?page=400",
            "https://www.ixbt.com/articles/current/?page=400",
        ):
            self.assertEqual(robot.classify(sources["ixbt"], url), "catalog")

        for url in (
            "https://www.ixbt.com/video3/pitcairn-2.shtml",
            "https://www.ixbt.com/mainboard/asus/asus-f1a75-i-deluxe-a75.shtml",
            "https://www.ixbt.com/3dv/monitor-review.html",
            "https://www.ixbt.com/soft/linux.shtml",
        ):
            self.assertEqual(robot.classify(sources["ixbt"], url), "article")

        for url in (
            "https://www.ixbt.com/home/vacuum-review.html",
            "https://www.ixbt.com/car/car.shtml",
            "https://www.ixbt.com/news/2026/10/01/news.html",
            "https://www.ixbt.com/infopages/about.html",
        ):
            self.assertIsNone(robot.classify(sources["ixbt"], url))

        for url in (
            "https://ichip.ru/sovety/ekspluataciya/kak-ustanovit-linux-123",
            "https://ichip.ru/obzory/programmy-i-prilozheniya/program-123",
            "https://ichip.ru/podborki/kompyutery/noutbuki-123",
            "https://ichip.ru/obzory/windows-3-v-1-17625",
        ):
            self.assertEqual(robot.classify(sources["ichip"], url), "article")

        self.assertIsNone(
            robot.classify(
                sources["ichip"],
                "https://ichip.ru/obzory/tekhnika-dlya-doma/vacuum-123",
            )
        )

    def test_24_prepare_frontier_preserves_documents(self):
        from robot.crawler import Crawler, load_config

        cfg = self.config()

        self.run_cli()

        original = self.db.documents.find_one()

        cfg["sources"].append(dict(cfg["sources"][0], name="second_site"))

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.db.queue.insert_many(
            [
                {
                    "url": self.origin + "/catalog",
                    "source": "test",
                    "kind": "catalog",
                    "status": "failed",
                    "last_error": "Перенаправление за пределы допустимых страниц",
                    "attempts": 1,
                },
                {
                    "url": self.origin + "/outside",
                    "source": "test",
                    "kind": "catalog",
                    "status": "failed",
                    "last_error": "Перенаправление за пределы допустимых страниц",
                    "attempts": 1,
                },
                {
                    "url": self.origin + "/batch/good/2",
                    "source": "second_site",
                    "kind": "article",
                    "status": "failed",
                    "last_error": "Не найден основной текст статьи",
                    "attempts": 1,
                },
            ]
        )

        from tmp.maintenance import prepare_full as module

        cache = ROOT / "data" / "frontier" / "99-test.xml"

        cache.parent.mkdir(parents=True, exist_ok=True)

        cache.write_text(
            f"<urlset><url><loc>{self.origin}/batch/good/1</loc></url></urlset>",
            encoding="utf-8",
        )

        robot = Crawler(load_config(self.path))

        try:
            result = module.prepare(robot, result_path=self.folder / "prepare.json")

            self.assertEqual(result["new_queue_entries"], 1)

            self.assertEqual(result["restored_scope_failures"], 1)

            self.assertEqual(result["restored_extraction_failures"], 1)

            self.assertEqual(
                self.db.queue.find_one({"url": self.origin + "/catalog"})["status"],
                "pending",
            )

            self.assertEqual(
                self.db.queue.find_one({"url": self.origin + "/outside"})["status"],
                "failed",
            )

            self.assertEqual(self.db.documents.find_one(), original)

            self.assertEqual(self.db.documents.count_documents({}), 1)
        finally:
            robot.client.close()

            cache.unlink()

    def test_25_ixbt_legacy_article_block(self):
        from robot.articles import extract

        html = '<nav>Меню сайта</nav><table><tr><td class="main_content"><div class="content"><div class="rebrand_article_content_block"><h1>Обзор платы</h1><p>Компьютер процессор память</p><table><tr><td>Характеристики платы</td></tr></table></div></div></td></tr></table>'

        row = extract(self.source_rules("ixbt"), html)

        self.assertIn("Компьютер процессор память", row["text"])

        self.assertIn("Характеристики платы", row["text"])

        self.assertNotIn("Меню сайта", row["text"])

    def test_26_custom_source_and_extraction_from_yaml(self):
        cfg = self.config(("/batch/custom-layout",))

        source = cfg["sources"][0]

        source["name"] = "custom_blog"

        source["extraction"] = {
            "content_selector": ".custom-body",
            "title_selector": ".headline",
            "date_selector": "time",
            "date_attribute": "datetime",
            "remove_selectors": [".advert"],
            "remove_headings": ["содержание"],
        }

        self.path.write_text(yaml.safe_dump(cfg, allow_unicode=True), encoding="utf-8")

        self.run_cli()

        row = self.db.documents.find_one()

        self.assertEqual(row["source"], "custom_blog")

        self.assertEqual(row["title"], "Обзор компьютера")

        self.assertEqual(row["published"], "2026-10-08")

        self.assertEqual(row["status"], "accepted")

        self.assertIn("Проверка скорости", row["text"])

        self.assertNotIn("Реклама", row["text"])

        self.assertNotIn("Служебное меню", row["text"])

    def test_27_disable_and_enable_source_preserves_progress(self):
        cfg = self.config()

        cfg["sources"][0].update(name="custom_blog", enabled=False)

        self.db.queue.insert_one(
            {
                "url": self.origin + "/a",
                "source": "custom_blog",
                "kind": "article",
                "status": "running",
                "next_at": 0,
                "attempts": 1,
                "depth": 0,
                "priority": 1,
            }
        )

        before = self.db.queue.find_one()

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.run_cli()

        self.assertEqual(self.db.queue.find_one(), before)

        self.assertEqual(state["hits"], Counter())

        cfg["sources"][0]["enabled"] = True

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.run_cli()

        self.assertEqual(self.db.queue.find_one()["_id"], before["_id"])

        self.assertEqual(self.db.queue.find_one()["status"], "done")

        self.assertEqual(self.db.documents.count_documents({}), 1)

    def test_28_rule_changes_reprocess_unchanged_html(self):
        cfg = self.config()

        self.run_cli()

        original = self.db.documents.find_one()

        for change, expected_status, expected_title in (
            ("topic", "off_topic", "Тестовая статья"),
            ("extraction", "off_topic", "Компьютер процессор память версия 1."),
            ("min_words", "short", "Компьютер процессор память версия 1."),
        ):
            with self.subTest(change=change):
                if change == "topic":
                    cfg["sources"][0]["topic"]["exclude_title_patterns"] = [
                        "Тестовая|Компьютер"
                    ]

                elif change == "extraction":
                    cfg["sources"][0]["extraction"]["title_selector"] = "article p"

                else:
                    cfg["sources"][0]["topic"]["exclude_title_patterns"] = []

                    cfg["logic"]["min_words"] = 1000

                self.path.write_text(
                    yaml.safe_dump(cfg, allow_unicode=True), encoding="utf-8"
                )

                self.due()

                self.run_cli()

                row = self.db.documents.find_one()

                self.assertEqual(row["status"], expected_status)

                self.assertEqual(row["title"], expected_title)

                self.assertEqual(row["sha256_html"], original["sha256_html"])

                self.assertEqual(row["fetched_at"], original["fetched_at"])

                self.assertEqual(row["_id"], original["_id"])

                self.assertNotEqual(
                    row["source_rules_sha256"], original["source_rules_sha256"]
                )

        self.assertEqual(state["hits"]["/a"], 4)

        self.assertEqual(self.db.documents.count_documents({}), 1)

    def test_30_helpers_use_configured_source_rules(self):
        cfg = self.config(("/batch/custom-layout",))

        source = cfg["sources"][0]

        source.update(
            name="another_blog", extraction={"content_selector": ".custom-body"}
        )

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.run_cli()

        before = self.db.documents.find_one()

        source["topic"] = {"exclude_title_patterns": ["Заголовок"]}

        self.path.write_text(yaml.safe_dump(cfg, allow_unicode=True), encoding="utf-8")

        hits = state["hits"].copy()

        for command in ("scripts.refresh_text", "scripts.audit"):
            proc = subprocess.run(
                [sys.executable, "-X", "utf8", "-m", command, str(self.path)],
                cwd=ROOT,
                capture_output=True,
                text=True,
                encoding="utf-8",
                timeout=15,
            )

            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

        after = self.db.documents.find_one()

        self.assertEqual(after["status"], "off_topic")

        self.assertEqual(after["html"], before["html"])

        self.assertEqual(after["raw_body"], before["raw_body"])

        self.assertEqual(after["fetched_at"], before["fetched_at"])

        self.assertEqual(state["hits"], hits)

        summary = json.loads((ROOT / cfg["logic"]["summary"]).read_text("utf-8"))

        self.assertEqual(summary["accepted_total"], 0)

        from tmp.diagnostics.probe_archives import selected_urls, describe
        from robot.crawler import Crawler, load_config

        robot = Crawler.__new__(Crawler)

        loaded = load_config(self.path)

        robot.sources = {s["name"]: s for s in loaded["sources"]}

        robot.logic = loaded["logic"]

        urls = list(selected_urls(robot, sample=True))

        self.assertEqual(urls[0][1], before["url"])

        result = describe(
            robot, urls[0][0], before["url"], before["url"], "article", before["html"]
        )

        self.assertEqual(result["words"], after["words"])

    def test_31_new_articles_interrupt_discovery_before_saved_rechecks(self):
        from copy import deepcopy

        cfg = self.config(target_accepted_total=0)

        self.run_cli()

        self.db.queue.update_one({}, {"$set": {"next_at": 0}})

        source = cfg["sources"][0]

        source["discovery_patterns"].append(r"^/(catalog-order|order-map\.xml)$")

        source["seeds"].extend(
            [
                {"url": self.origin + "/batch/good/1", "kind": "article"},
                {"url": self.origin + "/catalog-order", "kind": "catalog"},
            ]
        )

        other = deepcopy(source)

        other.update(
            name="another_source",
            seeds=[{"url": self.origin + "/batch/good/4", "kind": "article"}],
        )

        cfg["sources"].append(other)

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        state["paths"].clear()

        proc = self.run_cli()

        paths = [path for path in state["paths"] if path != "/robots.txt"]

        self.assertEqual(
            paths,
            [
                "/batch/good/1",
                "/batch/good/4",
                "/catalog-order",
                "/batch/good/2",
                "/order-map.xml",
                "/batch/good/3",
                "/a",
            ],
        )

        self.assertEqual(self.db.documents.count_documents({}), 5)

        self.assertEqual(
            self.db.queue.find_one({"url": self.origin + "/a"})["priority"], 2
        )

        self.assertNotIn("queue_prioritized", proc.stdout)

        self.assertIn("not_modified_304", proc.stdout)

    def test_32_future_article_retry_does_not_block_ready_saved_task(self):
        cfg = self.config(target_accepted_total=0)

        self.run_cli()

        self.db.queue.update_one(
            {},
            {"$set": {"status": "retry", "next_at": 0, "priority": 2, "attempts": 1}},
        )

        cfg["logic"]["retry_delay"] = 0.5

        cfg["sources"][0]["seeds"].append(
            {"url": self.origin + "/temporary", "kind": "article"}
        )

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        state["paths"].clear()

        self.run_cli()

        paths = [path for path in state["paths"] if path != "/robots.txt"]

        self.assertEqual(paths, ["/temporary", "/a", "/temporary", "/temporary"])

        self.assertEqual(self.db.documents.count_documents({}), 2)

        self.assertEqual(self.db.queue.count_documents({"status": "done"}), 2)

    def test_33_saved_running_task_waits_for_new_article_after_restart(self):
        cfg = self.config(target_accepted_total=0)

        self.run_cli()

        self.db.queue.update_one({}, {"$set": {"status": "running", "next_at": 0}})

        cfg["logic"]["max_tasks"] = 1

        cfg["sources"][0]["seeds"].append(
            {"url": self.origin + "/batch/good/1", "kind": "article"}
        )

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        state["paths"].clear()

        self.run_cli()

        paths = [path for path in state["paths"] if path != "/robots.txt"]

        self.assertEqual(paths, ["/batch/good/1"])

        old_task = self.db.queue.find_one({"url": self.origin + "/a"})

        self.assertEqual(old_task["status"], "pending")

        self.assertEqual(old_task["priority"], 2)

        self.run_cli()

        self.assertEqual(state["paths"][-1], "/a")

        self.assertEqual(self.db.documents.count_documents({}), 2)

    def test_34_failed_new_article_does_not_block_rechecks(self):
        cfg = self.config(target_accepted_total=0)

        self.run_cli()

        self.due()

        cfg["sources"][0]["seeds"].append(
            {"url": self.origin + "/missing", "kind": "article"}
        )

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        state["paths"].clear()

        self.run_cli()

        paths = [path for path in state["paths"] if path != "/robots.txt"]

        self.assertEqual(paths, ["/missing", "/a"])

        self.assertEqual(
            self.db.queue.find_one({"url": self.origin + "/missing"})["status"],
            "failed",
        )

        self.assertEqual(self.db.documents.count_documents({}), 1)

    def test_35_target_reached_by_new_article_before_old_recheck(self):
        cfg = self.config(target_accepted_total=0)

        self.run_cli()

        self.due()

        cfg["logic"]["target_accepted_total"] = 2

        cfg["sources"][0]["seeds"].append(
            {"url": self.origin + "/batch/good/1", "kind": "article"}
        )

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        state["paths"].clear()

        proc = self.run_cli()

        paths = [path for path in state["paths"] if path != "/robots.txt"]

        self.assertEqual(paths, ["/batch/good/1"])

        self.assertEqual(self.db.documents.count_documents({"status": "accepted"}), 2)

        self.assertIn("target_reached", proc.stdout)

    def test_36_rewritten_article_urls_share_one_queue_entry(self):
        cfg = self.config(("/pages/a/1", "/pages/a/2"))

        cfg["sources"][0]["url_rewrites"] = [
            {"pattern": r"/pages/a/\d+$", "replacement": "/a"}
        ]

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.run_cli()

        self.assertEqual(self.db.documents.count_documents({}), 1)

        self.assertEqual(self.db.queue.count_documents({}), 1)

        self.assertEqual(self.db.documents.find_one()["url"], self.origin + "/a")

        self.assertEqual(state["hits"]["/a"], 1)

        self.assertEqual(state["hits"]["/pages/a/1"], 0)

    def test_37_redirect_uses_configured_url_rewrites(self):
        cfg = self.config(("/rewrite-redirect",))

        source = cfg["sources"][0]

        source["article_patterns"].append(r"^/rewrite-redirect$")

        source["url_rewrites"] = [{"pattern": r"/pages/a/\d+$", "replacement": "/a"}]

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.run_cli()

        self.assertEqual(self.db.documents.find_one()["final_url"], self.origin + "/a")

        self.assertEqual(state["hits"]["/a"], 1)

        self.assertEqual(state["hits"]["/pages/a/1"], 0)

    def test_38_empty_article_queue_discovers_then_downloads_before_next_catalog(self):
        cfg = self.config(target_accepted_total=0)

        source = cfg["sources"][0]

        source["seeds"] = [{"url": self.origin + "/catalog-order", "kind": "catalog"}]

        source["discovery_patterns"].append(r"^/(catalog-order|order-map\.xml)$")

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.run_cli()

        paths = [path for path in state["paths"] if path != "/robots.txt"]

        self.assertEqual(
            paths,
            ["/catalog-order", "/batch/good/2", "/order-map.xml", "/batch/good/3"],
        )

        self.assertEqual(self.db.documents.count_documents({}), 2)

    def test_39_ready_new_article_precedes_due_old_catalog(self):
        cfg = self.config(("/a", "/catalog"), target_accepted_total=0)

        self.run_cli()

        self.due()

        catalog_before = self.db.queue.find_one({"url": self.origin + "/catalog"})

        cfg["logic"]["max_tasks"] = 1

        cfg["sources"][0]["seeds"].append(
            {"url": self.origin + "/batch/good/4", "kind": "article"}
        )

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        state["paths"].clear()

        self.run_cli()

        paths = [path for path in state["paths"] if path != "/robots.txt"]

        self.assertEqual(paths, ["/batch/good/4"])

        self.assertEqual(self.db.documents.count_documents({}), 2)

        self.assertEqual(
            self.db.queue.find_one({"url": self.origin + "/catalog"}), catalog_before
        )

    def test_40_priority_migration_cli_preserves_progress_in_all_sources(self):

        cfg = self.config()

        self.run_cli()

        self.db.queue.update_one({}, {"$set": {"priority": 1}})

        cfg["sources"].append(dict(cfg["sources"][0], name="paused", enabled=False))

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        self.db.queue.insert_many(
            [
                {
                    "url": self.origin + path,
                    "source": source,
                    "kind": kind,
                    "priority": priority,
                    "status": status,
                    "attempts": 2,
                    "next_at": 1234567890,
                }
                for path, source, kind, priority, status in (
                    ("/batch/good/1", "test", "article", 1, "retry"),
                    ("/catalog", "test", "catalog", 0, "done"),
                    ("/batch/good/2", "test", "article", 2, "pending"),
                    ("/paused", "paused", "article", 7, "running"),
                )
            ]
        )

        before = {row["url"]: row for row in self.db.queue.find({})}

        document = self.db.documents.find_one()

        command = [
            sys.executable,
            "-X",
            "utf8",
            "-m",
            "tmp.maintenance.migrate_priorities",
            str(self.path),
        ]

        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        self.assertEqual(json.loads(result.stdout)["updated_tasks"], 5)

        after = {row["url"]: row for row in self.db.queue.find({})}

        expected = {
            "/a": 2,
            "/batch/good/1": 0,
            "/catalog": 1,
            "/batch/good/2": 0,
            "/paused": 0,
        }

        for path, priority in expected.items():
            url = self.origin + path

            self.assertEqual(after[url]["priority"], priority)

            self.assertEqual(
                {key: value for key, value in after[url].items() if key != "priority"},
                {key: value for key, value in before[url].items() if key != "priority"},
            )

        self.assertEqual(self.db.documents.find_one(), document)

        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        self.assertEqual(json.loads(result.stdout)["updated_tasks"], 0)

        self.assertEqual({row["url"]: row for row in self.db.queue.find({})}, after)

    def test_44_migration_refuses_running_robot(self):
        from robot.crawler import single_process

        self.config()

        self.run_cli()

        self.db.queue.update_one({}, {"$set": {"priority": 7}})

        before = list(self.db.queue.find({}))

        with single_process():
            result = subprocess.run(
                [
                    sys.executable,
                    "-X",
                    "utf8",
                    "-m",
                    "tmp.maintenance.migrate_priorities",
                    str(self.path),
                ],
                cwd=ROOT,
                capture_output=True,
                text=True,
                encoding="utf-8",
            )

        self.assertNotEqual(result.returncode, 0)

        self.assertIn("Ctrl+C", result.stderr)

        self.assertEqual(list(self.db.queue.find({})), before)

    def test_45_robot_start_does_not_migrate_queue(self):
        self.config()

        self.run_cli()

        self.db.queue.update_one({}, {"$set": {"priority": 7}})

        before = list(self.db.queue.find({}))

        self.run_cli()

        self.assertEqual(list(self.db.queue.find({})), before)

    def test_41_one_atomic_selection_uses_numeric_priority_not_kind(self):
        from unittest.mock import patch
        from robot.crawler import Crawler, load_config

        self.config()

        robot = Crawler(load_config(self.path))

        try:
            source = robot.sources["test"]

            robot.enqueue(source, self.origin + "/a", "article")

            robot.enqueue(source, self.origin + "/catalog", "catalog")

            self.assertEqual(self.db.queue.find_one({"kind": "article"})["priority"], 0)

            self.assertEqual(self.db.queue.find_one({"kind": "catalog"})["priority"], 1)

            # Меняем числа только в тесте: выбор обязан следовать им, а не kind.
            self.db.queue.update_one({"kind": "article"}, {"$set": {"priority": 5}})

            self.db.queue.update_one({"kind": "catalog"}, {"$set": {"priority": 0}})

            with patch.object(robot, "queue", wraps=robot.queue) as measured:
                task = robot.select_task([{"source": "test"}])

                self.assertEqual(measured.find_one_and_update.call_count, 1)

                self.assertEqual(measured.find_one.call_count, 0)

            self.assertEqual(task["kind"], "catalog")

            self.assertEqual(task["status"], "running")

        finally:
            robot.client.close()

    def test_42_future_retry_does_not_block_ready_catalog_or_recheck(self):
        from robot.crawler import Crawler, load_config

        self.config(target_accepted_total=0)

        self.run_cli()

        self.due()

        robot = Crawler(load_config(self.path))

        try:
            source = robot.sources["test"]

            robot.enqueue(source, self.origin + "/batch/good/1", "article")

            robot.enqueue(source, self.origin + "/catalog", "catalog")

            self.db.queue.update_one(
                {"url": self.origin + "/batch/good/1"},
                {"$set": {"status": "retry", "next_at": time.time() + 3600}},
            )

            self.assertEqual(robot.select_task([{"source": "test"}])["kind"], "catalog")

            self.assertEqual(
                robot.select_task([{"source": "test"}])["url"], self.origin + "/a"
            )

            self.assertIsNone(robot.select_task([{"source": "test"}]))

            self.assertEqual(self.db.queue.find_one({"priority": 0})["status"], "retry")

        finally:
            robot.client.close()

    def test_43_priority_index_supports_sort_without_blocking_sort(self):
        from robot.crawler import Crawler, load_config

        self.config()

        robot = Crawler(load_config(self.path))

        try:
            source = robot.sources["test"]

            for path, kind in (
                ("/a", "article"),
                ("/b", "article"),
                ("/catalog", "catalog"),
                ("/map.xml", "sitemap"),
            ):
                robot.enqueue(source, self.origin + path, kind)

            query = {
                "source": "test",
                "status": {"$in": ["pending", "retry", "done"]},
                "next_at": {"$lte": time.time()},
            }

            plan = (
                self.db.queue.find(query)
                .sort([("priority", 1), ("next_at", 1), ("_id", 1)])
                .hint("ready_by_priority")
                .limit(1)
                .explain()
            )

            winning = json.dumps(plan["queryPlanner"]["winningPlan"])

            self.assertIn("ready_by_priority", winning)

            self.assertNotIn('"stage": "SORT"', winning)

            self.assertEqual(
                self.db.queue.find(query)
                .sort([("priority", 1), ("next_at", 1), ("_id", 1)])
                .limit(1)[0]["priority"],
                0,
            )

            print(
                json.dumps(
                    {
                        "priority_index": "ready_by_priority",
                        "blocking_sort": False,
                        "keys_examined": plan["executionStats"]["totalKeysExamined"],
                    }
                )
            )

        finally:
            robot.client.close()

    def test_29_invalid_source_settings_fail_before_requests(self):
        from copy import deepcopy
        from robot.crawler import load_config

        cfg = self.config()

        for field, value in (
            ("enabled", "yes"),
            ("hosts", ["https://example.org/articles"]),
            ("article_patterns", ["["]),
            ("extraction", {"content_selector": "["}),
            ("topic", {"exclude_title_patterns": ["["]}),
            ("seeds", "not-a-list"),
        ):
            with self.subTest(field=field):
                invalid = deepcopy(cfg)

                invalid["sources"][0][field] = value

                self.path.write_text(yaml.safe_dump(invalid), encoding="utf-8")

                with self.assertRaises(ValueError):
                    load_config(self.path)

        cfg["sources"].append(deepcopy(cfg["sources"][0]))

        self.path.write_text(yaml.safe_dump(cfg), encoding="utf-8")

        with self.assertRaisesRegex(ValueError, "Повторное имя"):
            load_config(self.path)

        self.assertEqual(state["hits"], Counter())


class SourceDelay(unittest.TestCase):
    @staticmethod
    def curl_reply(command, **kwargs):
        from types import SimpleNamespace

        Path(command[command.index("--output") + 1]).write_bytes(b"article")

        Path(command[command.index("--dump-header") + 1]).write_bytes(
            b"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
        )

        return SimpleNamespace(returncode=0, stdout=b"200", stderr=b"")

    def test_optional_delay_validation_and_document_rules(self):
        from copy import deepcopy
        from robot.crawler import load_config
        from robot.sources import document_rules_hash, validate_source

        source = load_config(ROOT / "configs/full.yaml")["sources"][0]

        original_hash = document_rules_hash(source, 1000)

        for value in (0, 0.05, 2):
            with self.subTest(delay=value):
                current = deepcopy(source)

                current["delay"] = value

                validate_source(current)

                self.assertEqual(document_rules_hash(current, 1000), original_hash)

        current = deepcopy(source)

        current.pop("delay", None)

        validate_source(current)

        self.assertNotIn("delay", current)

        for value in (-1, True, None, "0.5", float("nan"), float("inf")):
            with self.subTest(invalid_delay=value):
                current = deepcopy(source)

                current["delay"] = value

                with self.assertRaisesRegex(ValueError, "delay"):
                    validate_source(current)

    def test_transport_override_fallback_zero_and_robots_delay(self):
        from tempfile import TemporaryDirectory
        from unittest.mock import patch
        from robot.transport import Transport

        logic = {"delay": 0.5, "timeout": 2, "max_bytes": 1000, "user_agent": "test"}

        with TemporaryDirectory(dir=ROOT / "tmp") as folder:
            for configured, robots_delay, expected in (
                (None, 0, 0.5),
                (0.05, 0, 0.05),
                (0, 0, 0),
                (0.8, 0, 0.8),
                (0.05, 2, 2),
            ):
                with self.subTest(source_delay=configured, robots_delay=robots_delay):
                    transport = Transport(logic, Path(folder))

                    transport.last["example.org"] = 100

                    with (
                        patch("robot.transport.time.monotonic", return_value=100),
                        patch("robot.transport.time.sleep") as sleep,
                        patch(
                            "robot.transport.subprocess.run",
                            side_effect=self.curl_reply,
                        ),
                    ):
                        transport.get(
                            "https://example.org/a",
                            extra_delay=robots_delay,
                            source_delay=configured,
                        )

                    sleep.assert_called_once()

                    self.assertAlmostEqual(sleep.call_args.args[0], expected)

    def test_wait_uses_elapsed_time_and_separate_host_clocks(self):
        from tempfile import TemporaryDirectory
        from unittest.mock import patch
        from robot.transport import Transport

        logic = {"delay": 0.5, "timeout": 2, "max_bytes": 1000, "user_agent": "test"}

        with TemporaryDirectory(dir=ROOT / "tmp") as folder:
            transport = Transport(logic, Path(folder))

            transport.last["example.org"] = 99.8

            with (
                patch("robot.transport.time.monotonic", return_value=100),
                patch("robot.transport.time.sleep") as sleep,
                patch("robot.transport.subprocess.run", side_effect=self.curl_reply),
            ):
                transport.get("https://example.org/a")

                self.assertAlmostEqual(sleep.call_args.args[0], 0.3)

                transport.get("https://second.example.org/a")

                self.assertEqual(sleep.call_args.args[0], 0)

    def test_source_delay_applies_to_robots_and_redirects(self):
        from tempfile import TemporaryDirectory
        from unittest.mock import Mock, call, patch
        from robot.crawler import Crawler

        for configured in (None, 0, 0.05):
            with self.subTest(source_delay=configured):
                source = {
                    "name": "local",
                    "hosts": ["example.org"],
                    "article_patterns": [r"^/(a|b)$"],
                }

                if configured is not None:
                    source["delay"] = configured

                robot = Crawler.__new__(Crawler)

                robot.sources = {"local": source}
                robot.logic = {"user_agent": "test"}
                robot.robots = {}
                robot.counts = Counter()
                robot.event = Mock()
                robot.http = Mock()

                robot.http.get.side_effect = [
                    (200, {}, b"User-agent: *\nCrawl-delay: 2\n"),
                    (302, {"location": "/b"}, b""),
                    (200, {"content-type": "text/html"}, b"article"),
                ]

                with TemporaryDirectory(dir=ROOT / "tmp") as folder:
                    with patch("robot.crawler.ROOT", Path(folder)):
                        result = robot.fetch(
                            {
                                "url": "https://example.org/a",
                                "source": "local",
                                "kind": "article",
                            },
                            {},
                        )

                self.assertEqual(result[0], "https://example.org/b")

                self.assertEqual(
                    robot.http.get.call_args_list,
                    [
                        call("https://example.org/robots.txt", source_delay=configured),
                        call("https://example.org/a", {}, 2.0, source_delay=configured),
                        call("https://example.org/b", {}, 2.0, source_delay=configured),
                    ],
                )

    def test_local_http_override_and_fallback(self):
        from tempfile import TemporaryDirectory
        from robot.transport import Transport

        received = []

        class LocalHandler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                received.append(time.monotonic())

                self.send_response(200)
                self.send_header("Content-Length", "7")
                self.end_headers()
                self.wfile.write(b"article")

        server = ThreadingHTTPServer(("127.0.0.1", 0), LocalHandler)

        threading.Thread(target=server.serve_forever, daemon=True).start()

        logic = {"delay": 0.15, "timeout": 2, "max_bytes": 1000, "user_agent": "test"}

        try:
            with TemporaryDirectory(dir=ROOT / "tmp") as folder:
                transport = Transport(logic, Path(folder))

                url = f"http://127.0.0.1:{server.server_port}/article"

                transport.get(url)

                first = received[-1]

                transport.get(url, source_delay=0.05)

                self.assertGreaterEqual(received[-1] - first, 0.04)

                second = received[-1]

                transport.get(url)

                self.assertGreaterEqual(received[-1] - second, 0.14)
                self.assertEqual(len(received), 3)
        finally:
            server.shutdown()
            server.server_close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
