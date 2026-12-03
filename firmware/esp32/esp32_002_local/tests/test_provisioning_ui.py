#!/usr/bin/env python3
"""Static contract checks for the embedded provisioning UI and nonce CSP."""
from html.parser import HTMLParser
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
PAGE = ROOT / "main" / "provisioning.html"
PORTAL = ROOT / "main" / "provision_portal.c"


class PageAudit(HTMLParser):
    def __init__(self):
        super().__init__()
        self.sections = []
        self.current = None
        self.heading = False
        self.in_form = False
        self.identity_in_form = None
        self.identity_tag = None
        self.inline_style_nonce = None
        self.inline_script_nonce = None
        self.external_assets = []
        self.inline_handlers = []
        self.style_attributes = []

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag == "form":
            self.in_form = True
        elif tag == "section" and attrs.get("data-step-panel"):
            self.current = {"title": "", "inputs": []}
            self.sections.append(self.current)
        elif tag == "h2":
            self.heading = True
        elif tag == "style":
            self.inline_style_nonce = attrs.get("nonce")
        elif tag == "script":
            self.inline_script_nonce = attrs.get("nonce")
            if attrs.get("src"):
                self.external_assets.append(attrs["src"])
        if attrs.get("id") == "identity":
            self.identity_in_form = self.in_form
            self.identity_tag = tag
        if tag == "input" and self.current is not None:
            self.current["inputs"].append(attrs.get("id"))
        if tag == "link" and attrs.get("href"):
            self.external_assets.append(attrs["href"])
        if tag == "img" and attrs.get("src"):
            self.external_assets.append(attrs["src"])
        for name, value in attrs.items():
            if name.lower().startswith("on"):
                self.inline_handlers.append(name)
            if name.lower() == "style":
                self.style_attributes.append(value)

    def handle_endtag(self, tag):
        if tag == "section" and self.current is not None:
            self.current = None
        elif tag == "h2":
            self.heading = False
        elif tag == "form":
            self.in_form = False

    def handle_data(self, data):
        if self.heading and self.current is not None:
            self.current["title"] += data


class ProvisioningUiTests(unittest.TestCase):
    def test_three_step_responsive_embedded_page(self):
        html = PAGE.read_text(encoding="utf-8")
        parser = PageAudit()
        parser.feed(html)
        self.assertEqual(
            [item["title"] for item in parser.sections],
            ["1 · Wi-Fi 网络", "2 · 服务器连接", "3 · 分层验证与保存"],
        )
        self.assertEqual(
            [item["inputs"] for item in parser.sections],
            [["ssid", "password"], ["origin", "site", "access_key"], []],
        )
        self.assertEqual(parser.identity_tag, "pre")
        self.assertFalse(parser.identity_in_form)
        self.assertEqual(parser.inline_style_nonce, "{{CSRF}}")
        self.assertEqual(parser.inline_script_nonce, "{{CSRF}}")
        self.assertFalse(parser.external_assets)
        self.assertFalse(parser.inline_handlers)
        self.assertFalse(parser.style_attributes)
        self.assertIn("@media(max-width:620px)", html)
        self.assertIn("@media(max-width:390px)", html)
        self.assertIn("@media(prefers-reduced-motion:reduce)", html)
        self.assertIn("textContent", html)
        self.assertNotIn("innerHTML", html)
        self.assertNotIn("localStorage", html)
        self.assertNotIn("sessionStorage", html)
        self.assertNotIn("serviceWorker", html)
        for route in ("/api/status", "/api/scan", "/api/verify", "/api/rescan", "/api/cancel"):
            self.assertIn(route, html)
        self.assertIn("not_tested_protocol_has_no_side_effect_free_probe", html)
        self.assertIn("id==='site-binding'?{label:'未验证',tone:'warning'}", html)
        self.assertIn("HTTP 202", html)
        self.assertIn("identity_ready", html)
        self.assertIn("credentials:'omit'", html)
        self.assertIn("cache:'no-store'", html)

        self.assertIn("font:16px/1.55 -apple-system,BlinkMacSystemFont", html)
        self.assertIn("--accent:#0071e3", html)
        self.assertIn("border-radius:22px", html)
        self.assertIn("@keyframes step-enter-forward", html)
        self.assertIn("@keyframes step-leave-forward", html)
        self.assertIn("@keyframes step-enter-backward", html)
        self.assertIn("id=\"wizard-stage\"", html)
        self.assertIn("transitionBusy", html)
        self.assertIn("incoming.addEventListener('animationend',finish)", html)
        self.assertIn("outgoing.setAttribute('inert','')", html)
        self.assertIn("reducedMotion?'auto':'smooth'", html)

    def test_csp_allows_only_nonce_authorized_inline_style(self):
        source = PORTAL.read_text(encoding="utf-8")
        self.assertIn("script-src 'nonce-%s'; style-src 'nonce-%s'; connect-src 'self';", source)
        self.assertIn("code, reason, type, (unsigned)len, p.token, p.token,", source)
        self.assertNotIn("unsafe-inline", source)


if __name__ == "__main__":
    unittest.main(verbosity=2)
