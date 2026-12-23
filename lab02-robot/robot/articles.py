"""Извлечение основного текста по правилам источника из YAML."""

import re
from bs4 import BeautifulSoup

WORD = re.compile(r"[^\W\d_]+(?:[-'’][^\W\d_]+)*", re.UNICODE)

EXTRACTION_REVISION = 4

DEFAULT_BLOCK_TAGS = (
    "p",
    "h2",
    "h3",
    "h4",
    "li",
    "blockquote",
    "figcaption",
    "td",
    "th",
)


def extract(source, html):
    rules = source["extraction"]

    soup = BeautifulSoup(html, "html.parser")

    main = soup.select_one(rules["content_selector"])

    if main is None:
        raise ValueError("Не найден основной текст статьи")

    removed_headings = {text.casefold() for text in rules.get("remove_headings", [])}

    if removed_headings:
        for heading in main.find_all(["h2", "h3"]):
            if heading.get_text(" ", strip=True).casefold() in removed_headings:
                following = heading.find_next_sibling()

                if following is not None and following.name == "ul":
                    following.decompose()

                heading.decompose()

    selectors = ["script, style, noscript, iframe, form, nav, aside, button"]

    selectors.extend(rules.get("remove_selectors", []))

    for tag in main.select(", ".join(selectors)):
        tag.decompose()

    blocks = tuple(rules.get("block_tags", DEFAULT_BLOCK_TAGS))

    parts = []

    for item in main.find_all(blocks):
        parent = item.find_parent(blocks)

        # Статья может целиком лежать во внешней ячейке таблицы.
        # Пропускаем только вложенные блоки внутри выделенного текста статьи.
        if parent is not None and parent is not main and main in parent.parents:
            continue

        line = re.sub(r"\s+", " ", item.get_text(" ", strip=True)).strip()

        if line:
            parts.append(line)

    text = "\n\n".join(parts).strip()

    if not text:
        raise ValueError("Основной текст пуст")

    title = soup.select_one(rules.get("title_selector", "h1"))

    date_selector = rules.get(
        "date_selector",
        'meta[property="article:published_time"], [itemprop="datePublished"][content]',
    )

    date = soup.select_one(date_selector) if date_selector else None

    attribute = rules.get("date_attribute", "content")

    published = (
        (date.get(attribute) if attribute else date.get_text(" ", strip=True))
        if date is not None
        else None
    )

    return {
        "title": title.get_text(" ", strip=True) if title else "",
        "text": text,
        "words": len(WORD.findall(text)),
        "published": published,
    }
