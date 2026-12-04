#!/usr/bin/env python3
"""Static contract checks for approved five-page embedded onboarding."""
from html.parser import HTMLParser
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
PAGE = ROOT / "main" / "provisioning.html"
PORTAL = ROOT / "main" / "provision_portal.c"
CONTROLLER = ROOT / "main" / "wifi_provisioning.c"


class PageAudit(HTMLParser):
    def __init__(self):
        super().__init__()
        self.panels = []
        self.ids = []
        self.nonces = {}
        self.bad = []
        self.identity = None

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag == "section" and attrs.get("data-panel"):
            self.panels.append(attrs["data-panel"])
        if attrs.get("id"):
            self.ids.append(attrs["id"])
        if attrs.get("id") == "identity":
            self.identity = tag
        if tag in ("style", "script"):
            self.nonces[tag] = attrs.get("nonce")
        if tag in ("script", "img") and attrs.get("src") or tag == "link" and attrs.get("href"):
            self.bad.append("external asset")
        self.bad.extend(k for k in attrs if k.startswith("on") or k == "style")


class ProvisioningUiTests(unittest.TestCase):
    def test_five_page_nonce_and_real_transport(self):
        html = PAGE.read_text(encoding="utf-8")
        parser = PageAudit()
        parser.feed(html)
        self.assertEqual(parser.panels, ["1", "2", "3", "4", "5"])
        self.assertEqual(len(parser.ids), len(set(parser.ids)))
        self.assertEqual(parser.identity, "pre")
        self.assertEqual(parser.nonces, {"style": "{{CSRF}}", "script": "{{CSRF}}"})
        self.assertEqual(html.count("{{CSRF}}"), 3)
        self.assertFalse(parser.bad)
        for value in ("innerHTML", "localStorage", "sessionStorage", "serviceWorker", "demoNetworks", "demoDevice", "demoVerify", "ADHProvisioning"):
            self.assertNotIn(value, html)
        for route in ("/api/status", "/api/scan", "/api/preverify", "/api/verify", "/api/rescan", "/api/cancel"):
            self.assertIn(route, html)
        for marker in ("credentials:'omit'", "cache:'no-store'", "response.status!==202",
                       "status.operation!==expected", "allPass(result)", "committed_revision",
                       "identity_ready", "Site ID：仅格式检查，远端绑定未验证",
                       "signal-base", "signal-value", "createElementNS", "cellularData1",
                       "prefers-reduced-motion", "Promise.allSettled"):
            self.assertIn(marker, html)
        self.assertIn("grid-template-columns:minmax(0,1fr)", html)

    def test_csp_and_controller_boundaries(self):
        portal = PORTAL.read_text(encoding="utf-8")
        source = CONTROLLER.read_text(encoding="utf-8")
        self.assertIn("script-src 'nonce-%s'; style-src 'nonce-%s'; connect-src 'self';", portal)
        self.assertNotIn("unsafe-inline", portal)
        self.assertIn('"/api/preverify"', portal)
        self.assertIn("candidate_run(&command.candidate,false)", source)
        self.assertLess(source.index("if(!persist)"), source.index("config_store_setup_commit("))
        self.assertIn("adh_local_maintenance_probe()", source)
        self.assertIn("ml307_at_status(&cell)", source)
        self.assertIn("cell.rssi<=31", source)


if __name__ == "__main__":
    unittest.main(verbosity=2)
