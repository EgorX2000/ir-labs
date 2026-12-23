"""Проверка фактической рабочей базы после сбора, без её изменения."""

from collections import Counter
import argparse
import hashlib
import json
from pathlib import Path
from pymongo import MongoClient
from robot.articles import extract
from robot.topic import in_topic
from robot.crawler import load_config, normalize
from robot.paths import ROOT


def main():
    root = ROOT

    parser = argparse.ArgumentParser(description=__doc__)

    parser.add_argument("config", nargs="?", default=str(ROOT / "configs/full.yaml"))

    cfg = load_config(parser.parse_args().config)

    sources = {source["name"]: source for source in cfg["sources"]}

    client = MongoClient(cfg["db"]["uri"])

    db = client[cfg["db"]["name"]]

    counts, errors = Counter(), []

    for row in db.documents.find({}):
        try:
            assert normalize(row["url"]) == row["url"], "нормализация URL"

            assert isinstance(row["fetched_at"], int) and isinstance(
                row["last_checked_at"], int
            ), "timestamp"

            assert row["fetched_at"] <= row["last_checked_at"], "порядок времён"

            assert (
                hashlib.sha256(row["raw_body"]).hexdigest() == row["sha256_html"]
            ), "SHA-256 исходного ответа"

            assert len(row["raw_body"]) == row["raw_bytes"], "размер исходного ответа"

            assert len(row["text"].encode("utf-8")) == row["text_bytes"], "размер UTF-8"

            assert (
                hashlib.sha256(row["text"].encode("utf-8")).hexdigest()
                == row["sha256_text"]
            ), "SHA-256 текста"

            source = sources[row["source"]]

            actual = extract(source, row["html"])

            assert (
                actual["text"] == row["text"] and actual["words"] == row["words"]
            ), "повторное извлечение"

            if row["status"] == "accepted":
                assert row["words"] >= row["min_words"], "порог принятия"

                assert in_topic(row["title"], row["url"], source), "тематика"
            elif row["status"] == "short":
                assert row["words"] < row["min_words"], "порог короткого текста"
            elif row["status"] == "duplicate":
                primary = db.documents.find_one({"url": row["duplicate_of"]})

                assert (
                    primary and primary["sha256_text"] == row["sha256_text"]
                ), "ссылка на дубль"
            elif row["status"] == "off_topic":
                assert not in_topic(row["title"], row["url"], source), "отсев вне темы"
            else:
                raise AssertionError("неизвестный статус")

            task = db.queue.find_one({"url": row["url"]})

            assert task and task["status"] == "done", "завершённое задание"

            counts[row["source"]] += 1
        except (AssertionError, KeyError, ValueError) as exc:
            errors.append({"url": row["url"], "error": str(exc)})

    result = {
        "verified": dict(counts),
        "errors": errors,
        "documents": db.documents.count_documents({}),
        "running_tasks": db.queue.count_documents({"status": "running"}),
    }

    client.close()

    (root / "results/audit.json").write_text(
        json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8"
    )

    print(json.dumps(result, ensure_ascii=False))

    if errors or result["running_tasks"]:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
