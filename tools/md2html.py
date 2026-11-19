#!/usr/bin/env python3
"""Render a project Markdown doc into one self-contained, readable HTML page.

Usage: tools/md2html.py docs/FIRMWARE_ARCHITECTURE.md [out.html]
Stdlib only. Supports the subset our docs use: #/##/### headings, paragraphs,
tables, fenced code, one level of nested lists, `code`, **bold**.
"""
import html
import re
import sys
from pathlib import Path

CSS = """
:root{--bg:#f4f6f8;--surface:#fff;--fg:#17232e;--muted:#5b6b78;--line:#d8e0e6;
--accent:#0b6a76;--accent-soft:#e2eff1;--code-bg:#eef2f5;
--f-body:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,"Helvetica Neue",Arial,sans-serif;
--f-mono:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace}
@media (prefers-color-scheme:dark){:root:not([data-theme="light"]){--bg:#0f1820;--surface:#16222c;
--fg:#e1e9ef;--muted:#93a4b1;--line:#2a3a47;--accent:#57c2cd;--accent-soft:#17353b;--code-bg:#1d2b36;color-scheme:dark}}
:root[data-theme="dark"]{--bg:#0f1820;--surface:#16222c;--fg:#e1e9ef;--muted:#93a4b1;--line:#2a3a47;
--accent:#57c2cd;--accent-soft:#17353b;--code-bg:#1d2b36;color-scheme:dark}
*{box-sizing:border-box}
html{scroll-behavior:smooth}
body{margin:0;background:var(--bg);color:var(--fg);font:15.5px/1.6 var(--f-body);
padding:32px max(16px,env(safe-area-inset-right,0px)) 64px max(16px,env(safe-area-inset-left,0px))}
.wrap{max-width:1180px;margin:0 auto;display:grid;grid-template-columns:230px minmax(0,1fr);gap:44px}
nav{position:sticky;top:20px;align-self:start;max-height:calc(100vh - 40px);overflow:auto;font-size:13.5px}
nav .t{font-size:11.5px;letter-spacing:.07em;text-transform:uppercase;color:var(--muted);margin:0 0 8px 10px}
nav a{display:block;padding:5px 10px;border-radius:6px;color:var(--muted);text-decoration:none}
nav a:hover,nav a:focus-visible{background:var(--accent-soft);color:var(--fg);outline:none}
main{min-width:0;max-width:860px}
h1{font-size:30px;line-height:1.2;margin:0 0 12px;text-wrap:balance}
h2{font-size:21px;margin:44px 0 12px;padding-top:18px;border-top:1px solid var(--line);scroll-margin-top:16px;text-wrap:balance}
h3{font-size:16.5px;margin:26px 0 8px;scroll-margin-top:16px}
p{margin:0 0 12px;max-width:72ch}
ul,ol{margin:0 0 14px;padding-left:22px}
li{margin:3px 0}
li::marker{color:var(--accent)}
code{font-family:var(--f-mono);font-size:.87em;background:var(--code-bg);padding:1px 5px;border-radius:4px;overflow-wrap:anywhere}
pre{background:var(--surface);border:1px solid var(--line);border-radius:10px;padding:14px 16px;overflow-x:auto;margin:0 0 16px}
pre code{background:none;padding:0;font-size:13px;line-height:1.55;overflow-wrap:normal}
.tbl{overflow-x:auto;margin:0 0 18px;border:1px solid var(--line);border-radius:10px;background:var(--surface)}
table{border-collapse:collapse;width:100%;font-size:14px}
th,td{text-align:left;padding:8px 12px;border-bottom:1px solid var(--line);vertical-align:top}
th{font-size:12px;letter-spacing:.04em;text-transform:uppercase;color:var(--muted);font-weight:600;white-space:nowrap}
tr:last-child td{border-bottom:0}
td{font-variant-numeric:tabular-nums}
strong{font-weight:650}
.meta{color:var(--muted);font-size:13px;margin-top:40px}
@media (max-width:900px){.wrap{grid-template-columns:minmax(0,1fr);gap:0}nav{display:none}}
@media (prefers-reduced-motion:reduce){html{scroll-behavior:auto}}
"""


def inline(text):
    """Escape HTML, then apply `code` and **bold** outside code spans."""
    out, parts = [], re.split(r"(`[^`]*`)", text)
    for part in parts:
        if part.startswith("`") and part.endswith("`") and len(part) >= 2:
            out.append("<code>" + html.escape(part[1:-1]) + "</code>")
        else:
            esc = html.escape(part)
            esc = re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", esc)
            out.append(esc)
    return "".join(out)


def split_row(line):
    """Split a table row on | that are not inside `code`."""
    line = line.strip()
    if line.startswith("|"):
        line = line[1:]
    if line.endswith("|"):
        line = line[:-1]
    cells, cur, in_code = [], "", False
    for ch in line:
        if ch == "`":
            in_code = not in_code
        if ch == "|" and not in_code:
            cells.append(cur.strip())
            cur = ""
        else:
            cur += ch
    cells.append(cur.strip())
    return cells


def slug(text, used):
    base = re.sub(r"[^\w]+", "-", text.lower(), flags=re.UNICODE).strip("-") or "s"
    s, n = base, 2
    while s in used:
        s, n = f"{base}-{n}", n + 1
    used.add(s)
    return s


def render(md):
    lines = md.splitlines()
    body, toc, used = [], [], set()
    title = "Document"
    i, para = 0, []

    def flush_para():
        if para:
            body.append("<p>" + inline(" ".join(para)) + "</p>")
            para.clear()

    list_re = re.compile(r"^(\s*)([-*]|\d+\.)\s+(.*)$")
    while i < len(lines):
        line = lines[i]
        if line.startswith("```"):
            flush_para()
            code = []
            i += 1
            while i < len(lines) and not lines[i].startswith("```"):
                code.append(lines[i])
                i += 1
            body.append("<pre><code>" + html.escape("\n".join(code)) + "</code></pre>")
            i += 1
            continue
        m = re.match(r"^(#{1,3})\s+(.*)$", line)
        if m:
            flush_para()
            level, text = len(m.group(1)), m.group(2).strip()
            if level == 1:
                title = re.sub(r"`", "", text)
                body.append(f"<h1>{inline(text)}</h1>")
            else:
                sid = slug(text, used)
                body.append(f'<h{level} id="{sid}">{inline(text)}</h{level}>')
                if level == 2:
                    toc.append((sid, re.sub(r"`", "", text)))
            i += 1
            continue
        if line.strip().startswith("|") and i + 1 < len(lines) and re.match(r"^\s*\|[\s:|-]+\|\s*$", lines[i + 1]):
            flush_para()
            head = split_row(line)
            i += 2
            rows = []
            while i < len(lines) and lines[i].strip().startswith("|"):
                rows.append(split_row(lines[i]))
                i += 1
            t = ["<div class=\"tbl\"><table><thead><tr>"]
            t += [f"<th>{inline(c)}</th>" for c in head]
            t.append("</tr></thead><tbody>")
            for r in rows:
                r = (r + [""] * len(head))[: len(head)]
                t.append("<tr>" + "".join(f"<td>{inline(c)}</td>" for c in r) + "</tr>")
            t.append("</tbody></table></div>")
            body.append("".join(t))
            continue
        lm = list_re.match(line)
        if lm and not lm.group(1):
            flush_para()
            ordered = lm.group(2)[0].isdigit()
            tag = "ol" if ordered else "ul"
            items = []  # each item: [text, [nested texts]]
            while i < len(lines):
                cur = lines[i]
                m2 = list_re.match(cur)
                if m2 and not m2.group(1):
                    items.append([m2.group(3), []])
                elif m2 and m2.group(1) and items:
                    items[-1][1].append(m2.group(3))
                elif cur.startswith("  ") and cur.strip() and items:
                    if items[-1][1]:
                        items[-1][1][-1] += " " + cur.strip()
                    else:
                        items[-1][0] += " " + cur.strip()
                else:
                    break
                i += 1
            out = [f"<{tag}>"]
            for text, nested in items:
                out.append("<li>" + inline(text))
                if nested:
                    out.append("<ul>" + "".join(f"<li>{inline(n)}</li>" for n in nested) + "</ul>")
                out.append("</li>")
            out.append(f"</{tag}>")
            body.append("".join(out))
            continue
        if not line.strip():
            flush_para()
        else:
            para.append(line.strip())
        i += 1
    flush_para()
    return title, toc, "\n".join(body)


def main():
    src = Path(sys.argv[1])
    dst = Path(sys.argv[2]) if len(sys.argv) > 2 else src.with_suffix(".html")
    title, toc, body = render(src.read_text(encoding="utf-8"))
    nav = "".join(f'<a href="#{sid}">{html.escape(t)}</a>' for sid, t in toc)
    page = f"""<!doctype html>
<html lang="ru"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<title>{html.escape(title)}</title>
<style>{CSS}</style></head>
<body><div class="wrap">
<nav aria-label="Содержание"><div class="t">Содержание</div>{nav}</nav>
<main>{body}
<p class="meta">Собрано из <code>{html.escape(src.name)}</code> скриптом <code>tools/md2html.py</code>. Источник правды — Markdown-файл.</p>
</main></div></body></html>
"""
    dst.write_text(page, encoding="utf-8")
    print(f"wrote {dst} ({len(page)} bytes, {len(toc)} sections)")


if __name__ == "__main__":
    main()
