"""Таблица прогресса из MongoDB, без запуска робота и изменения данных."""

import argparse
from collections import Counter
from datetime import datetime, timedelta, timezone
import math
import sys
import time

from pymongo import MongoClient
from pymongo.errors import PyMongoError

from robot.crawler import load_config
from robot.paths import ROOT


def snapshot(database, sources):
    documents = Counter()

    document_groups = database.documents.aggregate(
        [
            {"$match": {"source": {"$in": sources}}},
            {
                "$group": {
                    "_id": {"source": "$source", "status": "$status"},
                    "count": {"$sum": 1},
                }
            },
        ]
    )

    for group in document_groups:
        key = group["_id"]

        documents[key["source"], key["status"]] = group["count"]

    queue = Counter()

    queue_groups = database.queue.aggregate(
        [
            {"$match": {"source": {"$in": sources}}},
            {
                "$group": {
                    "_id": {
                        "source": "$source",
                        "kind": "$kind",
                        "status": "$status",
                    },
                    "count": {"$sum": 1},
                }
            },
        ]
    )

    for group in queue_groups:
        key = group["_id"]

        queue[key["source"], key["kind"], key["status"]] = group["count"]

    rows = []

    for source in sources:
        saved = sum(count for (name, _),
                    count in documents.items() if name == source)

        discovery_done = sum(
            queue[source, kind, "done"] for kind in ("catalog", "sitemap")
        )

        discovery_pending = sum(
            queue[source, kind, "pending"] for kind in ("catalog", "sitemap")
        )

        retries = sum(
            count
            for (name, _, status), count in queue.items()
            if name == source and status == "retry"
        )

        failed = sum(
            count
            for (name, _, status), count in queue.items()
            if name == source and status == "failed"
        )

        rows.append(
            [
                source,
                saved,
                documents[source, "accepted"],
                queue[source, "article", "pending"],
                discovery_done,
                discovery_pending,
                retries,
                failed,
            ]
        )

    running = list(
        database.queue.find(
            {"source": {"$in": sources}, "status": "running"},
            {"_id": 0, "source": 1, "kind": 1, "url": 1},
        ).limit(10)
    )

    return rows, running


def show(rows, running, target, clear=False):
    if clear:
        print("\033[2J\033[H", end="")

    moscow = timezone(timedelta(hours=3), "МСК")

    print(f"Обновлено: {datetime.now(moscow):%d.%m.%Y %H:%M:%S %Z}")

    headers = [
        "Источник",
        "Сохранено",
        "Принято",
        "Статей ждут",
        "Кат. готово",
        "Кат. ждут",
        "Повторы",
        "Ошибки",
    ]

    totals = ["Всего"] + [sum(row[index] for row in rows)
                          for index in range(1, 8)]

    table = [headers] + rows + [totals]

    widths = [max(len(str(row[index])) for row in table) for index in range(8)]

    for row_number, row in enumerate(table):
        if row_number in (1, len(table) - 1):
            print("  ".join("-" * width for width in widths))

        cells = [
            (
                str(value).ljust(widths[index])
                if index == 0
                else str(value).rjust(widths[index])
            )
            for index, value in enumerate(row)
        ]

        print("  ".join(cells))

    if target:
        print(f"Статей принято: {totals[2]} / {target}")

    if running:
        print("\nСейчас выполняется:")

        for task in running:
            print(f"  {task['source']} [{task['kind']}]: {task['url']}")
    else:
        print("\nСейчас нет заданий со статусом running.")

    sys.stdout.flush()


def main():
    parser = argparse.ArgumentParser(description=__doc__)

    parser.add_argument("config", nargs="?",
                        default=str(ROOT / "configs/full.yaml"))

    parser.add_argument(
        "--watch", type=float, metavar="СЕКУНДЫ", help="Обновлять таблицу с интервалом"
    )

    args = parser.parse_args()

    if args.watch is not None and (not math.isfinite(args.watch) or args.watch <= 0):
        parser.error("Интервал --watch должен быть больше нуля")

    try:
        config = load_config(args.config)

        sources = [source["name"] for source in config["sources"]]

        with MongoClient(
            config["db"]["uri"],
            serverSelectionTimeoutMS=300000,
            connectTimeoutMS=300000,
            socketTimeoutMS=1000000,
        ) as client:
            database = client[config["db"]["name"]]

            while True:
                rows, running = snapshot(database, sources)

                show(
                    rows,
                    running,
                    config["logic"]["target_accepted_total"],
                    clear=args.watch is not None and sys.stdout.isatty(),
                )

                if args.watch is None:
                    return 0

                time.sleep(args.watch)

    except KeyboardInterrupt:
        # print("\nПросмотр остановлен. Работа робота продолжается.")

        return 0

    except (OSError, ValueError, KeyError, PyMongoError) as error:
        print(f"Не удалось получить статистику: {error}", file=sys.stderr)

        return 1


if __name__ == "__main__":
    sys.exit(main())
