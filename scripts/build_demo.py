#!/usr/bin/env python3
"""build_demo.py -- Assemble the static Amidala Live Web UI Demo (#355).

Builds a self-contained static directory (default: demo-dist/) from web/ and
scripts/demo/demo-mock.js, seeded directly from scripts/web_dev.py so mock state
cannot drift from the dev server. Never touches include/web_pages.h or firmware.

Usage:
    python3 scripts/build_demo.py [--out DIR]
    python3 scripts/build_demo.py --seed-only
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
WEB_DIR = os.path.join(REPO_ROOT, "web")
ASSETS_DIR = os.path.join(WEB_DIR, "assets")
DEMO_SRC_DIR = os.path.join(SCRIPT_DIR, "demo")

if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import embed_web  # noqa: E402
import web_dev    # noqa: E402

# Route aliases matching firmware src/wifi_ap.cpp URL handlers
ROUTE_ALIASES = [
    ("power-circuit.html", "power/circuit"),
    ("config/controllers.html", "config/buttons"),
    ("config/library.html", "config/gadgets"),
]

# Strict sandbox CSP: allows fonts if online, but locks connect-src to 'self'
# so XHR/fetch/WebSocket cannot reach real droids or foreign origins.
DEMO_CSP = (
    "default-src 'self'; "
    "script-src 'self' 'unsafe-inline'; "
    "style-src 'self' 'unsafe-inline' https://fonts.googleapis.com; "
    "font-src https://fonts.gstatic.com; "
    "img-src 'self' data: blob:; "
    "media-src 'self' blob:; "
    "connect-src 'self'"
)

_HEAD_RE = re.compile(r"(<head\b[^>]*>)", re.IGNORECASE)
_SCRIPT_BLOCK_RE = re.compile(r"(<script\b[^>]*>.*?</script>)", re.IGNORECASE | re.DOTALL)
_ASSET_ATTR_RE = re.compile(r'((?:href|src)\s*=\s*["\'])/assets/([^"\']+)(["\'])')
_STATIC_HREF_RE = re.compile(r'(href\s*=\s*["\'])(/[^"\']*)(["\'])')


def route_dir_for_page(rel_path: str) -> str:
    """Return directory path inside demo root for a web/ page."""
    if rel_path == "index.html":
        return ""
    if rel_path.endswith(".html"):
        return rel_path[:-5]
    return rel_path


def root_prefix_for_dir(route_dir: str) -> str:
    """Return relative prefix ('', '../', '../../') back to demo root."""
    clean = route_dir.strip("/")
    if not clean:
        return ""
    depth = len(clean.split("/"))
    return "../" * depth


def rewrite_static_href(raw_href: str, root_prefix: str) -> str:
    """Rewrite a root-relative page href ('/config/audio#sec') to relative form."""
    if not raw_href.startswith("/") or raw_href.startswith("//"):
        return raw_href
    if raw_href.startswith("/api/"):
        return raw_href
    if raw_href.startswith("/assets/"):
        return root_prefix + raw_href[1:]

    cut = len(raw_href)
    for sep in ("?", "#"):
        idx = raw_href.find(sep)
        if 0 <= idx < cut:
            cut = idx
    path_part = raw_href[:cut].strip("/")
    suffix = raw_href[cut:]
    if not path_part:
        return (root_prefix or "./") + suffix
    if path_part.endswith(".html"):
        path_part = path_part[:-5]
    return f"{root_prefix}{path_part}/{suffix}"


def _inline_svg_templates(html: str) -> str:
    """Inline <template data-svg="/assets/..."> blocks just like embed_web.py."""
    def replace_tpl(match: re.Match[str]) -> str:
        attrs, svg_rel = match.group(1), match.group(2)
        svg_path = os.path.join(ASSETS_DIR, svg_rel)
        with open(svg_path, "r", encoding="utf-8") as f:
            svg_text = f.read().strip()
        return f"<template{attrs}>{svg_text}</template>\n"

    return embed_web._SVG_TPL_RE.sub(replace_tpl, html)


def _rewrite_html_segment(segment: str, root_prefix: str) -> str:
    """Rewrite static asset and page href attributes outside inline script bodies."""
    segment = _ASSET_ATTR_RE.sub(
        lambda m: f"{m.group(1)}{root_prefix}assets/{m.group(2)}{m.group(3)}",
        segment,
    )
    segment = _STATIC_HREF_RE.sub(
        lambda m: f"{m.group(1)}{rewrite_static_href(m.group(2), root_prefix)}{m.group(3)}",
        segment,
    )
    return segment


def transform_page_html(html: str, route_dir: str) -> str:
    """Transform a web/*.html page into a subpath-safe static demo page."""
    root_prefix = root_prefix_for_dir(route_dir)

    # Inline SVG templates before script-block rewriting
    html = _inline_svg_templates(html)

    # Inject CSP + demo-seed.js + demo-mock.js right after <head> so all
    # page scripts initialize under the sandboxed API shim.
    head_inject = (
        "\n"
        f'<meta http-equiv="Content-Security-Policy" content="{DEMO_CSP}">\n'
        f'<script src="{root_prefix}assets/demo-seed.js"></script>\n'
        f'<script src="{root_prefix}assets/demo-mock.js" data-demo-root="{root_prefix}"></script>'
    )
    html, count = _HEAD_RE.subn(r"\1" + head_inject, html, count=1)
    if count != 1:
        raise ValueError(f"Expected <head> tag in page for route '{route_dir}'")

    # Split on <script>...</script> blocks: rewrite opening <script src="...">
    # tags while leaving inline JS string literals untouched (demo-mock.js
    # handles dynamic /api/... and /... clicks at runtime).
    parts = _SCRIPT_BLOCK_RE.split(html)
    out = []
    for idx, part in enumerate(parts):
        if idx % 2 == 0:
            out.append(_rewrite_html_segment(part, root_prefix))
        else:
            open_end = part.find(">")
            if open_end >= 0:
                open_tag = _rewrite_html_segment(part[: open_end + 1], root_prefix)
                out.append(open_tag + part[open_end + 1 :])
            else:
                out.append(part)
    return "".join(out)


def render_404_html() -> str:
    """Render a standalone 404 fallback page for demo hosts."""
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta http-equiv="Content-Security-Policy" content="{DEMO_CSP}">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Amidala Live Demo — Page Not Found</title>
<style>
  body {{
    margin: 0; min-height: 100vh; display: grid; place-items: center;
    background: #0d0e12; color: #e5e7eb;
    font-family: system-ui, -apple-system, sans-serif; padding: 24px;
  }}
  .card {{
    max-width: 440px; padding: 28px; border-radius: 12px;
    background: #16181f; border: 1px solid #2c313f; text-align: center;
  }}
  h1 {{ margin: 0 0 8px; font-size: 1.25rem; color: #cf6470; }}
  p {{ margin: 0 0 18px; color: #9aa0ad; font-size: .92rem; line-height: 1.5; }}
  a {{
    display: inline-block; padding: 10px 18px; border-radius: 8px;
    background: #cf6470; color: #fff; text-decoration: none; font-weight: 600;
  }}
</style>
</head>
<body>
  <div class="card">
    <h1>Demo Page Not Found</h1>
    <p>That route isn't part of the simulated Amidala V2 web interface.</p>
    <a href="./">Return to Demo Home</a>
  </div>
</body>
</html>
"""


def build_demo(out_dir: str) -> dict:
    """Build the complete static demo site into out_dir and return summary info."""
    out_dir = os.path.abspath(out_dir)
    if os.path.exists(out_dir):
        shutil.rmtree(out_dir)
    os.makedirs(out_dir, exist_ok=True)

    # 1. Copy runtime assets + demo-mock.js
    out_assets = os.path.join(out_dir, "assets")
    shutil.copytree(ASSETS_DIR, out_assets)
    shutil.copy2(
        os.path.join(DEMO_SRC_DIR, "demo-mock.js"),
        os.path.join(out_assets, "demo-mock.js"),
    )

    # 2. Emit demo-seed.js from scripts/web_dev.py (single source of truth)
    seed = web_dev.build_demo_seed()
    seed_js = "window.AMIDALA_DEMO_SEED = " + json.dumps(seed, separators=(",", ":")) + ";\n"
    with open(os.path.join(out_assets, "demo-seed.js"), "w", encoding="utf-8") as f:
        f.write(seed_js)

    # 3. Compile all firmware pages + route aliases as directory index.html files
    routes: list[tuple[str, str]] = [
        (rel_path, route_dir_for_page(rel_path)) for rel_path, _var in embed_web.PAGES
    ]
    routes.extend(ROUTE_ALIASES)

    built_files: list[str] = []
    for src_rel, route_dir in routes:
        src_path = os.path.join(WEB_DIR, src_rel)
        with open(src_path, "r", encoding="utf-8") as f:
            raw_html = f.read()
        transformed = transform_page_html(raw_html, route_dir)
        dest_dir = os.path.join(out_dir, route_dir) if route_dir else out_dir
        os.makedirs(dest_dir, exist_ok=True)
        dest_path = os.path.join(dest_dir, "index.html")
        with open(dest_path, "w", encoding="utf-8") as f:
            f.write(transformed)
        built_files.append(os.path.relpath(dest_path, out_dir))

    # 4. Write 404.html
    with open(os.path.join(out_dir, "404.html"), "w", encoding="utf-8") as f:
        f.write(render_404_html())

    return {
        "out_dir": out_dir,
        "page_count": len(built_files),
        "pages": built_files,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Build the static Amidala Live Web UI Demo")
    parser.add_argument(
        "--out",
        default=os.path.join(REPO_ROOT, "demo-dist"),
        help="Output directory for the built static demo (default: demo-dist/)",
    )
    parser.add_argument(
        "--seed-only",
        action="store_true",
        help="Print the V2 demo seed JSON to stdout and exit",
    )
    args = parser.parse_args()

    if args.seed_only:
        print(json.dumps(web_dev.build_demo_seed(), indent=2))
        return 0

    summary = build_demo(args.out)
    print(f"Built {summary['page_count']} demo pages in {summary['out_dir']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
