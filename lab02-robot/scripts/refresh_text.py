"""Пересчёт текста сохранённых документов без сетевых запросов."""

import hashlib
import argparse
import json
import time
from pathlib import Path
from collections import Counter
from pymongo import MongoClient
from robot.articles import EXTRACTION_REVISION, extract
from robot.sources import document_rules_hash
from robot.topic import in_topic
from robot.crawler import load_config, single_process
from robot.paths import ROOT


def refresh(cfg):
    sources = {source["name"]: source for source in cfg["sources"] if source["enabled"]}

    root = ROOT

    client = MongoClient(cfg["db"]["uri"])

    docs = client[cfg["db"]["name"]].documents

    hashes = {
        row["sha256_text"]: row["url"]
        for row in docs.find({"source": {"$nin": list(sources)}})
    }

    results = Counter()

    for row in docs.find({"source": {"$in": list(sources)}}).sort("_id", 1):
        source = sources[row["source"]]

        article = extract(source, row["html"])

        digest = hashlib.sha256(article["text"].encode("utf-8")).hexdigest()

        duplicate_of = hashes.get(digest)

        status = (
            "off_topic"
            if not in_topic(article["title"], row["url"], source)
            else (
                "duplicate"
                if duplicate_of
                else (
                    "accepted"
                    if article["words"] >= cfg["logic"]["min_words"]
                    else "short"
                )
            )
        )

        hashes.setdefault(digest, row["url"])

        docs.update_one(
            {"_id": row["_id"]},
            {
                "$set": {
                    **article,
                    "sha256_text": digest,
                    "text_bytes": len(article["text"].encode("utf-8")),
                    "status": status,
                    "duplicate_of": duplicate_of,
                    "extraction_revision": EXTRACTION_REVISION,
                    "min_words": cfg["logic"]["min_words"],
                    "source_rules_sha256": document_rules_hash(
                        source, cfg["logic"]["min_words"]
                    ),
                }
            },
        )

        results[(row["source"], status)] += 1

    summary = {f"{s}:{status}": n for (s, status), n in results.items()}

    (root / "results/reextract.json").write_text(
        json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8"
    )

    run_path = root / cfg["logic"]["summary"]

    if run_path.exists():
        run = json.loads(run_path.read_text(encoding="utf-8"))

        for name in run["sources"]:
            rows = list(
                docs.find(
                    {"source": name},
                    {"status": 1, "words": 1, "raw_bytes": 1, "text_bytes": 1},
                )
            )

            run["sources"][name].update(
                documents=len(rows),
                statuses=dict(Counter(r["status"] for r in rows)),
                raw_bytes=sum(r["raw_bytes"] for r in rows),
                text_bytes=sum(r["text_bytes"] for r in rows),
                words=sum(r["words"] for r in rows),
            )

        stats = client[cfg["db"]["name"]].command("dbStats")

        run["storage"] = {k: stats[k] for k in ("dataSize", "storageSize", "indexSize")}

        run["accepted_total"] = docs.count_documents({"status": "accepted"})

        target = run.get("target_accepted_total", 0)

        run["target_reached"] = bool(target and run["accepted_total"] >= target)

        run["postprocessed_at"] = int(time.time())

        run_path.write_text(
            json.dumps(run, ensure_ascii=False, indent=2), encoding="utf-8"
        )

    client.close()

    print(json.dumps(summary, ensure_ascii=False))


def main():
    parser = argparse.ArgumentParser(description=__doc__)

    parser.add_argument("config", nargs="?", default=str(ROOT / "configs/full.yaml"))

    cfg = load_config(parser.parse_args().config)

    with single_process():
        refresh(cfg)


if __name__ == "__main__":
    main()
