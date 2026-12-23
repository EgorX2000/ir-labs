"""Выгрузка сохранённой статьи из MongoDB по URL или MongoDB _id."""

import argparse
from pathlib import Path
import sys

from bson import ObjectId, json_util
from bson.errors import InvalidId
from pymongo import MongoClient
from pymongo.errors import PyMongoError
import yaml

from robot.crawler import load_config, normalize
from robot.paths import ROOT


def article_id(value):
    try:
        return ObjectId(value)

    except InvalidId as exc:
        raise argparse.ArgumentTypeError(
            "Нужен MongoDB _id: строка из 24 шестнадцатеричных символов."
        ) from exc


def article_url(value):
    try:
        return normalize(value)

    except ValueError as exc:
        raise argparse.ArgumentTypeError(str(exc)) from exc


def find_article(collection, *, url=None, object_id=None):
    if object_id is not None:
        return collection.find_one({"_id": object_id})

    row = collection.find_one({"url": url})

    if row is None:
        # Пользователь может скопировать конечный адрес после перенаправления.
        row = collection.find_one({"final_url": url})

    return row


def export_article(row):
    folder = ROOT / "data" / "articles" / str(row["_id"])

    metadata = {
        key: value
        for key, value in row.items()
        if key not in {"html", "text", "raw_body"}
    }

    metadata["_id"] = str(row["_id"])

    metadata_json = json_util.dumps(metadata, ensure_ascii=False, indent=2)

    # Байты записываются без преобразования переводов строк Windows.
    files = {
        "article.html": row["html"].encode("utf-8"),
        "text.txt": row["text"].encode("utf-8"),
        "metadata.json": (metadata_json + "\n").encode("utf-8"),
        "raw.html": bytes(row["raw_body"]),
    }

    folder.mkdir(parents=True, exist_ok=True)

    for filename, content in files.items():
        (folder / filename).write_bytes(content)

    return folder


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)

    parser.add_argument(
        "--config",
        type=Path,
        default=ROOT / "configs" / "full.yaml",
        help="YAML с подключением к MongoDB; по умолчанию configs/full.yaml.",
    )

    selector = parser.add_mutually_exclusive_group(required=True)

    selector.add_argument("--url", type=article_url, help="URL сохранённой статьи.")

    selector.add_argument("--id", type=article_id, help="MongoDB _id документа.")

    args = parser.parse_args(argv)

    try:
        config = load_config(args.config)

        with MongoClient(
            config["db"]["uri"],
            serverSelectionTimeoutMS=3000,
            connectTimeoutMS=2000,
            socketTimeoutMS=10000,
        ) as client:
            collection = client[config["db"]["name"]].documents

            row = find_article(collection, url=args.url, object_id=args.id)

        if row is None:
            print("Статья не найдена среди сохранённых документов.", file=sys.stderr)

            return 3

        folder = export_article(row)

        print(f"ID: {row['_id']}")

        print(f"URL: {row['url']}")

        print(f"Заголовок: {row.get('title', '')}")

        print(f"Статус: {row.get('status', '')}; слов: {row.get('words', 0)}")

        print(f"Файлы: {folder}")

        return 0

    except (
        OSError,
        ValueError,
        KeyError,
        TypeError,
        yaml.YAMLError,
        PyMongoError,
    ) as exc:
        print(f"Ошибка: {exc}", file=sys.stderr)

        return 1


if __name__ == "__main__":
    sys.exit(main())
