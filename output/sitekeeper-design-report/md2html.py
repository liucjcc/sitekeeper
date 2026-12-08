#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""organize 模式：把 organized_draft.md 转成单个完整 HTML（封面 + 目录 + 正文）。"""

import html
import os
import re

BASE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(BASE, "stage1", "organized_draft.md")
OUT = os.path.join(BASE, "stage2", "formatted-SiteKeeper软件设计报告.html")

lines = open(SRC, encoding="utf-8").read().split("\n")

blocks = []
i = 0
while i < len(lines):
    line = lines[i]
    if not line.strip():
        i += 1
        continue
    if line.startswith("```"):
        lang = line[3:].strip()
        i += 1
        buf = []
        while i < len(lines) and not lines[i].startswith("```"):
            buf.append(lines[i])
            i += 1
        i += 1
        blocks.append(("code", (lang, buf)))
        continue
    m = re.match(r"^(#{1,6})\s+(.*)$", line)
    if m:
        blocks.append(("h", (len(m.group(1)), m.group(2).strip())))
        i += 1
        continue
    if line.startswith("|"):
        rows = []
        while i < len(lines) and lines[i].startswith("|"):
            rows.append(lines[i])
            i += 1
        blocks.append(("table", rows))
        continue
    if re.match(r"^\s*-\s+", line):
        items = []
        while i < len(lines) and re.match(r"^\s*-\s+", lines[i]):
            items.append(re.sub(r"^\s*-\s+", "", lines[i]).strip())
            i += 1
        blocks.append(("ul", items))
        continue
    if re.match(r"^\d+\.\s+", line):
        items = []
        while i < len(lines) and re.match(r"^\d+\.\s+", lines[i]):
            items.append(re.sub(r"^\d+\.\s+", "", lines[i]).strip())
            i += 1
        blocks.append(("ol", items))
        continue
    buf = [line.strip()]
    i += 1
    while (i < len(lines) and lines[i].strip()
           and not lines[i].startswith(("```", "|", "#"))
           and not re.match(r"^\s*-\s+", lines[i])
           and not re.match(r"^\d+\.\s+", lines[i])):
        buf.append(lines[i].strip())
        i += 1
    blocks.append(("p", " ".join(buf)))


def inline(text):
    t = html.escape(text, quote=False)
    t = re.sub(r"`([^`]+)`", r"<code>\1</code>", t)
    t = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", t)
    return t


def split_row(row):
    cells = row.strip().strip("|").split("|")
    return [c.strip() for c in cells]


doc_title = "SiteKeeper 软件设计报告"
body = []
toc = []
sec_id = 0

for kind, payload in blocks:
    if kind == "h":
        level, text = payload
        if level == 1:
            doc_title = text
            continue
        tag = {2: "h1", 3: "h2", 4: "h3"}.get(level, "h3")
        sec_id += 1
        sid = "section-%d" % sec_id
        body.append('<%s id="%s">%s</%s>' % (tag, sid, inline(text), tag))
        if tag in ("h1", "h2"):
            toc.append((tag, sid, text))
        continue
    if kind == "p":
        body.append("<p>%s</p>" % inline(payload))
        continue
    if kind == "ul":
        body.append("<ul>" + "".join("<li>%s</li>" % inline(x) for x in payload) + "</ul>")
        continue
    if kind == "ol":
        body.append("<ol>" + "".join("<li>%s</li>" % inline(x) for x in payload) + "</ol>")
        continue
    if kind == "code":
        lang, buf = payload
        body.append('<pre class="code-block">%s</pre>' % html.escape("\n".join(buf), quote=False))
        continue
    if kind == "table":
        rows = [split_row(r) for r in payload]
        head = rows[0]
        data = [r for r in rows[2:] if not set("".join(r)) <= set("-: ")]
        out = ["<table>", "<thead><tr>"]
        out += ["<th>%s</th>" % inline(c) for c in head]
        out.append("</tr></thead><tbody>")
        for r in data:
            out.append("<tr>" + "".join("<td>%s</td>" % inline(c) for c in r) + "</tr>")
        out.append("</tbody></table>")
        body.append("".join(out))
        continue

toc_html = ['<nav class="doc-toc" aria-label="文档目录">',
            '<p class="toc-title">目录</p>',
            '<ol class="toc-list">']
prev = None
for tag, sid, text in toc:
    if tag == "h1":
        if prev == "h2":
            toc_html.append("</ol></li>")
        toc_html.append('<li><a href="#%s">%s</a>' % (sid, inline(text)))
        prev = "h1"
    else:
        if prev == "h1":
            toc_html.append("<ol>")
        toc_html.append('<li><a href="#%s">%s</a></li>' % (sid, inline(text)))
        prev = "h2"
if prev == "h2":
    toc_html.append("</ol></li>")
toc_html.append("</ol></nav>")

CSS = """
:root {
  --fs-cover-title: 26pt;
  --fs-cover-sub: 14pt;
  --fs-cover-meta: 11pt;
  --fs-h1: 16pt;
  --fs-h2: 14pt;
  --fs-h3: 12.5pt;
  --fs-body: 12pt;
  --fs-small: 10.5pt;
  --ff-body: "SimSun", "宋体", serif;
  --ff-heading: "SimHei", "黑体", sans-serif;
  --ff-mono: "Consolas", "Courier New", monospace;
  --color-primary: #1B4F72;
  --color-text: #212121;
  --color-muted: #5F6B76;
  --color-border: #C7D0D9;
  --color-table-head: #EAF1F7;
  --color-code-bg: #F5F7FA;
  --color-bg: #FFFFFF;
  --page-content-width: 15.6cm;
}
@page {
  margin: 2.5cm 2.5cm 2.5cm 2.5cm;
  @bottom-center { content: counter(page); }
}
@page cover {
  @top-left { content: none; }
  @top-center { content: none; }
  @top-right { content: none; }
  @bottom-left { content: none; }
  @bottom-center { content: none; }
  @bottom-right { content: none; }
}
section[role="cover"] { page: cover; }
body {
  max-width: var(--page-content-width);
  margin-left: auto;
  margin-right: auto;
  font-family: var(--ff-body);
  font-size: var(--fs-body);
  line-height: 1.6;
  color: var(--color-text);
  background-color: var(--color-bg);
}
p {
  font-family: var(--ff-body);
  font-size: var(--fs-body);
  line-height: 1.6;
  color: var(--color-text);
  text-align: justify;
  text-indent: 2em;
  margin: 0.5em 0;
}
h1 {
  font-family: var(--ff-heading);
  font-size: var(--fs-h1);
  font-weight: bold;
  color: var(--color-primary);
  text-align: left;
  margin: 1.6em 0 0.6em 0;
}
h2 {
  font-family: var(--ff-heading);
  font-size: var(--fs-h2);
  font-weight: bold;
  color: var(--color-primary);
  text-align: left;
  margin: 1.2em 0 0.5em 0;
}
h3 {
  font-family: var(--ff-heading);
  font-size: var(--fs-h3);
  font-weight: bold;
  color: var(--color-text);
  text-align: left;
  margin: 1em 0 0.4em 0;
}
ul, ol {
  margin: 0.5em 0 0.5em 0;
  padding-left: 1.6em;
}
li {
  font-family: var(--ff-body);
  font-size: var(--fs-body);
  line-height: 1.55;
  color: var(--color-text);
  text-align: justify;
  margin: 0.2em 0;
}
table {
  width: 100%;
  border-collapse: collapse;
  margin: 0.8em 0;
}
th {
  font-family: var(--ff-heading);
  font-size: var(--fs-small);
  font-weight: bold;
  color: var(--color-text);
  background-color: var(--color-table-head);
  border: 1px solid var(--color-border);
  padding: 4px 6px;
  text-align: left;
}
td {
  font-family: var(--ff-body);
  font-size: var(--fs-small);
  color: var(--color-text);
  border: 1px solid var(--color-border);
  padding: 4px 6px;
  text-align: left;
  vertical-align: top;
}
pre.code-block {
  font-family: var(--ff-mono);
  font-size: var(--fs-small);
  line-height: 1.45;
  color: var(--color-text);
  background-color: var(--color-code-bg);
  border: 1px solid var(--color-border);
  padding: 8px 10px;
  margin: 0.8em 0;
  white-space: pre-wrap;
  text-align: left;
}
code {
  font-family: var(--ff-mono);
  font-size: var(--fs-small);
  color: var(--color-text);
}
.cover-title {
  font-family: var(--ff-heading);
  font-size: var(--fs-cover-title);
  font-weight: bold;
  color: var(--color-primary);
  margin: 6cm 0 0.4cm 0;
}
.cover-subtitle {
  font-family: var(--ff-heading);
  font-size: var(--fs-cover-sub);
  color: var(--color-muted);
  margin: 0 0 1.6cm 0;
}
.cover-meta {
  font-family: var(--ff-body);
  font-size: var(--fs-cover-meta);
  color: var(--color-muted);
  margin: 0.2cm 0;
}
.toc-title {
  font-family: var(--ff-heading);
  font-size: var(--fs-h1);
  font-weight: bold;
  color: var(--color-primary);
  text-align: center;
  text-indent: 0;
  margin: 0 0 0.8em 0;
}
.toc-list, .toc-list ol, .toc-list ul { list-style: none; }
.toc-list { padding-left: 0; margin: 0; }
.toc-list li { margin: 0.25em 0; text-align: left; }
.toc-list ol { padding-left: 1.4em; }
.toc-list a { color: var(--color-text); text-decoration: none; }
"""

html_doc = """<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="docx-page-size" content="A4">
<title>%s</title>
<style>%s</style>
</head>
<body>
<section role="cover" class="cover">
<p class="cover-title" style="text-align: center">%s</p>
<p class="cover-subtitle" style="text-align: center">站房动环监控网关 · 模块设计汇总</p>
<p class="cover-meta" style="text-align: center">版本：v1.0 ｜ 日期：2026-12-09 ｜ 状态：与当前代码同步</p>
<p class="cover-meta" style="text-align: center">编制依据：docs 目录下各功能模块设计报告</p>
</section>
<section role="cover" class="cover">
%s
</section>
<section role="body" data-page-restart="1">
%s
</section>
</body>
</html>
""" % (html.escape(doc_title), CSS, html.escape(doc_title),
       "\n".join(toc_html), "\n".join(body))

os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "w", encoding="utf-8") as f:
    f.write(html_doc)

print("blocks=%d toc_entries=%d out=%s" % (len(blocks), len(toc), OUT))
