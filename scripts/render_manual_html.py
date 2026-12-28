#!/usr/bin/env python3
"""Render the bilingual (Chinese + English) 8-chapter NRL-ESP32 manual and
Web API reference into standalone offline HTML files:
  - docs/manual/NRL-ESP32-Manual.html     (Chinese)
  - docs/manual/NRL-ESP32-Manual.en.html  (English)

Uses Python standard library only. Inline SVG diagrams are embedded directly;
large board photos stay as relative links to keep HTML files lean (<100 KB).
"""
from __future__ import annotations

import html
import re
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
MANUAL_DIR = REPO / "docs" / "manual"
MANUAL_EN_DIR = MANUAL_DIR / "en"

SPECS = [
    dict(
        lang="zh-CN",
        title="NRL-ESP32 完整图文使用与专家手册 (v0.8.134)",
        toc_title="NRL-ESP32 手册目录",
        other_href="NRL-ESP32-Manual.en.html",
        other_label="Switch to English",
        cur_label="中文",
        mermaid_label="Mermaid 架构/流程图",
        out_path=MANUAL_DIR / "NRL-ESP32-Manual.html",
        sections=[
            ("overview", "总纲与快速导航", MANUAL_DIR / "README.md"),
            ("ch01", "第 1 章：硬件选型与引脚", MANUAL_DIR / "01-hardware-selection.md"),
            ("ch02", "第 2 章：刷机与 OTA", MANUAL_DIR / "02-flashing-and-ota.md"),
            ("ch03", "第 3 章：配网、多 Wi-Fi 与 4G", MANUAL_DIR / "03-quick-setup-network.md"),
            ("ch04", "第 4 章：NRL / DMR / FMO 三模式", MANUAL_DIR / "04-comm-modes.md"),
            ("ch05", "第 5 章：音频调校与电台接线", MANUAL_DIR / "05-audio-and-rf-wiring.md"),
            ("ch06", "第 6 章：APRS / 信令 / 媒体 / ESP-NOW", MANUAL_DIR / "06-aprs-signaling-media.md"),
            ("ch07", "第 7 章：带屏操作与 AT 指令", MANUAL_DIR / "07-screen-and-at-console.md"),
            ("ch08", "第 8 章：排障指南与二次开发", MANUAL_DIR / "08-troubleshooting-api.md"),
            ("api", "附录：第三方 Web API 参考", REPO / "docs" / "web-api.md"),
        ],
    ),
    dict(
        lang="en",
        title="NRL-ESP32 Complete Illustrated User & Expert Manual (v0.8.134)",
        toc_title="NRL-ESP32 Manual",
        other_href="NRL-ESP32-Manual.html",
        other_label="切换至中文",
        cur_label="English",
        mermaid_label="Mermaid Architecture / Flow Diagram",
        out_path=MANUAL_DIR / "NRL-ESP32-Manual.en.html",
        sections=[
            ("overview", "Overview & Quick Map", MANUAL_EN_DIR / "README.md"),
            ("ch01", "Ch. 1: Hardware & Pinouts", MANUAL_EN_DIR / "01-hardware-selection.md"),
            ("ch02", "Ch. 2: Flashing & Cloud OTA", MANUAL_EN_DIR / "02-flashing-and-ota.md"),
            ("ch03", "Ch. 3: Wi-Fi & 4G Cellular", MANUAL_EN_DIR / "03-quick-setup-network.md"),
            ("ch04", "Ch. 4: NRL / DMR / FMO Modes", MANUAL_EN_DIR / "04-comm-modes.md"),
            ("ch05", "Ch. 5: Audio DSP & Radio Wiring", MANUAL_EN_DIR / "05-audio-and-rf-wiring.md"),
            ("ch06", "Ch. 6: APRS / Signaling / Media", MANUAL_EN_DIR / "06-aprs-signaling-media.md"),
            ("ch07", "Ch. 7: Screen & AT Console", MANUAL_EN_DIR / "07-screen-and-at-console.md"),
            ("ch08", "Ch. 8: Troubleshooting & Dev", MANUAL_EN_DIR / "08-troubleshooting-api.md"),
            ("api", "Appendix: Third-Party Web API", REPO / "docs" / "web-api.en.md"),
        ],
    ),
]

LINK_MAP = {
    "README.md": "#overview",
    "01-hardware-selection.md": "#ch01",
    "02-flashing-and-ota.md": "#ch02",
    "03-quick-setup-network.md": "#ch03",
    "04-comm-modes.md": "#ch04",
    "05-audio-and-rf-wiring.md": "#ch05",
    "06-aprs-signaling-media.md": "#ch06",
    "07-screen-and-at-console.md": "#ch07",
    "08-troubleshooting-api.md": "#ch08",
    "../web-api.md": "#api",
    "../../web-api.en.md": "#api",
    "web-api.md": "#api",
    "web-api.en.md": "#api",
    "en/README.md": "NRL-ESP32-Manual.en.html",
    "../README.md": "NRL-ESP32-Manual.html",
}


def embed_image(src: str, base_dir: Path, out_dir: Path, alt: str = "") -> str:
    img_path = (base_dir / src).resolve()
    if not img_path.is_file():
        return f'<div class="img-missing">[Image: {html.escape(alt or src)}]</div>'
    if img_path.suffix.lower() == ".svg":
        svg = img_path.read_text(encoding="utf-8")
        return f'<figure class="svg-fig">{svg}<figcaption>{html.escape(alt)}</figcaption></figure>'
    try:
        rel_src = img_path.relative_to(out_dir.parent).as_posix()
        rel_src = "../" + rel_src
    except ValueError:
        rel_src = src.replace("\\", "/")
    return (
        f'<figure class="photo-fig"><img src="{html.escape(rel_src)}" '
        f'alt="{html.escape(alt)}" loading="lazy"><figcaption>{html.escape(alt)}</figcaption></figure>'
    )


def inline_md(text: str, base_dir: Path, out_dir: Path) -> str:
    code_tokens: list[str] = []

    def stash_code(m: re.Match) -> str:
        idx = len(code_tokens)
        code_tokens.append(f"<code>{html.escape(m.group(1))}</code>")
        return f"\x00CODE{idx}\x00"

    text = re.sub(r"`([^`]+)`", stash_code, text)

    img_tokens: list[str] = []

    def stash_img(m: re.Match) -> str:
        idx = len(img_tokens)
        img_tokens.append(embed_image(m.group(2), base_dir, out_dir, m.group(1)))
        return f"\x00IMG{idx}\x00"

    text = re.sub(r"!\[([^\]]*)\]\(([^)]+)\)", stash_img, text)

    link_tokens: list[str] = []

    def stash_link(m: re.Match) -> str:
        idx = len(link_tokens)
        label = html.escape(m.group(1))
        href = LINK_MAP.get(m.group(2), m.group(2))
        ext = ' target="_blank" rel="noopener"' if href.startswith("http") else ""
        link_tokens.append(f'<a href="{html.escape(href)}"{ext}>{label}</a>')
        return f"\x00LNK{idx}\x00"

    text = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", stash_link, text)

    text = html.escape(text)
    text = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", text)
    text = re.sub(r"\*([^*]+)\*", r"<em>\1</em>", text)

    for idx, val in enumerate(link_tokens):
        text = text.replace(f"\x00LNK{idx}\x00", val)
    for idx, val in enumerate(img_tokens):
        text = text.replace(f"\x00IMG{idx}\x00", val)
    for idx, val in enumerate(code_tokens):
        text = text.replace(f"\x00CODE{idx}\x00", val)
    return text


def md_to_html(md_text: str, base_dir: Path, out_dir: Path, mermaid_label: str) -> str:
    lines = md_text.splitlines()
    out: list[str] = []
    i = 0
    in_ul = False
    in_ol = False

    def close_lists() -> None:
        nonlocal in_ul, in_ol
        if in_ul:
            out.append("</ul>")
            in_ul = False
        if in_ol:
            out.append("</ol>")
            in_ol = False

    while i < len(lines):
        line = lines[i]
        stripped = line.strip()

        if stripped.startswith("[←") and (
            "返回总纲" in stripped or "下一章" in stripped or "Manual Index" in stripped or "Next:" in stripped
        ):
            i += 1
            continue

        if stripped.startswith('<div align="center">'):
            close_lists()
            gallery: list[str] = []
            i += 1
            while i < len(lines) and not lines[i].strip().startswith("</div>"):
                m = re.search(r'<img\s+src="([^"]+)"\s+alt="([^"]*)"', lines[i])
                if m:
                    gallery.append(embed_image(m.group(1), base_dir, out_dir, m.group(2)))
                i += 1
            if gallery:
                out.append('<div class="photo-grid">' + "".join(gallery) + "</div>")
            i += 1
            continue

        if stripped.startswith("```"):
            close_lists()
            lang = stripped[3:].strip().lower()
            code_lines: list[str] = []
            i += 1
            while i < len(lines) and not lines[i].strip().startswith("```"):
                code_lines.append(lines[i])
                i += 1
            code_body = "\n".join(code_lines)
            if lang == "mermaid":
                out.append(
                    f'<div class="mermaid-box"><div class="mermaid-tag">{html.escape(mermaid_label)}</div>'
                    f'<pre class="mermaid-src">{html.escape(code_body)}</pre></div>'
                )
            else:
                out.append(f'<pre class="code-block"><code>{html.escape(code_body)}</code></pre>')
            i += 1
            continue

        if not stripped:
            close_lists()
            i += 1
            continue

        if stripped == "---":
            close_lists()
            out.append("<hr>")
            i += 1
            continue

        hm = re.match(r"^(#{1,4})\s+(.+)$", stripped)
        if hm:
            close_lists()
            lvl = len(hm.group(1))
            out.append(f"<h{lvl}>{inline_md(hm.group(2), base_dir, out_dir)}</h{lvl}>")
            i += 1
            continue

        if stripped.startswith(">"):
            close_lists()
            bq_lines: list[str] = []
            while i < len(lines) and lines[i].strip().startswith(">"):
                bq_lines.append(lines[i].strip().lstrip(">").strip())
                i += 1
            out.append(
                "<blockquote>"
                + "<br>".join(inline_md(x, base_dir, out_dir) for x in bq_lines if x)
                + "</blockquote>"
            )
            continue

        if "|" in stripped and i + 1 < len(lines) and re.match(r"^\|?[\s:|-]+\|[\s:|-]*$", lines[i + 1].strip()):
            close_lists()
            headers = [c.strip() for c in stripped.strip("|").split("|")]
            i += 2
            rows: list[list[str]] = []
            while i < len(lines) and "|" in lines[i].strip():
                rows.append([c.strip() for c in lines[i].strip().strip("|").split("|")])
                i += 1
            tbl = ['<div class="tbl-wrap"><table><thead><tr>']
            tbl.extend(f"<th>{inline_md(h, base_dir, out_dir)}</th>" for h in headers)
            tbl.append("</tr></thead><tbody>")
            for r in rows:
                tbl.append("<tr>" + "".join(f"<td>{inline_md(c, base_dir, out_dir)}</td>" for c in r) + "</tr>")
            tbl.append("</tbody></table></div>")
            out.append("".join(tbl))
            continue

        um = re.match(r"^[-*]\s+(.+)$", stripped)
        if um:
            if in_ol:
                out.append("</ol>")
                in_ol = False
            if not in_ul:
                out.append("<ul>")
                in_ul = True
            out.append(f"<li>{inline_md(um.group(1), base_dir, out_dir)}</li>")
            i += 1
            continue

        om = re.match(r"^\d+\.\s+(.+)$", stripped)
        if om:
            if in_ul:
                out.append("</ul>")
                in_ul = False
            if not in_ol:
                out.append("<ol>")
                in_ol = True
            out.append(f"<li>{inline_md(om.group(1), base_dir, out_dir)}</li>")
            i += 1
            continue

        close_lists()
        out.append(f"<p>{inline_md(stripped, base_dir, out_dir)}</p>")
        i += 1

    close_lists()
    return "\n".join(out)


def render_one(spec: dict) -> None:
    out_path: Path = spec["out_path"]
    out_dir = out_path.parent
    nav_items: list[str] = []
    body_sections: list[str] = []
    for sec_id, label, path in spec["sections"]:
        nav_items.append(f'<a href="#{sec_id}">{html.escape(label)}</a>')
        rendered = md_to_html(path.read_text(encoding="utf-8"), path.parent, out_dir, spec["mermaid_label"])
        body_sections.append(f'<section class="chapter" id="{sec_id}">{rendered}</section>')

    doc = f"""<!doctype html>
<html lang="{spec['lang']}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>{html.escape(spec['title'])}</title>
<style>
:root {{
  --bg: #f8fafc; --surface: #ffffff; --surface2: #f1f5f9;
  --ink: #0f172a; --muted: #475569; --border: #e2e8f0;
  --accent: #0284c7; --accent-soft: #e0f2fe;
}}
@media (prefers-color-scheme: dark) {{
  :root {{
    --bg: #0b1120; --surface: #111827; --surface2: #1e293b;
    --ink: #f1f5f9; --muted: #94a3b8; --border: #273548;
    --accent: #38bdf8; --accent-soft: rgba(56,189,248,.14);
  }}
}}
* {{ box-sizing: border-box; }}
body {{ margin: 0; font-family: "Segoe UI","PingFang SC","Microsoft YaHei",system-ui,sans-serif; background: var(--bg); color: var(--ink); line-height: 1.65; }}
.layout {{ display: flex; min-height: 100vh; }}
.toc {{ width: 274px; flex-shrink: 0; position: sticky; top: 0; height: 100vh; overflow-y: auto; background: var(--surface); border-right: 1px solid var(--border); padding: 18px 14px; }}
.toc h2 {{ margin: 0 0 10px 10px; font-size: 15px; color: var(--accent); }}
.lang-bar {{ display: flex; align-items: center; justify-content: space-between; gap: 6px; padding: 6px 10px; margin-bottom: 12px; border-radius: 8px; background: var(--surface2); font-size: 12.5px; }}
.lang-bar strong {{ color: var(--ink); }}
.lang-bar a {{ padding: 2px 8px; border-radius: 6px; background: var(--accent-soft); color: var(--accent); text-decoration: none; font-weight: 600; }}
.toc > a {{ display: block; padding: 8px 10px; border-radius: 8px; color: var(--ink); text-decoration: none; font-size: 13.5px; margin-bottom: 3px; }}
.toc > a:hover {{ background: var(--accent-soft); color: var(--accent); }}
.main {{ flex: 1; max-width: 980px; margin: 0 auto; padding: 28px 34px 80px; min-width: 0; }}
.chapter {{ background: var(--surface); border: 1px solid var(--border); border-radius: 14px; padding: 26px 30px; margin-bottom: 24px; }}
h1 {{ margin-top: 0; font-size: 24px; border-bottom: 2px solid var(--accent-soft); padding-bottom: 10px; }}
h2 {{ margin-top: 26px; font-size: 18px; color: var(--accent); }}
h3 {{ margin-top: 18px; font-size: 15.5px; }}
p, li {{ font-size: 14.5px; }}
a {{ color: var(--accent); }}
code {{ font-family: Consolas,ui-monospace,monospace; font-size: .9em; background: var(--surface2); padding: 2px 5px; border-radius: 4px; }}
pre.code-block {{ background: #0f172a; color: #e2e8f0; padding: 14px 16px; border-radius: 10px; overflow-x: auto; font-size: 12.5px; line-height: 1.5; }}
pre.code-block code {{ background: none; padding: 0; color: inherit; }}
blockquote {{ margin: 14px 0; padding: 12px 16px; border-left: 4px solid var(--accent); background: var(--accent-soft); border-radius: 0 8px 8px 0; font-size: 13.5px; }}
.tbl-wrap {{ overflow-x: auto; margin: 14px 0; }}
table {{ width: 100%; border-collapse: collapse; font-size: 13.5px; }}
th, td {{ border: 1px solid var(--border); padding: 8px 10px; text-align: left; vertical-align: top; }}
th {{ background: var(--surface2); font-weight: 700; }}
figure.svg-fig {{ margin: 18px 0; text-align: center; }}
figure.svg-fig svg {{ max-width: 100%; height: auto; border-radius: 12px; }}
figure.photo-fig {{ margin: 0; text-align: center; }}
figure.photo-fig img {{ max-width: 100%; max-height: 240px; border-radius: 10px; border: 1px solid var(--border); object-fit: cover; }}
figcaption {{ margin-top: 6px; font-size: 12px; color: var(--muted); }}
.photo-grid {{ display: grid; grid-template-columns: repeat(auto-fit, minmax(200px, 1fr)); gap: 14px; margin: 16px 0; }}
.mermaid-box {{ margin: 16px 0; border: 1px dashed var(--border); border-radius: 10px; padding: 12px 14px; background: var(--surface2); }}
.mermaid-tag {{ font-size: 11px; font-weight: 700; color: var(--muted); text-transform: uppercase; margin-bottom: 6px; }}
.mermaid-src {{ margin: 0; font-family: Consolas,monospace; font-size: 12px; white-space: pre-wrap; color: var(--ink); }}
hr {{ border: none; border-top: 1px solid var(--border); margin: 20px 0; }}
@media (max-width: 860px) {{
  .layout {{ flex-direction: column; }}
  .toc {{ width: 100%; height: auto; position: static; border-right: none; border-bottom: 1px solid var(--border); display: flex; flex-wrap: wrap; gap: 4px; }}
  .toc h2, .lang-bar {{ width: 100%; }}
  .main {{ padding: 14px; }}
  .chapter {{ padding: 18px; }}
}}
</style>
</head>
<body>
<div class="layout">
  <nav class="toc">
    <h2>{html.escape(spec['toc_title'])}</h2>
    <div class="lang-bar"><strong>{html.escape(spec['cur_label'])}</strong><a href="{html.escape(spec['other_href'])}">{html.escape(spec['other_label'])}</a></div>
    {"".join(nav_items)}
  </nav>
  <main class="main">
    {"".join(body_sections)}
  </main>
</div>
</body>
</html>
"""
    out_path.write_text(doc, encoding="utf-8")
    print(f"[manual] wrote {out_path} ({len(doc)} bytes)")


def main() -> None:
    for spec in SPECS:
        render_one(spec)


if __name__ == "__main__":
    main()
