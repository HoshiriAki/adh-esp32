#!/usr/bin/env python3
"""Bounded, local HTTPS device-v1 simulator. NOT a production ERP or durable server.
Requires external TLS certificate/key and MOCK_DEVICE_TOKEN environment credential.
Never issues physical commands or firmware images. No request/credential logging.
"""
import argparse
from dataclasses import dataclass
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import hmac
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import socket
import ssl
import threading
import time

MAX_BODY = 8192
MAX_HEADERS = 8192
MAX_DEPTH = 8
MAX_SESSIONS = 128
MAX_REQUESTS = 4096
MAX_EVENTS = 4096
MAX_RESULTS = 4096
IDENTIFIER = r"[A-Za-z0-9_.-]+"
HEX32 = r"[0-9a-f]{32}"
UUID = r"[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}"


class ProtocolError(Exception):
    def __init__(self, status, code):
        self.status, self.code = status, code


def require(ok, status=400, code="invalid_request"):
    if not ok:
        raise ProtocolError(status, code)


def integer(value, low=0, high=0xffffffff):
    return type(value) is int and low <= value <= high


def text(value, pattern, maximum):
    return isinstance(value, str) and len(value) <= maximum and re.fullmatch(pattern, value) is not None


def decimal(value, positive=False):
    return text(value, r"0|[1-9][0-9]{0,19}", 20) and (1 if positive else 0) <= int(value) <= 0xffffffffffffffff


def decode_json(raw):
    require(b"\0" not in raw)
    # Bound recursion BEFORE Python's JSON decoder allocates nested structures.
    depth, quoted, escaped = 0, False, False
    for byte in raw:
        if quoted:
            if escaped:
                escaped = False
            elif byte == 92:
                escaped = True
            elif byte == 34:
                quoted = False
        elif byte == 34:
            quoted = True
        elif byte in (91, 123):
            depth += 1
            require(depth <= MAX_DEPTH)
        elif byte in (93, 125):
            depth -= 1
            require(depth >= 0)
    require(depth == 0 and not quoted)

    def pairs(items):
        result = {}
        for key, value in items:
            require(key not in result and "\0" not in key)
            result[key] = value
        return result

    def constant(_):
        raise ProtocolError(400, "invalid_request")

    try:
        value = json.loads(raw.decode("utf-8"), object_pairs_hook=pairs, parse_constant=constant)
    except (ValueError, UnicodeError, RecursionError):
        raise ProtocolError(400, "invalid_request") from None

    def no_nul(item):
        if isinstance(item, str):
            require("\0" not in item)
        elif isinstance(item, dict):
            for child in item.values():
                no_nul(child)
        elif isinstance(item, list):
            for child in item:
                no_nul(child)
    no_nul(value)
    require(isinstance(value, dict))
    return value


@dataclass
class Session:
    boot: str
    generation: int
    nonce: str
    expires: float
    ready: bool = False


class DeviceState:
    """One credential owns exactly one configured device/site. State is RAM-only.

    Replay/dedup tables never silently evict: at capacity reject new records.
    Restart intentionally loses all state; not a production exactly-once service.
    """
    def __init__(self, token, device_id, site_id, model, hw_rev, lease_ms=60000, clock=time.monotonic):
        require(text(token, r"[\x21-\x7e]{32,192}", 192))
        for value, maximum in ((device_id, 64), (model, 48), (hw_rev, 32)):
            require(text(value, IDENTIFIER, maximum))
        require(text(site_id, r"[A-Za-z0-9-]+", 32))
        require(integer(lease_ms, 5000, 120000))
        self._authorization = ("Bearer " + token).encode("ascii")
        self.device_id, self.site_id, self.model, self.hw_rev = device_id, site_id, model, hw_rev
        self.lease_ms, self.clock = lease_ms, clock
        self.lock = threading.Lock()
        self.sessions, self.nonces, self.requests = {}, set(), set()
        self.events, self.results = {}, {}

    def authenticated(self, value):
        try:
            return hmac.compare_digest(value.encode("ascii"), self._authorization)
        except (AttributeError, UnicodeError):
            return False

    def _common(self, body, kind):
        require(integer(body.get("version"), 1, 1) and body.get("type") == kind)
        require(body.get("deviceId") == self.device_id, 403, "identity_mismatch")
        require(text(body.get("bootId"), HEX32, 32))
        require(integer(body.get("generation"), 1))
        require(text(body.get("sessionNonce"), HEX32, 32) and text(body.get("requestId"), HEX32, 32))
        # Request IDs are unique for this credential, not merely per TCP socket.
        require(body["requestId"] not in self.requests, 409, "replayed_request")
        require(len(self.requests) < MAX_REQUESTS, 503, "capacity")

    def _session(self, sid, generation=None, report=False):
        require(text(sid, IDENTIFIER, 64), 409, "invalid_session")
        session = self.sessions.get(sid)
        require(session is not None and self.clock() < session.expires, 409, "invalid_session")
        require(report or session.ready, 409, "session_not_ready")
        if generation is not None:
            require(integer(generation, 1) and generation == session.generation, 409, "invalid_session")
        return session

    def _ack(self, body, kind, sid):
        response = {key: body[key] for key in ("version", "deviceId", "bootId", "generation", "sessionNonce", "requestId")}
        response.update(type=kind, sessionId=sid)
        return response

    def dispatch(self, path, body):
        with self.lock:
            return self._dispatch(path, body)

    def _dispatch(self, path, body):
        if path == "/api/device/v1/session/bootstrap":
            self._common(body, "DEVICE_HELLO")
            require(body.get("model") == self.model and body.get("hwRev") == self.hw_rev, 403, "identity_mismatch")
            require(text(body.get("firmwareVersion"), r"[\x20-\x7e]+", 64))
            caps = body.get("capabilities")
            require(isinstance(caps, list) and len(caps) <= 16 and all(text(c, IDENTIFIER, 32) for c in caps))
            key = (body["bootId"], body["generation"], body["sessionNonce"])
            require(key not in self.nonces, 409, "replayed_session")
            require(len(self.sessions) < MAX_SESSIONS, 503, "capacity")
            sid = secrets.token_hex(16)
            self.sessions[sid] = Session(*key, self.clock() + 30)
            self.nonces.add(key)
            self.requests.add(body["requestId"])
            return self._ack(body, "SERVER_HELLO_ACK", sid)
        if path == "/api/device/v1/session/ready":
            self._common(body, "DEVICE_SESSION_REPORT")
            sid = body.get("sessionId")
            session = self._session(sid, body["generation"], report=True)
            require((session.boot, session.nonce) == (body["bootId"], body["sessionNonce"]), 409, "invalid_session")
            adh, status = body.get("adh"), body.get("status")
            require(isinstance(adh, dict) and all(type(adh.get(k)) is bool for k in ("online", "qualified", "busy")))
            require(isinstance(status, dict) and status.get("transport") in ("wifi", "cellular", "none"))
            require(status.get("rssiDbm") is None or integer(status.get("rssiDbm"), -200, 0))
            require(decimal(status.get("uptimeMs")) and integer(status.get("resetReason")))
            events, diag = status.get("events"), status.get("diagnostics")
            require(events is None or (isinstance(events, dict) and integer(events.get("durable")) and integer(events.get("staged")) and integer(events.get("storageError"), -0x80000000, 0x7fffffff)))
            require(isinstance(diag, dict) and integer(diag.get("networkState")) and type(diag.get("cellularTlsCapable")) is bool)
            self.requests.add(body["requestId"])
            session.ready, session.expires = True, self.clock() + self.lease_ms / 1000
            response = self._ack(body, "SERVER_REPORT_ACK", sid)
            response["leaseMs"] = self.lease_ms
            return response
        if path == "/api/device/v1/events":
            require(integer(body.get("version"), 1, 1) and body.get("type") == "DEVICE_EVENT")
            sid, generation = body.get("sessionId"), body.get("generation")
            require(integer(generation, 1))
            self._session(sid, generation)
            event_id, sequence = body.get("id"), body.get("sequence")
            require(text(event_id, r"[0-9a-f]{32}-[0-9a-f]{16}", 49) and decimal(sequence, positive=True))
            require(int(event_id[-16:], 16) == int(sequence))
            require(decimal(body.get("uptimeMs")) and integer(body.get("eventType"), 1, 65535))
            payload = body.get("payload")
            require(body.get("encoding") == "hex" and text(payload, r"(?:[0-9a-f]{2})*", 512))
            # Transport session/generation can legitimately change on lost-ACK retry.
            record = tuple(body[k] for k in ("sequence", "uptimeMs", "eventType", "encoding", "payload"))
            old = self.events.get(event_id)
            require(old is None or old == record, 409, "event_id_conflict")
            require(old is not None or len(self.events) < MAX_EVENTS, 503, "capacity")
            self.events[event_id] = record
            return {"version": 1, "type": "EVENT_ACK", "sessionId": sid, "generation": generation, "id": event_id}
        if path == "/api/device/v1/firmware/manifest":
            require(integer(body.get("schema"), 1, 1))
            self._session(body.get("session_id"))
            require(text(body.get("target"), r"[\x20-\x7e]+", 47) and integer(body.get("release_counter"), 1))
            require(text(body.get("version"), r"[\x20-\x7e]+", 64))
            return {"schema": 1, "available": False}
        prefix = "/api/lockers/gateway/" + self.site_id + "/"
        if path == prefix + "poll":
            require(body == {})
            # Safe even for explicit legacy mode: NEVER issue physical commands.
            return {"command": None}
        if path.startswith(prefix + "commands/") and path.endswith("/result"):
            command_id = path[len(prefix + "commands/"):-len("/result")]
            require(text(command_id, UUID, 36))
            outcome = body.get("outcome")
            require(set(body) == {"outcome"} and outcome in ("accepted", "not_sent", "unknown"))
            previous = self.results.get(command_id)
            require(previous is None or previous == outcome, 409, "result_conflict")
            require(previous is not None or len(self.results) < MAX_RESULTS, 503, "capacity")
            self.results[command_id] = outcome
            terminal = {"accepted": "completed", "not_sent": "failed", "unknown": "needs_review"}[outcome]
            return {"operation": {"id": command_id, "status": terminal}}
        raise ProtocolError(404, "not_found")


class Handler(BaseHTTPRequestHandler):
    server_version, sys_version = "DeviceMock/1", ""
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass  # NEVER log Authorization, body, IDs, query strings or TLS paths.

    def setup(self):
        super().setup()
        self.connection.settimeout(5)

    def _reply(self, status, body):
        encoded = json.dumps(body, separators=(",", ":"), ensure_ascii=True).encode("ascii")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(encoded)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(encoded)
        self.close_connection = True

    def send_error(self, code, message=None, explain=None):
        self._reply(code, {"error": "http_rejected"})

    def handle_expect_100(self):
        self._reply(417, {"error": "expect_not_supported"})
        return False

    def do_POST(self):
        try:
            require(sum(len(k) + len(v) + 4 for k, v in self.headers.items()) <= MAX_HEADERS, 431, "headers_too_large")
            auth = self.headers.get_all("Authorization", [])
            require(len(auth) == 1 and self.server.state.authenticated(auth[0]), 401, "unauthorized")
            require(not self.headers.get_all("Transfer-Encoding"), 400, "transfer_encoding_rejected")
            lengths = self.headers.get_all("Content-Length", [])
            require(len(lengths) == 1 and re.fullmatch(r"[0-9]{1,8}", lengths[0]), 411, "length_required")
            size = int(lengths[0])
            require(1 <= size <= MAX_BODY, 413, "body_too_large")
            types = self.headers.get_all("Content-Type", [])
            require(len(types) == 1 and types[0].lower() in ("application/json", "application/json; charset=utf-8"), 415, "json_required")
            require(len(self.path) <= 256 and "?" not in self.path and "#" not in self.path, 404, "not_found")
            raw = self.rfile.read(size)
            require(len(raw) == size)
            result = self.server.state.dispatch(self.path, decode_json(raw))
            self._reply(200, result)
        except ProtocolError as error:
            self._reply(error.status, {"error": error.code})
        except (socket.timeout, TimeoutError):
            self._reply(408, {"error": "timeout"})
        except (ConnectionError, OSError):
            self.close_connection = True
        except Exception:
            # No exception repr: an interpreter/decoder failure may contain input.
            self._reply(500, {"error": "internal_error"})

    def do_GET(self):
        self._reply(405, {"error": "post_required"})


class DeviceHTTPSServer(ThreadingHTTPServer):
    daemon_threads = True
    block_on_close = True
    request_queue_size = 8
    allow_reuse_address = True

    def __init__(self, address, state, context):
        self.state, self.context = state, context
        self.slots = threading.BoundedSemaphore(8)
        super().__init__(address, Handler)

    def get_request(self):
        sock, address = super().get_request()
        sock.settimeout(3)
        try:
            return self.context.wrap_socket(sock, server_side=True), address
        except Exception:
            sock.close()
            raise

    def process_request(self, request, client_address):
        if not self.slots.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request, client_address)
        except Exception:
            self.slots.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self.slots.release()

    def handle_error(self, request, client_address):
        pass  # suppress traceback/request data; simulator exposes only fixed errors


def make_server(address, state, cert, key):
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(str(cert), str(key))
    return DeviceHTTPSServer(address, state, context)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cert", type=Path, required=True, help="external server certificate chain PEM")
    parser.add_argument("--key", type=Path, required=True, help="external TLS private key PEM, never committed")
    parser.add_argument("--bind", default="127.0.0.1", help="literal IPv4 bind address (default loopback)")
    parser.add_argument("--allow-nonloopback", action="store_true", help="explicit isolated-lab exposure only")
    parser.add_argument("--port", type=int, default=8443)
    args = parser.parse_args(argv)
    try:
        address = ipaddress.IPv4Address(args.bind)
        require(address.is_loopback or args.allow_nonloopback)
        require(integer(args.port, 1, 65535))
        state = DeviceState(*(os.environ[name] for name in ("MOCK_DEVICE_TOKEN", "MOCK_DEVICE_ID", "MOCK_SITE_ID", "MOCK_DEVICE_MODEL", "MOCK_DEVICE_HW_REV")))
        server = make_server((str(address), args.port), state, args.cert, args.key)
    except (ProtocolError, KeyError, ValueError, OSError, ssl.SSLError):
        parser.error("invalid/missing identity environment, bind policy or external TLS material; no credentials logged")
    print("HTTPS simulator listening; RAM-only state; no physical commands or upgrades; use isolated lab only.", flush=True)
    try:
        server.serve_forever(poll_interval=0.25)
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
