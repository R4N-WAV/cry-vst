#!/usr/bin/env python3
"""Render one audit report: reports/<Name>.md -> pdf/<file>.pdf (via headless Chromium).

usage: build_pdf.py <report.md> <out.pdf>
The markdown may start with a front-matter block:
---
title: ...
subtitle: ...
status: PARTIAL | COMPLETE
---
Image paths are relative to the markdown file. Graphviz blocks ```dot ... ``` are rendered to SVG inline.
"""
import base64, html, os, re, subprocess, sys, json, mimetypes
import markdown

CSS = r"""
@page { size: A4; margin: 16mm 14mm 16mm 14mm; }
html { font-family: 'DejaVu Sans', Arial, sans-serif; font-size: 9.6pt; color: #1b1b1b; line-height: 1.38; }
body { margin: 0; }
h1 { font-size: 19pt; margin: 0 0 4pt 0; color: #111; }
h2 { font-size: 13.5pt; margin: 16pt 0 5pt 0; padding-bottom: 2pt; border-bottom: 1.5pt solid #7a1f1f; color: #5a1212; break-after: avoid; }
h3 { font-size: 11pt; margin: 11pt 0 4pt 0; color: #222; break-after: avoid; }
h4 { font-size: 10pt; margin: 8pt 0 3pt 0; break-after: avoid; }
p { margin: 3pt 0 5pt 0; }
ul, ol { margin: 2pt 0 5pt 0; padding-left: 16pt; }
li { margin: 1pt 0; }
code { font-family: 'DejaVu Sans Mono', monospace; font-size: 8.2pt; background: #f2efe9; padding: 0 2pt; border-radius: 2pt; overflow-wrap: anywhere; }
pre { background: #f4f2ee; border: 0.5pt solid #ddd; padding: 5pt; font-size: 7.6pt; white-space: pre-wrap; overflow-wrap: anywhere; break-inside: avoid; }
pre code { background: none; padding: 0; }
table { border-collapse: collapse; width: 100%; margin: 4pt 0 8pt 0; font-size: 8.1pt; table-layout: auto; }
th, td { border: 0.5pt solid #bbb; padding: 2.5pt 4pt; vertical-align: top; text-align: left; overflow-wrap: break-word; hyphens: auto; }
td:first-child, th:first-child { min-width: 17mm; }
td code { overflow-wrap: anywhere; }
th { background: #efe6e2; font-weight: bold; }
tr { break-inside: avoid; }
img { max-width: 100%; }
figure { margin: 6pt 0 10pt 0; text-align: center; break-inside: avoid; }
figure img, figure svg { max-width: 100%; max-height: 225mm; border: 0.5pt solid #ccc; }
figcaption { font-size: 8pt; color: #444; margin-top: 3pt; text-align: left; }
.cover { border: 1.2pt solid #7a1f1f; padding: 10pt 12pt; margin-bottom: 8pt; }
.status { display: inline-block; font-weight: bold; padding: 1pt 6pt; border-radius: 3pt; color: #fff; background: #a05a00; font-size: 9pt; }
.status.COMPLETE { background: #2c6e2c; }
.sub { color: #555; font-size: 10pt; margin-bottom: 4pt; }
.pagebreak { break-before: page; }
blockquote { border-left: 3pt solid #c9a35b; margin: 5pt 0; padding: 2pt 8pt; background: #fbf7ee; }
.dot { break-inside: avoid; text-align:center; }
.dot svg { max-width: 100%; max-height: 235mm; height: auto; }
.foot { font-size: 7.5pt; color: #777; }
"""

def _wrap_labels(src, width=46):
    import textwrap
    def w(m):
        parts = m.group(1).split("\\n")
        out = []
        for part in parts:
            out += textwrap.wrap(part, width) or [""]
        return 'label="' + "\\n".join(out) + '"'
    src = re.sub(r'label="([^"]*)"', w, src)
    return re.sub(r'"#([0-9a-fA-F])([0-9a-fA-F])([0-9a-fA-F])"', r'"#\1\1\2\2\3\3"', src)

def render_dot(src):
    src = _wrap_labels(src)
    svg = subprocess.run(["dot", "-Tsvg"], input=src.encode(), capture_output=True, check=True).stdout.decode()
    svg = svg[svg.find("<svg"):]
    # make it scale to the page width
    svg = re.sub(r'<svg width="[^"]+" height="[^"]+"', '<svg style="width:100%;max-height:235mm;height:auto"', svg, count=1)
    return f'<div class="dot">{svg}</div>'

def main(md_path, pdf_path):
    base = os.path.dirname(os.path.abspath(md_path))
    text = open(md_path, encoding="utf-8").read()
    meta = {}
    if text.startswith("---\n"):
        end = text.index("\n---\n", 4)
        for line in text[4:end].splitlines():
            if ":" in line:
                k, v = line.split(":", 1); meta[k.strip()] = v.strip()
        text = text[end + 5:]
    # markdown needs a blank line before a list that follows a paragraph line
    lines = text.split("\n"); fixed = []; infence = False
    for ln in lines:
        if ln.startswith("```"): infence = not infence
        if not infence and re.match(r"^(\s*[-*] |\s*\d+\. )", ln) and fixed and fixed[-1].strip() and not re.match(r"^(\s*[-*] |\s*\d+\. |\|)", fixed[-1]):
            fixed.append("")
        fixed.append(ln)
    text = "\n".join(fixed)
    # graphviz blocks
    dots = []
    def dot_sub(m):
        dots.append(render_dot(m.group(1)))
        return f"\n\nDOTBLOCK{len(dots)-1}\n\n"
    text = re.sub(r"```dot\n(.*?)\n```", dot_sub, text, flags=re.S)
    body = markdown.markdown(text, extensions=["tables", "fenced_code", "sane_lists", "attr_list", "md_in_html"])
    for i, d in enumerate(dots):
        body = body.replace(f"<p>DOTBLOCK{i}</p>", d)
    # inline images as data URIs so the PDF never depends on the file layout
    def img_sub(m):
        src = m.group(2)
        p = src if os.path.isabs(src) else os.path.join(base, src)
        if not os.path.exists(p):
            raise SystemExit(f"missing image: {p}")
        mime = mimetypes.guess_type(p)[0] or "image/png"
        data = base64.b64encode(open(p, "rb").read()).decode()
        return f'{m.group(1)}data:{mime};base64,{data}{m.group(3)}'
    body = re.sub(r'(<img[^>]*src=")([^"]+)(")', img_sub, body)
    status = meta.get("status", "PARTIAL")
    head = f"""<div class="cover"><h1>{html.escape(meta.get('title',''))}</h1>
<div class="sub">{html.escape(meta.get('subtitle',''))}</div>
<span class="status {status.split()[0]}">{html.escape(status)}</span></div>"""
    doc = f"<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'><title>{html.escape(meta.get('title',''))}</title><style>{CSS}</style></head><body>{head}{body}</body></html>"
    html_path = pdf_path[:-4] + ".html"
    os.makedirs(os.path.dirname(os.path.abspath(pdf_path)), exist_ok=True)
    open(html_path, "w", encoding="utf-8").write(doc)
    footer = meta.get("footer", meta.get("title", ""))
    js = f"""
const {{ chromium }} = require('playwright');
(async () => {{
  const b = await chromium.launch(); const p = await b.newPage();
  await p.goto('file://{os.path.abspath(html_path)}', {{ waitUntil: 'load' }});
  await p.pdf({{ path: '{os.path.abspath(pdf_path)}', format: 'A4', printBackground: true,
    displayHeaderFooter: true, headerTemplate: '<div></div>',
    footerTemplate: '<div style="font-size:7px;color:#777;width:100%;padding:0 14mm;display:flex;justify-content:space-between"><span>{html.escape(footer)}</span><span>page <span class=pageNumber></span> / <span class=totalPages></span></span></div>',
    margin: {{ top: '14mm', bottom: '16mm', left: '13mm', right: '13mm' }} }});
  await b.close();
}})();"""
    subprocess.run(["node", "-e", js], check=True, cwd="/tmp")
    os.remove(html_path)
    print("wrote", pdf_path)

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
