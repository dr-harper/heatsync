#!/usr/bin/env python3
"""
Smoke tests for preview/extract.py.

Run with `pytest preview/test_extract.py` or just `python -m unittest`.
We don't aim for exhaustive coverage — just enough to catch regressions
in the C-string concatenation parser and macro expansion that produce
preview/dist/*.html.

The tests deliberately work against the live source (no fixtures) so a
change to web_server.cpp that breaks extraction is caught immediately.
"""

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))

import extract  # type: ignore[import-not-found]  # noqa: E402


class ExtractConstTests(unittest.TestCase):
    """`extract_const(src, NAME)` reads a const char[] PROGMEM blob,
    walks raw-string + plain-string concatenation, and applies UI_HEAD /
    UI_BRAND_NAV / UI_BRAND_META / UI_SUBTABS macro expansion."""

    @classmethod
    def setUpClass(cls):
        # Reuse extract.py's own concatenated sources rather than
        # re-reading files here. Most page constants have moved out of
        # web_server.cpp into src/web/routes/*.cpp one at a time as the
        # "routes/ extraction discipline" (see CLAUDE.md) landed each
        # one; extract.WEB is the thing that's kept up to date on every
        # such move (it's what the real demo-site build depends on), so
        # pointing the tests at it instead of hand-duplicating the file
        # list here means a future extraction can't silently desync the
        # two again.
        cls.web    = extract.WEB
        cls.portal = extract.PORTAL
        cls.styles = extract.STYLES
        cls.demo   = extract.DEMO

    def test_dashboard_extracts_with_brand_mark(self):
        html = extract.extract_const(self.web, "DASHBOARD_HTML")
        self.assertIn("<!doctype html>", html.lower())
        self.assertIn("HeatSync", html)
        # The inline brand mark SVG should appear via UI_BRAND_NAV.
        self.assertIn("brand-mark", html)
        # Sticky two-row app bar is the only header.
        self.assertIn("app-bar", html)
        # The three top-level tabs are all there.
        self.assertIn(">Home</a>", html)
        self.assertIn(">Settings</a>", html)
        self.assertIn(">Engineer</a>", html)

    def test_login_omits_app_bar(self):
        html = extract.extract_const(self.web, "LOGIN_HTML")
        # Login uses UI_BRAND_META not UI_BRAND_NAV — no app-bar tabs.
        self.assertNotIn("app-bar-tabs", html)
        self.assertIn("login", html)
        self.assertIn("Sign in", html)

    def test_detail_pages_have_back_link(self):
        for name in ("HEATING_DETAIL_HTML", "HOT_WATER_DETAIL_HTML"):
            html = extract.extract_const(self.web, name)
            self.assertIn("back-link", html, f"{name} missing back-link")
            # Back arrow comes from the sprite, not a CSS rotation hack.
            self.assertIn("icons.svg#arrow-left", html)

    def test_engineer_pages_share_subtabs(self):
        # FSV_HTML used to be in this list; dropped in v0.8.11 (the reference
        # table moved to docs.heatsync — see ui_styles.h UI_SUBTABS).
        for name in ("DIAGNOSTICS_HTML", "SNIFFER_HTML"):
            html = extract.extract_const(self.web, name)
            self.assertIn("subtabs", html, f"{name} missing engineer sub-tabs")

    def test_portal_uses_meta_masthead(self):
        html = extract.extract_const(self.portal, "PORTAL_HTML")
        # Meta masthead = brand-mark + name + sub-label, no tabs.
        self.assertIn("brand-mark", html)
        self.assertIn("192.168.4.1", html)
        self.assertNotIn("app-bar-tabs", html)

    def test_css_and_sprite_extract(self):
        css = extract.extract_const(self.styles, "UI_BASE_CSS")
        self.assertIn(":root", css)
        self.assertIn("--accent:#22d3ee", css)  # cyan brand
        sprite = extract.extract_const(self.styles, "ICON_SPRITE_SVG")
        self.assertIn("<symbol id=\"power\"", sprite)
        self.assertIn("<symbol id=\"flame\"", sprite)
        self.assertIn("<symbol id=\"thermometer\"", sprite)

    def test_demo_js_present(self):
        js = extract.extract_const(self.demo, "UI_DEMO_JS")
        self.assertIn("(function()", js)
        # demo banner colour swapped from coral to cyan in the theme repaint.
        self.assertIn("#22d3ee", js)


class NoEmojiPolicyTests(unittest.TestCase):
    """All UI surfaces use Lucide SVG icons, not emoji. Regressions
    here usually mean a copy/paste from elsewhere snuck an emoji in.

    Comments-only emoji ARE allowed, so we only check strings inside
    R"H(...)H" raw blocks and concatenated C string literals."""

    EMOJI_RANGES = (
        (0x1F300, 0x1FAFF),
        (0x2600,  0x27BF),
        (0x1F100, 0x1F1FF),
    )

    def _has_emoji(self, s: str) -> bool:
        for ch in s:
            cp = ord(ch)
            for lo, hi in self.EMOJI_RANGES:
                if lo <= cp <= hi:
                    return True
        return False

    def test_extracted_pages_have_no_emoji(self):
        web = extract.WEB
        names = [
            "DASHBOARD_HTML", "LOGIN_HTML", "HEATING_DETAIL_HTML",
            "HOT_WATER_DETAIL_HTML", "DIAGNOSTICS_HTML",
            "CONFIG_LANDING_HTML", "CONFIG_DEVICE_HTML",
            "CONFIG_ENERGY_HTML", "CONFIG_HOME_ASSISTANT_HTML",
            "CONFIG_DATA_SOURCES_HTML",
            "SNIFFER_HTML", "SYSTEM_HTML", "UPDATE_HTML",
            "WIZARD_HTML", "BLE_HTML",
            # FSV_HTML dropped in v0.8.11 — see web_server.cpp handleFsvPage.
        ]
        for n in names:
            html = extract.extract_const(web, n)
            self.assertFalse(
                self._has_emoji(html),
                f"{n} contains an emoji — should use a Lucide SVG via <use href='/icons.svg#…'/>"
            )


class ServePyRoutesTests(unittest.TestCase):
    """serve.py's ROUTES table should mirror every device-side route
    the extract step writes a file for."""

    def test_routes_cover_extracted_pages(self):
        serve = (ROOT / "preview" / "serve.py").read_text()
        # All filenames that extract.py writes (from PAGES table).
        expected_files = {
            "index.html", "heating.html", "hot-water.html", "schedule.html",
            "login.html", "wizard.html", "config.html", "ble.html",
            "sniffer.html", "diagnostics.html", "system.html",
            "update.html", "portal.html", "style.css", "demo.js",
            "heatsync.js", "icons.svg",
            # fsv.html dropped in v0.8.11 — content lives on docs site.
        }
        for fname in expected_files:
            self.assertIn(
                f'"{fname}"', serve,
                f"serve.py ROUTES is missing {fname}"
            )


if __name__ == "__main__":
    unittest.main()
