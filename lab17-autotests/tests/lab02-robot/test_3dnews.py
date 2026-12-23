"""Правила 3DNews и безопасная нормализация URL; без сетевых запросов."""

from copy import deepcopy
import unittest

from robot.articles import extract
from robot.crawler import Crawler, load_config, normalize
from robot.paths import ROOT
from robot.sources import validate_source


class Source3DNews(unittest.TestCase):
    def setUp(self):
        cfg = load_config(ROOT / "configs/full.yaml")

        self.source = next(
            source for source in cfg["sources"] if source["name"] == "3dnews"
        )

        self.robot = Crawler.__new__(Crawler)

    def test_configs_include_same_enabled_source_and_valid_seeds(self):
        for filename in ("full.yaml", "pilot.yaml", "smoke.yaml"):
            with self.subTest(config=filename):
                cfg = load_config(ROOT / "configs" / filename)

                source = next(
                    item for item in cfg["sources"] if item["name"] == "3dnews"
                )

                actual_rules = dict(source)

                expected_rules = dict(self.source)

                # Задержка и адреса диагностики могут различаться у режимов запуска.
                for key in ("delay", "probe_urls", "sample_urls"):
                    actual_rules.pop(key, None)
                    expected_rules.pop(key, None)

                self.assertEqual(actual_rules, expected_rules)

                self.assertTrue(source["enabled"])

                for seed in source["seeds"]:
                    self.assertEqual(
                        self.robot.classify(source, seed["url"]), seed["kind"]
                    )

                self.assertIsNone(
                    self.robot.classify(source, "https://3dnews.ru/games/archive")
                )

    def test_archived_parts_become_one_full_article(self):
        for url, expected in (
            (
                "https://3dnews.ru/1090663/obzor-videokarti-nvidia-geforce-rtx-4060/page-1.html",
                "https://3dnews.ru/1090663/obzor-videokarti-nvidia-geforce-rtx-4060",
            ),
            (
                "https://3dnews.ru/1090663/obzor-videokarti-nvidia-geforce-rtx-4060/page-4.html#Выводы",
                "https://3dnews.ru/1090663/obzor-videokarti-nvidia-geforce-rtx-4060",
            ),
            ("http://www.3dnews.ru/173348/page-1.html", "https://3dnews.ru/173348"),
        ):
            with self.subTest(url=url):
                actual = normalize(url, rewrites=self.source["url_rewrites"])

                self.assertEqual(actual, expected)

                self.assertEqual(self.robot.classify(self.source, actual), "article")

        self.assertEqual(
            normalize("https://site.example/123/page-1.html"),
            "https://site.example/123/page-1.html",
        )

        self.assertIsNone(
            self.robot.classify(self.source, "https://3dnews.ru/173348/print")
        )

    def test_extracts_all_sections_and_excludes_ads_and_related_items(self):
        html = """<div class="article-entry article-full-item"><h1>Обзор видеокарты</h1>
        <span itemprop="datePublished" content="2025-06-09T00:00:00+03:00">Дата</span>
        <div class="entry-body article" itemprop="articleBody"><div class="js-mediator-article">
        <h2>Тестовая система</h2><p>Компьютер процессор память.</p>
        <table><tr><td>Характеристики стенда</td></tr></table>
        <div id="adfox_mob1"><p>Реклама магазина</p></div>
        <h2>Выводы</h2><p>Результаты испытаний видеокарты.</p>
        </div><div class="relatedbox"><p>Другие обзоры</p></div>
        </div></div>"""

        row = extract(self.source, html)

        self.assertIn("Характеристики стенда", row["text"])

        self.assertIn("Выводы", row["text"])

        self.assertNotIn("Реклама магазина", row["text"])

        self.assertNotIn("Другие обзоры", row["text"])

        self.assertEqual(row["published"], "2025-06-09T00:00:00+03:00")

        with self.assertRaises(ValueError):
            extract(self.source, html.replace("article-full-item", "news-full-item"))

    def test_invalid_rewrite_rules_are_rejected(self):
        for rule in (
            {"pattern": "[", "replacement": ""},
            {"pattern": "(a)", "replacement": r"\2"},
            {"pattern": "a", "replacement": 1},
        ):
            source = deepcopy(self.source)

            source["url_rewrites"] = [rule]

            with self.subTest(rule=rule), self.assertRaises(ValueError):
                validate_source(source)

    def test_rewrite_result_is_validated_as_http_url(self):
        with self.assertRaises(ValueError):
            normalize(
                "https://site.example/article",
                rewrites=[{"pattern": ".*", "replacement": "file:///secret"}],
            )


if __name__ == "__main__":
    unittest.main(verbosity=2)
