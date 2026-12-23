"""Только чтение принятых статей из MongoDB; никаких выгрузок и миграций."""

from contextlib import contextmanager
from dataclasses import dataclass
from hashlib import sha256
from pathlib import Path
import struct

from pymongo import MongoClient
import yaml


DEFAULT_CONFIG = Path(__file__).resolve().parents[2] / "lab02-robot/configs/full.yaml"
FILTER = {"status": "accepted"}
PROJECTION = {"_id": 1, "url": 1, "source": 1, "title": 1, "text": 1}


@dataclass(frozen=True)
class DatabaseConfig:
    uri: str
    name: str


def load_config(path):
    try:
        content = yaml.safe_load(Path(path).read_text(encoding="utf-8"))
    except (OSError, UnicodeError, yaml.YAMLError) as error:
        raise ValueError(f"Не удалось прочитать YAML-конфиг: {error}") from error

    section = content.get("db") if isinstance(content, dict) else None

    if not isinstance(section, dict):
        raise ValueError("В конфиге отсутствует секция db")

    for field in ("uri", "name"):
        if not isinstance(section.get(field), str) or not section[field].strip():
            raise ValueError(f"В конфиге требуется непустая строка db.{field}")

    return DatabaseConfig(section["uri"], section["name"])


@contextmanager
def open_documents(config, limit=0, batch_size=32):
    """Закрыть клиент и курсор даже при ошибке или досрочном выходе."""
    if limit < 0 or batch_size < 1:
        raise ValueError("limit должен быть >= 0, batch_size >= 1")

    with MongoClient(config.uri, serverSelectionTimeoutMS=5000,
                     connectTimeoutMS=5000, socketTimeoutMS=60000,
                     appname="MAI-IR-tokenization-readonly") as client:
        cursor = (client[config.name].documents
                  .find(dict(FILTER), dict(PROJECTION))
                  .sort("_id", 1)
                  .batch_size(batch_size))

        if limit:
            cursor = cursor.limit(limit)

        try:
            yield cursor
        finally:
            cursor.close()


class CorpusDigest:
    """SHA-256 по потоку [u64 длина ID][ID][u64 длина текста][текст].

    Длины — число UTF-8-байт, u64 — big endian. Хешируется действительно
    прочитанный текст, а не поле sha256_text из БД.
    """

    def __init__(self):
        self._hash = sha256()

    def update(self, document_id, text_bytes):
        identifier = str(document_id).encode("utf-8")

        for value in (identifier, text_bytes):
            self._hash.update(struct.pack(">Q", len(value)))
            self._hash.update(value)

    def hexdigest(self):
        return self._hash.hexdigest()
