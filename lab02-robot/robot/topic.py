"""Проверка тематики по регулярным выражениям из конфига источника."""

import re


def in_topic(title, url, source):
    rules = source.get("topic", {})

    excluded_title = any(
        re.search(pattern, title, re.I)
        for pattern in rules.get("exclude_title_patterns", [])
    )

    excluded_url = any(
        re.search(pattern, url, re.I)
        for pattern in rules.get("exclude_url_patterns", [])
    )

    return not (excluded_title or excluded_url)
