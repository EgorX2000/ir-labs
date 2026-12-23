"""Проверка описаний источников и отпечаток правил обработки документов."""

import hashlib
import json
import math
import re
from urllib.parse import urlsplit

import soupsieve


def string_list(settings, key):
    values = settings.get(key, [])

    if not isinstance(values, list) or any(
        not isinstance(value, str) or not value.strip() for value in values
    ):
        raise ValueError(f"{key} должен быть списком непустых строк")

    return values


def validate_patterns(settings, keys):
    for key in keys:
        for pattern in string_list(settings, key):
            try:
                re.compile(pattern)

            except re.error as exc:
                raise ValueError(
                    f"Некорректное регулярное выражение {key}: {exc}"
                ) from exc


def validate_selector(value, key):
    if not isinstance(value, str) or not value.strip():
        raise ValueError(f"{key} должен быть непустым CSS-селектором")

    try:
        soupsieve.compile(value)

    except soupsieve.SelectorSyntaxError as exc:
        raise ValueError(f"Некорректный CSS-селектор {key}: {exc}") from exc


def validate_source(source):
    if not isinstance(source, dict):
        raise ValueError("Описание источника должно быть словарём")

    name = source.get("name")

    if not isinstance(name, str) or not re.fullmatch(
        r"[A-Za-z0-9][A-Za-z0-9_-]*", name
    ):
        raise ValueError(
            "source.name: нужны латинские буквы, цифры, дефис или подчёркивание"
        )

    source.setdefault("enabled", True)

    if not isinstance(source["enabled"], bool):
        raise ValueError(f"{name}.enabled должен быть true или false")

    if "delay" in source and (
        not isinstance(source["delay"], (int, float))
        or isinstance(source["delay"], bool)
        or not math.isfinite(source["delay"])
        or source["delay"] < 0
    ):
        raise ValueError(f"{name}.delay должен быть конечным числом >= 0")

    if "max_depth" in source and (
        not isinstance(source["max_depth"], int)
        or isinstance(source["max_depth"], bool)
        or source["max_depth"] < 0
    ):
        raise ValueError(f"{name}.max_depth должен быть целым числом >= 0")

    if "label" in source and (
        not isinstance(source["label"], str) or not source["label"].strip()
    ):
        raise ValueError(f"{name}.label должен быть непустой строкой")

    hosts = string_list(source, "hosts")

    if not hosts:
        raise ValueError(f"{name}: нужен непустой список hosts")

    for host in hosts:
        parsed = urlsplit("https://" + host)

        if (
            not parsed.hostname
            or parsed.username
            or parsed.password
            or parsed.path
            or parsed.query
            or parsed.fragment
        ):
            raise ValueError(f"{name}.hosts: указывать хост без схемы и пути")

        parsed.port  # Проверяет корректность номера порта.

    source["hosts"] = [host.lower() for host in hosts]

    validate_patterns(
        source, ("article_patterns", "discovery_patterns", "exclude_patterns")
    )

    rewrites = source.get("url_rewrites", [])

    if not isinstance(rewrites, list):
        raise ValueError(f"{name}.url_rewrites должен быть списком")

    for rule in rewrites:
        if (
            not isinstance(rule, dict)
            or not isinstance(rule.get("pattern"), str)
            or not rule["pattern"]
            or not isinstance(rule.get("replacement"), str)
        ):
            raise ValueError("url_rewrites: нужны строки pattern и replacement")

        try:
            re.compile(rule["pattern"]).sub(rule["replacement"], "")

        except re.error as exc:
            raise ValueError(f"Некорректное правило url_rewrites: {exc}") from exc

    extraction = source.get("extraction")

    if not isinstance(extraction, dict):
        raise ValueError(f"{name}: нужна секция extraction с content_selector")

    validate_selector(extraction.get("content_selector"), "extraction.content_selector")

    validate_selector(
        extraction.get("title_selector", "h1"), "extraction.title_selector"
    )

    if extraction.get("date_selector") is not None:
        validate_selector(extraction["date_selector"], "extraction.date_selector")

    attribute = extraction.get("date_attribute", "content")

    if attribute is not None and (
        not isinstance(attribute, str) or not attribute.strip()
    ):
        raise ValueError("extraction.date_attribute должен быть строкой или null")

    for selector in string_list(extraction, "remove_selectors"):
        validate_selector(selector, "extraction.remove_selectors")

    string_list(extraction, "remove_headings")

    if "block_tags" in extraction:
        blocks = string_list(extraction, "block_tags")

        if not blocks or any(
            not re.fullmatch(r"[a-z][a-z0-9]*", tag) for tag in blocks
        ):
            raise ValueError(
                "extraction.block_tags: нужен непустой список имён HTML-тегов"
            )

    topic = source.get("topic", {})

    if not isinstance(topic, dict):
        raise ValueError(f"{name}.topic должен быть словарём")

    validate_patterns(topic, ("exclude_title_patterns", "exclude_url_patterns"))

    for key in ("probe_urls", "sample_urls"):
        for url in string_list(source, key):
            parsed = urlsplit(url)

            if parsed.scheme not in ("http", "https") or not parsed.hostname:
                raise ValueError(f"{name}.{key}: нужен абсолютный HTTP(S) URL")


def document_rules_hash(source, min_words):
    settings = {
        "extraction": source["extraction"],
        "topic": source.get("topic", {}),
        "min_words": min_words,
    }

    data = json.dumps(settings, ensure_ascii=False, sort_keys=True).encode("utf-8")

    return hashlib.sha256(data).hexdigest()
