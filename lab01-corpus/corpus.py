"""
Usage: python corpus.py prepare | collect --limit 6 | stats
Downloading articles via curl
"""
from __future__ import annotations

import argparse
from collections import Counter
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import random
import re
import subprocess
import time
from urllib.parse import urlparse

from bs4 import BeautifulSoup

ROOT = Path(__file__).resolve().parent
DATA = ROOT / "data"
RAW = DATA / "raw"
TEXT = DATA / "text"
META = DATA / "meta"
RESULTS = ROOT / "results"
OLD = ROOT / "inputs"
WORD = re.compile(r"[^\W\d_]+(?:[-'’][^\W\d_]+)*", re.UNICODE)
IXBT_EXAMPLES = [
    "https://www.ixbt.com/platform/gigabyte-x870e-aorus-pro-x3d-ice-review.html",
    "https://www.ixbt.com/mobilepc/gigabyte-aorus-16x-2024-asg-review.html",
]
OC_EXAMPLES = [
    "https://overclockers.ru/lab/show/143398/obzor-multiscenarnogo-noutbuka-gigabyte-aero-x16-4wh",
    "https://overclockers.ru/lab/show/143376/obzor-i-testirovanie-materinskoj-platy-msi-b850mpower",
]
ICHIP_EXAMPLES = [
    "https://ichip.ru/obzory/periferiya/obzor-bambu-lab-a2l-971432",
    "https://ichip.ru/obzory/kompyutery-i-noutbuki/obzor-noutbuka-iru-strato-15alid5-945922",
]
SOURCES = ("ixbt", "overclockers", "ichip")


def word_count(text: str) -> int:
    return len(WORD.findall(text))


def clean_text(element) -> str:
    """Preserve paragraph boundaries while dropping non-article elements."""
    for tag in element.select("script, style, noscript, iframe, form, nav, aside, button, .post-page__comments, [id^=publication-comments], .article-content__tags, .article-content__author"):
        tag.decompose()
    parts = []
    for item in element.descendants:
        if getattr(item, "name", None) in ("p", "h2", "h3", "h4", "li", "blockquote", "figcaption", "td", "th"):
            if item.find_parent(["p", "h2", "h3", "h4", "li", "blockquote", "figcaption", "td", "th"]) is not None:
                continue
            line = " ".join(item.stripped_strings)
            line = re.sub(r"\s+", " ", line).strip()
            if line:
                parts.append(line)
    return "\n\n".join(parts).strip() + ("\n" if parts else "")


def extract(source: str, html: str) -> dict:
    soup = BeautifulSoup(html, "html.parser")
    if source == "ixbt":
        main = soup.select_one(
            "div[id^=publication-]:not([id^=publication-comments])")
        title = soup.select_one("h1")
        date = soup.select_one(
            'meta[property="article:published_time"], [itemprop="datePublished"][content]')
        published = date.get("content") if date else None
    elif source == "overclockers":
        main = soup.select_one('[itemprop="articleBody"]')
        title = soup.select_one("h1")
        date = soup.select_one(
            'meta[property="article:published_time"], [itemprop="datePublished"][content]')
        published = date.get("content") if date else None
    elif source == "ichip":
        main = soup.select_one(
            '.article-content__body[itemprop="articleBody"]')
        title = soup.select_one("h1")
        date = soup.select_one(
            'meta[property="article:published_time"], [itemprop="datePublished"][content]')
        published = date.get("content") if date else None
    else:
        raise ValueError(source)
    if main is None:
        raise ValueError("article_block_missing")
    if source == "ichip":
        main = main.select_one(":scope > .article-content__container") or main
    elif source == "overclockers":
        for heading in main.find_all(["h2", "h3"]):
            if heading.get_text(" ", strip=True).lower() == "оглавление":
                following = heading.find_next_sibling()
                if following is not None and following.name == "ul":
                    following.decompose()
                heading.decompose()
    body = clean_text(main)
    return {"title": title.get_text(" ", strip=True) if title else "", "published": published,
            "text": body, "words": word_count(body)}


def prepare() -> None:
    """Fixed candidate list from previously saved catalogues and sitemaps."""
    ixbt = IXBT_EXAMPLES[:]
    soup = BeautifulSoup((OLD / "ixbt-list.html").read_bytes(), "html.parser")
    for a in soup.select('a[href^="https://www.ixbt.com/"]'):
        url = a["href"].split("?", 1)[0].split("#", 1)[0]
        path = urlparse(url).path
        if path.endswith(".html") and not path.startswith(("/home/", "/car/")):
            ixbt.append(url)
    oc = OC_EXAMPLES[:]
    for filename in ("oc-list.html", "oc-1.html", "oc-2.html"):
        path = OLD / filename
        if not path.exists():
            continue
        soup = BeautifulSoup(path.read_bytes(), "html.parser")
        for a in soup.select('a[href*="/lab/show/"]'):
            url = a["href"].split("?", 1)[0].split("#", 1)[0]
            if url.startswith("/lab/show/"):
                url = "https://overclockers.ru" + url
            if url.startswith("https://overclockers.ru/lab/show/"):
                oc.append(url)
    urls = json.loads((OLD / "ichip-urls.json").read_text(encoding="utf-8"))
    cats = ("/obzory/kompyutery-i-noutbuki/", "/obzory/komplektuyushchie/",
            "/obzory/smartfony-i-planshety/", "/obzory/periferiya/",
            "/obzory/aksessuary/", "/obzory/tv-i-audio/")
    options = sorted({u.split("?", 1)[0].split("#", 1)[0] for u in urls
                      if any(c in u for c in cats)})
    ichip = ICHIP_EXAMPLES + \
        random.Random(20260924).sample(options, min(100, len(options)))
    manifest = [{"source": source, "url": u} for source, urls in
                (("ixbt", ixbt), ("overclockers", oc), ("ichip", ichip))
                for u in dict.fromkeys(urls)]
    RESULTS.mkdir(parents=True, exist_ok=True)
    (RESULTS / "manifest.json").write_text(json.dumps(manifest,
                                                      ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(dict(Counter(x["source"]
          for x in manifest)), ensure_ascii=False))


def download(url: str, timeout: int = 30) -> bytes:
    """Verified TLS using Windows curl; raw HTTP response body."""
    proc = subprocess.run(["curl.exe", "--fail", "--location", "--silent", "--show-error",
                           "--max-time", str(timeout), "--user-agent", "Mozilla/5.0", url],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=timeout + 5, check=False)
    if proc.returncode:
        raise RuntimeError(proc.stderr.decode(
            "utf-8", "replace").strip()[:180])
    return proc.stdout


def collect(limit: int, min_words: int, pause: float):
    manifest = json.loads(
        (RESULTS / "manifest.json").read_text(encoding="utf-8"))
    for p in (RAW, TEXT, META):
        p.mkdir(parents=True, exist_ok=True)
    counts = Counter()
    known_hashes = {}
    for old_path in META.glob("*.json"):
        old = json.loads(old_path.read_text(encoding="utf-8"))
        if old.get("source") in SOURCES and old.get("sha256_text"):
            known_hashes.setdefault(old["sha256_text"], old["id"])
    for source in SOURCES:
        rows = [x for x in manifest if x["source"] == source][:limit]
        for row in rows:
            url = row["url"]
            docid = hashlib.sha256(url.encode("utf-8")).hexdigest()[:16]
            meta_path = META / (docid + ".json")
            if meta_path.exists():
                old = json.loads(meta_path.read_text(encoding="utf-8"))
                if old.get("representation") == "http_response" and old.get("min_words") == min_words:
                    counts[(source, "already_checked")] += 1
                    continue
            base = {"source": source, "url": url, "id": docid,
                    "retrieved_at": datetime.now(timezone.utc).isoformat(timespec="seconds"),
                    "representation": "http_response", "method": "curl", "min_words": min_words}
            try:
                raw = download(url)
                (RAW / (docid + ".html")).write_bytes(raw)
                result = extract(source, raw)
                body = result.pop("text")
                (TEXT / (docid + ".txt")).write_bytes(body.encode("utf-8"))
                base.update(result)
                digest = hashlib.sha256(body.encode("utf-8")).hexdigest()
                status = "duplicate" if digest in known_hashes and known_hashes[digest] != docid else (
                    "accepted" if result["words"] >= min_words else "short")
                known_hashes.setdefault(digest, docid)
                base.update({"raw_bytes": len(raw), "text_bytes": len(body.encode("utf-8")),
                             "chars": len(body), "sha256_text": digest, "status": status})
            except Exception as exc:
                base.update({"status": "error", "error": str(exc)[:200]})
            meta_path.write_text(json.dumps(
                base, ensure_ascii=False, indent=2), encoding="utf-8")
            counts[(source, base["status"])] += 1
            print(json.dumps({"source": source, "status": base["status"], "words": base.get(
                "words"), "id": docid}, ensure_ascii=False), flush=True)
            time.sleep(pause)
    print(json.dumps({f"{a}:{b}": n for (a, b),
          n in counts.items()}, ensure_ascii=False))


def reextract(min_words: int = 1000) -> None:
    """Refresh extracted texts and metadata from locally saved raw responses."""
    hashes = {}
    for path in sorted(META.glob("*.json")):
        meta = json.loads(path.read_text(encoding="utf-8"))
        if meta.get("source") not in SOURCES or meta.get("representation") != "http_response":
            continue
        raw_path = RAW / (meta["id"] + ".html")
        if not raw_path.exists():
            continue
        raw = raw_path.read_bytes()
        result = extract(meta["source"], raw)
        body = result.pop("text")
        (TEXT / (meta["id"] + ".txt")).write_bytes(body.encode("utf-8"))
        digest = hashlib.sha256(body.encode("utf-8")).hexdigest()
        meta.update(result)
        meta.update({"raw_bytes": len(raw), "text_bytes": len(body.encode("utf-8")),
                     "chars": len(body), "sha256_text": digest, "min_words": min_words,
                     "status": "duplicate" if digest in hashes and hashes[digest] != meta["id"]
                     else "accepted" if result["words"] >= min_words else "short"})
        hashes.setdefault(digest, meta["id"])
        path.write_text(json.dumps(meta, ensure_ascii=False,
                        indent=2), encoding="utf-8")
    print("reextracted saved HTTP responses")


def stats():
    records = [json.loads(p.read_text(encoding="utf-8"))
               for p in META.glob("*.json")] if META.exists() else []
    manifest_path = RESULTS / "manifest.json"
    if manifest_path.exists():
        allowed = {x["url"] for x in json.loads(
            manifest_path.read_text(encoding="utf-8"))}
        records = [x for x in records if x["url"] in allowed and x.get(
            "source") in SOURCES and x.get("representation") == "http_response"]
    result = {"measured_at": datetime.now(timezone.utc).isoformat(timespec="seconds"),
              "representation": "http_response", "working_min_words": 1000, "sources": {}}
    for source in (*SOURCES, "all"):
        rows = records if source == "all" else [
            x for x in records if x["source"] == source]
        saved = [x for x in rows if "raw_bytes" in x]
        accepted = [x for x in saved if x["status"] == "accepted"]
        lengths = sorted(x["words"] for x in saved)
        bins = {"under_1000": sum(n < 1000 for n in lengths),
                "1000_1999": sum(1000 <= n < 2000 for n in lengths),
                "2000_4999": sum(2000 <= n < 5000 for n in lengths),
                "5000_plus": sum(n >= 5000 for n in lengths)}

        def avg(key): return round(
            sum(x[key] for x in saved)/len(saved), 1) if saved else None
        result["sources"][source] = {"attempted": len(rows), "saved": len(saved), "accepted": len(accepted),
                                     "status": dict(Counter(x["status"] for x in rows)), "raw_bytes": sum(x["raw_bytes"] for x in saved),
                                     "text_bytes": sum(x["text_bytes"] for x in saved), "mean_raw_bytes": avg("raw_bytes"),
                                     "mean_text_bytes": avg("text_bytes"), "mean_words": avg("words"),
                                     "min_words": lengths[0] if lengths else None, "max_words": lengths[-1] if lengths else None,
                                     "word_bins": bins,
                                     "unique_text_hashes": len(set(x["sha256_text"] for x in saved))}
    RESULTS.mkdir(parents=True, exist_ok=True)
    (RESULTS / "stats.json").write_text(json.dumps(result,
                                                   ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(result, ensure_ascii=False))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("prepare")
    c = sub.add_parser("collect")
    c.add_argument("--limit", type=int, default=6, help="per source")
    c.add_argument("--min-words", type=int, default=1000)
    c.add_argument("--pause", type=float, default=2.0)
    sub.add_parser("stats")
    sub.add_parser("reextract")
    args = parser.parse_args()
    if args.command == "prepare":
        prepare()
    elif args.command == "collect":
        collect(args.limit, args.min_words, args.pause)
    elif args.command == "reextract":
        reextract()
    else:
        stats()
