#!/usr/bin/env python3
"""Actual HTTPS integration tests; ephemeral CA/key/cert, Python client not ESP32.
Requires Python >=3.9 and openssl on PATH. No device access or committed secrets.
"""
import http.client
import importlib.util
import json
import os
from pathlib import Path
import secrets
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("device_mock", ROOT / "tools/mock_device_server.py")
server_module = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = server_module
spec.loader.exec_module(server_module)


class HTTPSIntegration(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        openssl = shutil.which("openssl")
        if not openssl:
            raise RuntimeError("openssl required to generate temporary test CA/certificate")
        cls.temp = tempfile.TemporaryDirectory(prefix="device-mock-tls-")
        cls.addClassCleanup(cls.temp.cleanup)
        cls.path = Path(cls.temp.name)
        def run(*args):
            subprocess.run([openssl, *args], cwd=cls.path, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        run("req", "-x509", "-newkey", "rsa:2048", "-sha256", "-nodes", "-keyout", "ca.key", "-out", "ca.crt", "-days", "1", "-subj", "/CN=Ephemeral Device Mock Test CA", "-addext", "basicConstraints=critical,CA:TRUE")
        run("req", "-new", "-newkey", "rsa:2048", "-nodes", "-keyout", "server.key", "-out", "server.csr", "-subj", "/CN=localhost")
        (cls.path / "extensions.txt").write_text("subjectAltName=DNS:localhost\nbasicConstraints=critical,CA:FALSE\nextendedKeyUsage=serverAuth\nkeyUsage=digitalSignature,keyEncipherment\n")
        run("x509", "-req", "-in", "server.csr", "-CA", "ca.crt", "-CAkey", "ca.key", "-CAcreateserial", "-out", "server.crt", "-days", "1", "-sha256", "-extfile", "extensions.txt")
        for path in cls.path.glob("*.key"):
            path.chmod(0o600)
        cls.context = ssl.create_default_context(cafile=str(cls.path / "ca.crt"))

    def setUp(self):
        self.token = secrets.token_hex(32)
        self.now = 100.0
        self.state = server_module.DeviceState(self.token, "device-1", "site-1", "YN038", "rev-a", clock=lambda: self.now)
        self.server = server_module.make_server(("127.0.0.1", 0), self.state, self.path / "server.crt", self.path / "server.key")
        self.thread = threading.Thread(target=self.server.serve_forever, kwargs={"poll_interval": 0.01}, daemon=True)
        self.thread.start()
        self.port = self.server.server_address[1]
        self.boot = secrets.token_hex(16)

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=3)
        self.assertFalse(self.thread.is_alive())

    def post(self, path, body, token=True, raw=False, headers=None):
        conn = http.client.HTTPSConnection("localhost", self.port, context=self.context, timeout=3)
        all_headers = {"Content-Type": "application/json"}
        if token is not None:
            all_headers["Authorization"] = "Bearer " + (self.token if token is True else token)
        all_headers.update(headers or {})
        encoded = body if raw else json.dumps(body, separators=(",", ":")).encode()
        try:
            conn.request("POST", path, body=encoded, headers=all_headers)
            response = conn.getresponse()
            result = response.status, json.loads(response.read())
            return result
        finally:
            conn.close()

    def hello(self, generation=7, nonce=None, request_id=None):
        body = {"version": 1, "type": "DEVICE_HELLO", "deviceId": "device-1", "model": "YN038", "hwRev": "rev-a", "firmwareVersion": "1.0.0", "bootId": self.boot, "generation": generation, "sessionNonce": nonce or secrets.token_hex(16), "requestId": request_id or secrets.token_hex(16), "capabilities": ["erp-e100", "events-v1"]}
        status, ack = self.post("/api/device/v1/session/bootstrap", body)
        self.assertEqual(status, 200, ack)
        return body, ack

    def report_body(self, hello, ack):
        body = {key: hello[key] for key in ("version", "deviceId", "bootId", "generation", "sessionNonce")}
        body.update(type="DEVICE_SESSION_REPORT", requestId=secrets.token_hex(16), sessionId=ack["sessionId"], adh={"online": False, "qualified": False, "busy": False}, status={"transport": "wifi", "rssiDbm": -65, "uptimeMs": "12345", "resetReason": 1, "events": {"durable": 2, "staged": 0, "storageError": 0}, "diagnostics": {"networkState": 5, "cellularTlsCapable": False}})
        return body

    def ready(self, generation=7):
        hello, ack = self.hello(generation)
        report = self.report_body(hello, ack)
        status, response = self.post("/api/device/v1/session/ready", report)
        self.assertEqual(status, 200, response)
        return hello, ack, report, response

    def event(self, ack, generation=7):
        return {"version": 1, "type": "DEVICE_EVENT", "sessionId": ack["sessionId"], "generation": generation, "id": "d" * 32 + "-0000000000000001", "sequence": "1", "uptimeMs": "12345", "eventType": 4, "encoding": "hex", "payload": "7b7d"}

    def test_actual_tls_chain_hostname_validation(self):
        for host, context in (("127.0.0.1", self.context), ("localhost", ssl.create_default_context())):
            with self.subTest(host=host):
                conn = http.client.HTTPSConnection(host, self.port, context=context, timeout=3)
                try:
                    with self.assertRaises(ssl.SSLCertVerificationError):
                        conn.request("POST", "/api/device/v1/session/bootstrap", b"{}")
                finally:
                    conn.close()
        self.hello()  # correct CA + hostname really succeeds

    def test_two_phase_echo_and_offline_adh(self):
        hello, ack, report, response = self.ready()
        for field in ("version", "deviceId", "bootId", "generation", "sessionNonce", "requestId"):
            self.assertEqual(ack[field], hello[field])
            self.assertEqual(response[field], report[field])
        self.assertEqual(ack["type"], "SERVER_HELLO_ACK")
        self.assertEqual(response["type"], "SERVER_REPORT_ACK")
        self.assertEqual(response["sessionId"], ack["sessionId"])
        self.assertEqual(response["leaseMs"], 60000)
        self.assertTrue(self.state.sessions[ack["sessionId"]].ready)
        # Fresh request renews the same session; stale request does not.
        report["requestId"] = secrets.token_hex(16)
        self.assertEqual(self.post("/api/device/v1/session/ready", report)[0], 200)

    def test_single_identity_authentication(self):
        for token in (None, "wrong-credential"):
            self.assertEqual(self.post("/api/lockers/gateway/site-1/poll", {}, token=token)[0], 401)
        self.assertFalse(self.state.sessions)
        hello, _ = self.hello()
        hello.update(deviceId="another-device", requestId=secrets.token_hex(16), sessionNonce=secrets.token_hex(16))
        self.assertEqual(self.post("/api/device/v1/session/bootstrap", hello)[0], 403)
        self.assertEqual(self.post("/api/lockers/gateway/another-site/poll", {})[0], 404)

    def test_replay_nonce_request_session_generation_rejected(self):
        hello, ack = self.hello()
        self.assertEqual(self.post("/api/device/v1/session/bootstrap", hello)[0], 409)
        hello["requestId"] = secrets.token_hex(16)
        self.assertEqual(self.post("/api/device/v1/session/bootstrap", hello)[0], 409)
        report = self.report_body(hello, ack)
        correct_nonce = report["sessionNonce"]
        report["sessionNonce"] = secrets.token_hex(16)
        self.assertEqual(self.post("/api/device/v1/session/ready", report)[0], 409)
        report["sessionNonce"] = correct_nonce
        report["generation"] += 1
        self.assertEqual(self.post("/api/device/v1/session/ready", report)[0], 409)
        report["generation"] -= 1
        self.assertEqual(self.post("/api/device/v1/session/ready", report)[0], 200)
        self.assertEqual(self.post("/api/device/v1/session/ready", report)[0], 409)
        hello["sessionNonce"] = secrets.token_hex(16)
        hello["requestId"] = report["requestId"]
        self.assertEqual(self.post("/api/device/v1/session/bootstrap", hello)[0], 409)

    def test_events_exact_id_dedup_across_sessions(self):
        hello, ack = self.hello()
        event = self.event(ack)
        self.assertEqual(self.post("/api/device/v1/events", event)[0], 409)
        self.assertEqual(self.post("/api/device/v1/session/ready", self.report_body(hello, ack))[0], 200)
        expected = {"version": 1, "type": "EVENT_ACK", "sessionId": ack["sessionId"], "generation": 7, "id": event["id"]}
        self.assertEqual(self.post("/api/device/v1/events", event), (200, expected))
        self.assertEqual(self.post("/api/device/v1/events", event), (200, expected))
        self.assertEqual(len(self.state.events), 1)
        no_generation = dict(event)
        del no_generation["generation"]
        self.assertEqual(self.post("/api/device/v1/events", no_generation)[0], 400)
        event["payload"] = "00"
        self.assertEqual(self.post("/api/device/v1/events", event)[0], 409)
        event["payload"] = "7b7d"
        _, second, _, _ = self.ready(generation=8)
        event.update(sessionId=second["sessionId"], generation=8)
        status, response = self.post("/api/device/v1/events", event)
        self.assertEqual(status, 200)
        self.assertEqual(response["id"], event["id"])
        self.assertEqual(response["sessionId"], second["sessionId"])
        self.assertEqual(len(self.state.events), 1)

    def test_lease_expiry_requires_new_handshake(self):
        _, ack, report, _ = self.ready()
        self.now += 61
        self.assertEqual(self.post("/api/device/v1/events", self.event(ack))[0], 409)
        report["requestId"] = secrets.token_hex(16)
        self.assertEqual(self.post("/api/device/v1/session/ready", report)[0], 409)
        self.ready(generation=8)

    def test_erp_null_poll_terminal_idempotent_receipts(self):
        prefix = "/api/lockers/gateway/site-1/"
        self.assertEqual(self.post(prefix + "poll", {}), (200, {"command": None}))
        for n, outcome, terminal in ((1, "accepted", "completed"), (2, "not_sent", "failed"), (3, "unknown", "needs_review")):
            uid = f"00000000-0000-0000-0000-{n:012x}"
            expected = (200, {"operation": {"id": uid, "status": terminal}})
            self.assertEqual(self.post(prefix + "commands/" + uid + "/result", {"outcome": outcome}), expected)
            self.assertEqual(self.post(prefix + "commands/" + uid + "/result", {"outcome": outcome}), expected)
            other = "unknown" if outcome != "unknown" else "accepted"
            self.assertEqual(self.post(prefix + "commands/" + uid + "/result", {"outcome": other})[0], 409)

    def test_ota_manifest_no_upgrade_only_authenticated_ready(self):
        body = {"schema": 1, "session_id": "not-a-session", "target": "test-board-rev-a", "release_counter": 1, "version": "1.0.0"}
        path = "/api/device/v1/firmware/manifest"
        self.assertEqual(self.post(path, body)[0], 409)
        _, ack, _, _ = self.ready()
        body["session_id"] = ack["sessionId"]
        self.assertEqual(self.post(path, body), (200, {"schema": 1, "available": False}))
        self.assertEqual(self.post(path, body, token=None)[0], 401)

    def test_bounded_duplicate_nul_depth_and_transfer_encoding(self):
        path = "/api/lockers/gateway/site-1/poll"
        for raw in (b'{"a":1,"a":2}', b'{"x":"\\u0000"}', b'{"x":NaN}', b'{"x":' + b'[' * 9 + b'0' + b']' * 9 + b'}'):
            self.assertEqual(self.post(path, raw, raw=True)[0], 400)
        self.assertEqual(self.post(path, b" " * (server_module.MAX_BODY + 1), raw=True)[0], 413)
        self.assertEqual(self.post(path, {}, headers={"Transfer-Encoding": "chunked"})[0], 400)
        self.assertEqual(self.post(path, {}, headers={"Content-Type": "text/plain"})[0], 415)
        self.assertEqual(self.post(path + "?token=do-not-log", {})[0], 404)

    def test_bounded_state_rejects_new_never_eviction(self):
        _, ack, _, _ = self.ready()
        event = self.event(ack)
        self.assertEqual(self.post("/api/device/v1/events", event)[0], 200)
        with mock.patch.object(server_module, "MAX_EVENTS", 1):
            event.update(id="d" * 32 + "-0000000000000002", sequence="2")
            self.assertEqual(self.post("/api/device/v1/events", event)[0], 503)
            self.assertEqual(len(self.state.events), 1)
            event.update(id="d" * 32 + "-0000000000000001", sequence="1")
            self.assertEqual(self.post("/api/device/v1/events", event)[0], 200)
        with mock.patch.object(server_module, "MAX_SESSIONS", 1):
            hello = {"version": 1, "type": "DEVICE_HELLO", "deviceId": "device-1", "bootId": self.boot, "generation": 8, "sessionNonce": secrets.token_hex(16), "requestId": secrets.token_hex(16), "model": "YN038", "hwRev": "rev-a", "firmwareVersion": "1.0.0", "capabilities": []}
            self.assertEqual(self.post("/api/device/v1/session/bootstrap", hello)[0], 503)


if __name__ == "__main__":
    unittest.main(verbosity=2)
