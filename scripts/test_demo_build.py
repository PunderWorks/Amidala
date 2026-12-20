#!/usr/bin/env python3
"""Tests for scripts/build_demo.py (#355 Live Web UI Demo)."""

from __future__ import annotations

import os
import re
import sys
import tempfile
import unittest

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import build_demo  # noqa: E402
import embed_web   # noqa: E402
import web_dev     # noqa: E402

_SCRIPT_BLOCK_RE = re.compile(r"<script\b[^>]*>.*?</script>", re.IGNORECASE | re.DOTALL)
_ATTR_URL_RE = re.compile(r'(?:href|src)\s*=\s*["\']([^"\']+)["\']')


class TestDemoBuild(unittest.TestCase):
    def test_build_outputs_all_pages_assets_and_valid_relative_links(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            summary = build_demo.build_demo(tmp)
            expected_count = len(embed_web.PAGES) + len(build_demo.ROUTE_ALIASES)
            self.assertEqual(summary["page_count"], expected_count)

            # Required demo assets + controller SVGs exist
            for rel_asset in (
                "assets/demo-mock.js",
                "assets/demo-seed.js",
                "assets/common.css",
                "assets/edit.js",
                "assets/controllers/snips-top.svg",
                "assets/controllers/gamepad-top.svg",
                "assets/controllers/frsky-top.svg",
                "assets/controllers/xbee-top.svg",
            ):
                self.assertTrue(
                    os.path.isfile(os.path.join(tmp, rel_asset)),
                    f"Missing built asset: {rel_asset}",
                )

            self.assertTrue(os.path.isfile(os.path.join(tmp, "404.html")))

            # Every expected route directory has index.html and valid relative links
            for page_rel in summary["pages"]:
                html_path = os.path.join(tmp, page_rel)
                self.assertTrue(os.path.isfile(html_path), f"Missing page {page_rel}")
                with open(html_path, "r", encoding="utf-8") as f:
                    html = f.read()

                self.assertIn('http-equiv="Content-Security-Policy"', html, page_rel)
                self.assertIn("assets/demo-seed.js", html, page_rel)
                self.assertIn("assets/demo-mock.js", html, page_rel)
                self.assertIn("data-demo-root=", html, page_rel)
                self.assertNotIn("data-svg=", html, f"Un-inlined SVG template in {page_rel}")
                self.assertNotIn("amidala.local", html, f"Live device host leaked in {page_rel}")

                # Check static HTML attributes (outside inline <script> bodies) resolve cleanly
                html_no_js = _SCRIPT_BLOCK_RE.sub(
                    lambda m: m.group(0)[: m.group(0).find(">") + 1] + "</script>",
                    html,
                )
                page_dir = os.path.dirname(html_path)
                for url in _ATTR_URL_RE.findall(html_no_js):
                    if url.startswith(("https://", "http://", "data:", "blob:", "#", "/api/")):
                        continue
                    self.assertFalse(
                        url.startswith("/"),
                        f"Unrewritten root-relative URL '{url}' in {page_rel}",
                    )
                    clean = url.split("#", 1)[0].split("?", 1)[0]
                    target = os.path.normpath(os.path.join(page_dir, clean))
                    if os.path.isdir(target):
                        target = os.path.join(target, "index.html")
                    self.assertTrue(
                        os.path.isfile(target),
                        f"Broken relative link '{url}' -> '{target}' in {page_rel}",
                    )

            # Root index and alias routes exist
            for expected_route in (
                "index.html",
                "droid-control/index.html",
                "config/controllers/index.html",
                "config/buttons/index.html",
                "config/library/index.html",
                "config/gadgets/index.html",
                "power-circuit/index.html",
                "power/circuit/index.html",
            ):
                self.assertTrue(
                    os.path.isfile(os.path.join(tmp, expected_route)),
                    f"Missing expected route {expected_route}",
                )

    def test_demo_seed_version_matches_version_h(self) -> None:
        with open(os.path.join(REPO_ROOT, "include", "version.h"), encoding="utf-8") as f:
            header = f.read()
        parts = []
        for name in ("MAJOR", "MINOR", "PATCH"):
            m = re.search(rf"#define\s+FIRMWARE_{name}\s+(\d+)", header)
            self.assertIsNotNone(m, f"Missing FIRMWARE_{name}")
            parts.append(m.group(1))
        expected = ".".join(parts)

        self.assertEqual(web_dev.read_firmware_version(), expected)
        self.assertEqual(web_dev.build_demo_seed()["info"]["version"], expected)
        with tempfile.TemporaryDirectory() as tmp:
            build_demo.build_demo(tmp)
            with open(os.path.join(tmp, "assets", "demo-seed.js"), encoding="utf-8") as f:
                seed_js = f.read()
            self.assertIn(f'"version":"{expected}"', seed_js)
            self.assertNotIn('"version":"1.3"', seed_js)


if __name__ == "__main__":
    unittest.main()
