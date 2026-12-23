"""Typeset the laboratory reports with the Lab 2 LaTeX layout."""

import argparse
from itertools import islice, takewhile
import os
from pathlib import Path
import re
import shutil
import subprocess


LAYOUT = Path(__file__).with_name("report_template.tex")
TOPICS = {3: "Токенизация", 4: "Стемминг", 5: "Закон Ципфа"}
HEADING = re.compile(r"(#{1,6}) (.+)")
IMAGE = re.compile(r"!\[(.*)\]\(([^)]+)\)")
LIST_ITEM = re.compile(r"(\d+\.|[-*]) (.+)")
INLINE = re.compile(r"`([^`\n]+)`|\*\*(.+?)\*\*|\[([^]]+)\]\(([^)]+)\)|(https?://\S+)")
ESCAPES = {
    "\\": r"\textbackslash{}", "{": r"\{", "}": r"\}", "&": r"\&",
    "%": r"\%", "$": r"\$", "#": r"\#", "_": r"\_",
    "~": r"\textasciitilde{}", "^": r"\textasciicircum{}",
    "\u00a0": "~", "\u202f": r"\,", "\u2011": r"\mbox{-}", "–": "--", "—": "---",
}


def escape(text, code=False):
    def convert(part):
        if len(part) > 30 and re.fullmatch("[0-9a-f]+", part):
            return r"\allowbreak{}".join(part[i:i + 8] for i in range(0, len(part), 8))
        return "".join(ESCAPES.get(char, char) +
                       (r"\allowbreak{}" if code and char in "/._-" else "")
                       for char in part)

    return "".join(convert(part) for part in re.split(r"(\b[0-9a-f]{31,}\b)", text))


def inline(text):
    result = []
    start = 0
    for match in INLINE.finditer(text):
        result.append(escape(text[start:match.start()]))
        code, bold, label, href, url = match.groups()
        if code:
            result.append(r"\texttt{" + escape(code, code=True) + "}")
        elif bold:
            result.append(r"\textbf{" + inline(bold) + "}")
        elif href:
            result.append(r"\href{" + href + "}{" + inline(label) + "}")
        else:
            address = url.rstrip(".,;)")
            result.append(r"\url{" + address + "}" + escape(url[len(address):]))
        start = match.end()
    result.append(escape(text[start:]))
    return "".join(result)


def table(lines):
    rows = [[cell.strip() for cell in line.strip("|").split("|")] for line in lines]
    columns = len(rows[0])
    if len(rows) < 3 or not all(len(row) == columns for row in rows):
        raise ValueError(f"Invalid Markdown table: {lines[0]}")
    if not all(re.fullmatch(r":?-+:?", cell) for cell in rows[1]):
        raise ValueError(f"Missing Markdown table separator: {lines[0]}")
    weights = {
        2: (0.42, 0.58), 3: (0.36, 0.34, 0.30),
        5: (0.34, 0.16, 0.18, 0.14, 0.18),
    }.get(columns, (1 / columns,) * columns)
    spec = "@{}" + "".join(f"P{{{w:.4f}\\ReportTableWidth}}" for w in weights) + "@{}"
    header = " & ".join(r"\textbf{" + inline(cell) + "}" for cell in rows[0]) + r" \\"
    return "\n".join([
        r"\begin{center}\small",
        rf"\setlength{{\ReportTableWidth}}{{\dimexpr\linewidth-{2 * (columns - 1)}\tabcolsep\relax}}",
        r"\begin{tabular}{" + spec + "}",
        r"\toprule", header, r"\midrule",
        *(" & ".join(inline(cell) for cell in row) + r" \\" for row in rows[2:]),
        r"\bottomrule",
        r"\end{tabular}\end{center}",
    ])


def blocks(lines, folder):
    result = []
    pos = 0
    while pos < len(lines):
        line = lines[pos].strip()
        pos += 1
        if not line or line == "<!-- pagebreak -->":
            continue
        if heading := HEADING.fullmatch(line):
            level, name = heading.groups()
            name = re.sub(r"^\d+\.\s+", "", name)
            command = "subsection" if len(level) > 2 else "section"
            if name.startswith("Приложение") or name == "Источники":
                command += "*"
            rest = islice(lines, pos, None)
            following = next((item.strip() for item in rest if item.strip()), "")
            table_rows = sum(1 for _ in takewhile(lambda item: item.lstrip().startswith("|"), rest)) \
                if following.startswith("|") else 0
            room = 10 if name == "Источники" else 4 + table_rows
            result.append(rf"\ReportKeep{{{room}}}")
            result.append(rf"\{command}{{{inline(name)}}}")
        elif figure := IMAGE.fullmatch(line):
            caption, path = figure.groups()
            if not (folder / path).is_file():
                raise FileNotFoundError(folder / path)
            result.append("\n".join([
                r"\begin{center}\begin{minipage}{.95\linewidth}\centering",
                rf'\XeTeXpicfile "{path}"\space width .95\linewidth',
                r"\par\smallskip{\small " + inline(caption) + "}",
                r"\end{minipage}\end{center}",
            ]))
        elif line.startswith("|"):
            rows = [line]
            while pos < len(lines) and lines[pos].lstrip().startswith("|"):
                rows.append(lines[pos].strip())
                pos += 1
            result.append(table(rows))
        elif line.startswith("\x60\x60\x60"):
            code_lines = []
            while pos < len(lines) and lines[pos].strip() != "\x60\x60\x60":
                code_lines.append(lines[pos])
                pos += 1
            if pos == len(lines):
                raise ValueError("Unclosed Markdown code block")
            pos += 1
            code = [r"\noindent\texttt{" + escape(command, code=True) + r"}\par"
                    for command in code_lines]
            result.append("\n".join([r"\begin{quote}\small\raggedright", *code, r"\end{quote}"]))
        elif item := LIST_ITEM.fullmatch(line):
            kind = "enumerate" if item[1][0].isdigit() else "itemize"
            items = [r"\item " + inline(item[2])]
            while pos < len(lines) and (item := LIST_ITEM.fullmatch(lines[pos].strip())):
                items.append(r"\item " + inline(item[2]))
                pos += 1
            result.append("\n".join([r"\begin{" + kind + "}", *items, r"\end{" + kind + "}"]))
        elif line.startswith("Материалы:") and "lesson-04/" in line:
            references = re.split(r"\s+(?=Задание:|Описание алгоритма:|Эталонные пары:)", line)
            result.append("\n".join([
                r"\ReportKeep{10}", r"\section*{Источники}", r"\begin{enumerate}",
                *(r"\item " + inline(ref) for ref in references), r"\end{enumerate}",
            ]))
        else:
            paragraph = [line]
            while pos < len(lines) and lines[pos].strip() and not lines[pos].lstrip().startswith(
                    ("#", "<!--", "|", "![", "\x60\x60\x60")) and not LIST_ITEM.fullmatch(lines[pos].strip()):
                paragraph.append(lines[pos].strip())
                pos += 1
            result.append(inline(" ".join(paragraph)))
    return "\n\n".join(result)


def write_tex(markdown, number, variant=""):
    lines = markdown.read_text(encoding="utf-8").splitlines()
    first = next(i for i, line in enumerate(lines) if line.startswith("## "))
    body = lines[first:]
    title = rf"\begin{{center}}\bfseries Лабораторная работа № {number} «{TOPICS[number]}»\end{{center}}"
    if variant:
        title += "\n" + r"\begin{center}\small " + escape(variant) + r"\end{center}"
    content = [LAYOUT.read_text(encoding="utf-8").replace("@NUMBER@", str(number)), title]
    task_heading = re.sub(r"^## (?:\d+\.\s*)?", "", body[0])
    if task_heading.startswith("Задание"):
        start = next(i for i in range(1, len(body)) if body[i].strip())
        while start < len(body) and body[start].strip() == "<!-- pagebreak -->":
            start += 1
        end = next((i for i in range(start + 1, len(body)) if not body[i].strip()), len(body))
        content.extend([r"\noindent " + blocks(body[start:end], markdown.parent), r"\newpage"])
        body = body[end:]
        if "и метод" in task_heading:
            body.insert(0, "## Описание")
        elif "исходные данные" in task_heading:
            body.insert(0, "## Исходные данные")
    content.extend([blocks(body, markdown.parent), r"\end{document}", ""])
    tex = markdown.with_suffix(".tex")
    tex.write_text("\n\n".join(content), encoding="utf-8")
    return tex


def compile_pdf(tex, output_dir=None, keep_log=False):
    tex = tex.resolve()
    root = Path(__file__).resolve().parents[2]
    crawler = root / "lab02-robot"
    executable = shutil.which("tectonic")
    bundled = crawler / "tools/tectonic/tectonic.exe"
    if not executable and bundled.is_file():
        executable = str(bundled)
    if not executable:
        raise FileNotFoundError("Tectonic is required to compile the report")
    output_dir = Path(output_dir or tex.parent).resolve()
    output_dir.mkdir(parents=True, exist_ok=True)
    environment = os.environ.copy()
    cache = crawler / "tmp/tectonic-cache"
    command = [executable, "--outdir", str(output_dir)]
    if cache.is_dir():
        environment.setdefault("TECTONIC_CACHE_DIR", str(cache))
        command.append("--only-cached")
    if keep_log:
        command.append("--keep-logs")
    subprocess.run([*command, tex.name], cwd=tex.parent, env=environment, check=True)
    return output_dir / tex.with_suffix(".pdf").name


def render_report(markdown, number, variant=""):
    return compile_pdf(write_tex(Path(markdown), number, variant))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tex", type=Path, help="Path to an editable report.tex")
    args = parser.parse_args()
    compile_pdf(args.tex)
