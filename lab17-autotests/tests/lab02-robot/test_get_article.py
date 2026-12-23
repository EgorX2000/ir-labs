"""Проверка выгрузки отдельных документов из настоящей MongoDB."""

import hashlib
import json
from pathlib import Path
import subprocess
import sys
import unittest
import uuid

from bson import ObjectId
from pymongo import MongoClient
import yaml

from robot.paths import ROOT


class ArticleExport(unittest.TestCase):
    def setUp(self):
        self.client = MongoClient(
            "mongodb://127.0.0.1:27018", serverSelectionTimeoutMS=2000
        )

        self.name = "lab2_test_" + uuid.uuid4().hex

        self.database = self.client[self.name]

        self.object_id = ObjectId()

        self.folder = ROOT / "data" / "articles" / str(self.object_id)

        self.path = ROOT / "tmp" / "tests" / (self.name + ".yaml")

        self.path.parent.mkdir(parents=True, exist_ok=True)

        config = yaml.safe_load((ROOT / "configs" / "full.yaml").read_text("utf-8"))

        config["db"]["name"] = self.name

        self.path.write_text(yaml.safe_dump(config), encoding="utf-8")

        html = "<html><h1>Тест статьи</h1>\r\n<p>Компьютер и память.</p></html>"

        raw = html.encode("cp1251")

        self.row = {
            "_id": self.object_id,
            "url": "https://www.ixbt.com/video3/test.shtml",
            "final_url": "https://www.ixbt.com/video3/final.shtml",
            "source": "ixbt",
            "title": "Тест статьи",
            "html": html,
            "raw_body": raw,
            "text": "Компьютер и память.\nВторая строка.",
            "status": "short",
            "words": 5,
            "fetched_at": 1700000000,
            "sha256_html": hashlib.sha256(raw).hexdigest(),
        }

        self.database.documents.insert_one(self.row)

    def tearDown(self):
        if not self.name.startswith("lab2_test_"):
            raise RuntimeError("Отказ удаления нетестовой базы")

        self.client.drop_database(self.name)

        self.client.close()

        if self.folder.exists():
            for filename in ("article.html", "raw.html", "text.txt", "metadata.json"):
                (self.folder / filename).unlink(missing_ok=True)

            self.folder.rmdir()

        self.path.unlink(missing_ok=True)

    def run_cli(self, *args):
        return subprocess.run(
            [
                sys.executable,
                "-X",
                "utf8",
                "-m",
                "scripts.get_article",
                "--config",
                str(self.path),
                *args,
            ],
            cwd=ROOT,
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=15,
        )

    def test_url_exports_full_content_without_changing_document(self):
        result = self.run_cli("--url", self.row["url"] + "#fragment")

        self.assertEqual(result.returncode, 0, result.stderr)

        self.assertEqual(
            (self.folder / "article.html").read_bytes(),
            self.row["html"].encode("utf-8"),
        )

        self.assertEqual((self.folder / "raw.html").read_bytes(), self.row["raw_body"])

        self.assertEqual(
            (self.folder / "text.txt").read_bytes(), self.row["text"].encode("utf-8")
        )

        metadata = json.loads((self.folder / "metadata.json").read_text("utf-8"))

        self.assertEqual(metadata["_id"], str(self.object_id))

        self.assertEqual(metadata["sha256_html"], self.row["sha256_html"])

        self.assertFalse({"html", "text", "raw_body"} & metadata.keys())

        self.assertEqual(self.database.documents.find_one(), self.row)

        self.assertEqual(self.database.queue.count_documents({}), 0)

    def test_id_and_final_url_find_same_document(self):
        by_id = self.run_cli("--id", str(self.object_id))

        self.assertEqual(by_id.returncode, 0, by_id.stderr)

        before = (self.folder / "metadata.json").read_bytes()

        by_url = self.run_cli("--url", self.row["final_url"])

        self.assertEqual(by_url.returncode, 0, by_url.stderr)

        self.assertEqual((self.folder / "metadata.json").read_bytes(), before)

        self.assertEqual(self.database.documents.count_documents({}), 1)

    def test_missing_and_invalid_selectors_create_no_files(self):
        missing = self.run_cli("--id", str(ObjectId()))

        self.assertEqual(missing.returncode, 3)

        self.assertIn("не найдена", missing.stderr)

        for args in (
            ("--id", "123"),
            ("--url", "no-url"),
            (),
            ("--id", str(self.object_id), "--url", self.row["url"]),
        ):
            with self.subTest(args=args):
                result = self.run_cli(*args)

                self.assertEqual(result.returncode, 2)

        self.assertFalse(self.folder.exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
