#!/usr/bin/env python3
"""Run production WSS byte-stream tests; all test wire bytes stay local."""
import base64
import hashlib
import os
from pathlib import Path
import socket
import ssl
import subprocess
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
SOURCE = Path(os.environ.get("ML307_MBED_SOURCE") or Path(os.environ["IDF_PATH"]) / "components/mbedtls/mbedtls")
BUILD = Path(os.environ.get("ML307_MBED_BUILD", "/tmp/ml307-mbedtls-native"))
ARCHIVE = BUILD / "library/libmbedcrypto.a"
assert ARCHIVE.is_file(), "Build host mbedTLS from IDF first, see CELLULAR_TRANSPORT.md"

with tempfile.TemporaryDirectory(prefix="r1-wss-host-") as directory:
    out = Path(directory)
    (out / "esp_err.h").write_text("#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\n"
        "#define ESP_ERR_INVALID_ARG 1\n#define ESP_ERR_INVALID_STATE 2\n#define ESP_ERR_INVALID_RESPONSE 3\n"
        "#define ESP_ERR_INVALID_SIZE 4\n#define ESP_ERR_NO_MEM 5\n#define ESP_ERR_NOT_SUPPORTED 6\n")
    (out / "esp_timer.h").write_text("#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n")
    common = [os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror", "-g",
        f"-I{out}", f"-I{SOURCE / 'include'}", f"-I{ROOT / 'main'}"]
    for name, extra in (("basic", []), ("sanitized", ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"])):
        cmd = [*common, *extra, ROOT / "tests/test_r1_wss.c", ROOT / "main/r1_wss.c", ROOT / "main/ml307_socket.c", ARCHIVE, "-o", out / name]
        print(" ".join(map(str, cmd)), flush=True)
        subprocess.run(cmd, check=True)
        subprocess.run([out / name], check=True, timeout=10)

    (out / "esp_crt_bundle.h").write_text('#pragma once\n#include "mbedtls/ssl.h"\n'
        'int esp_crt_bundle_attach(mbedtls_ssl_config*);\nvoid esp_crt_bundle_detach(mbedtls_ssl_config*);\n')
    emulator, entry, _ = (ROOT / "tests/test_ml307_tls_host.c").read_text().partition("\nint main(")
    assert entry and "ml307_at_acquire" in emulator
    (out / "r1_wss_cell_emulator.h").write_text(emulator + "\n")
    client = out / "cell"
    cmd = [*common, "-D_POSIX_C_SOURCE=200809L", ROOT / "tests/test_r1_wss_cell.c", ROOT / "main/r1_wss.c",
        ROOT / "main/ml307_tls.c", ROOT / "main/ml307_socket.c", BUILD / "library/libmbedtls.a",
        BUILD / "library/libmbedx509.a", ARCHIVE, "-lcrypto", "-o", client]
    print(" ".join(map(str, cmd)), flush=True)
    subprocess.run(cmd, check=True)

    def openssl(*args):
        subprocess.run(["openssl", *args], cwd=out, check=True, capture_output=True)

    openssl("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "ca.key", "-out", "ca.pem",
            "-subj", "/CN=R1 WSS test CA", "-days", "2")
    for name in ("localhost", "wrong.example"):
        openssl("req", "-new", "-newkey", "rsa:2048", "-nodes", "-keyout", name + ".key", "-out", name + ".csr",
                "-subj", "/CN=" + name)
        (out / "ext").write_text(f"subjectAltName=DNS:{name}\nextendedKeyUsage=serverAuth\n")
        openssl("x509", "-req", "-in", name + ".csr", "-CA", "ca.pem", "-CAkey", "ca.key", "-CAcreateserial",
                "-out", name + ".pem", "-days", "1", "-extfile", "ext")

    def recv_frame(wire):
        op, masked = wire.read(2)
        assert masked & 0x80
        size = masked & 0x7f
        if size == 126:
            size = int.from_bytes(wire.read(2), "big")
        assert size <= 4096
        key, payload = wire.read(4), wire.read(size)
        assert len(key) == 4 and len(payload) == size
        return op, bytes(b ^ key[i & 3] for i, b in enumerate(payload))

    def serve_once(listener, name, observed, errors):
        try:
            conn, _ = listener.accept()
            conn.settimeout(10)
            with conn:
                ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                ctx.load_cert_chain(out / (name + ".pem"), out / (name + ".key"))
                with ctx.wrap_socket(conn, server_side=True) as tls, tls.makefile("rb") as wire:
                    status = wire.readline(4096)
                    observed.append(status)
                    assert status == b"GET /api/device/v2/link HTTP/1.1\r\n" and name == "localhost"
                    headers = {}
                    while (line := wire.readline(4096)) != b"\r\n":
                        key, value = line.split(b":", 1)
                        headers[key] = value.strip()
                    assert set(headers) == {b"Host", b"Upgrade", b"Connection", b"Sec-WebSocket-Key",
                                            b"Sec-WebSocket-Version", b"Sec-WebSocket-Protocol"}
                    assert headers[b"Host"] == b"localhost" and headers[b"Sec-WebSocket-Protocol"] == b"adh.v2"
                    wkey = headers[b"Sec-WebSocket-Key"]
                    assert len(base64.b64decode(wkey, validate=True)) == 16
                    accept = base64.b64encode(hashlib.sha1(wkey + b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest())
                    tls.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                b"Sec-WebSocket-Protocol: adh.v2\r\nSec-WebSocket-Accept: " + accept + b"\r\n\r\n")
                    assert recv_frame(wire) == (0x81, b'"' + b"x" * 4094 + b'"')
                    for part in (b"\x01", b"\x02nu", b"\x89\x04ping", b"\x80\x02l", b"l"):
                        tls.sendall(part)
                    assert recv_frame(wire) == (0x8a, b"ping")
                    assert wire.read(1) == b""  # physical fence: no more WebSocket writes
        except ssl.SSLError as error:
            if name == "localhost" or observed:
                errors.append(error)
        except Exception as error:
            errors.append(error)

    for name in ("localhost", "wrong.example"):
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen(1)
            listener.settimeout(10)
            observed, errors = [], []
            server = threading.Thread(target=serve_once, args=(listener, name, observed, errors), daemon=True)
            server.start()
            subprocess.run([client, str(listener.getsockname()[1]), str(int(name == "localhost"))],
                           check=True, timeout=20, env=dict(os.environ, ML307_CA=str(out / "ca.pem")))
            server.join(12)
            assert not server.is_alive() and not errors and bool(observed) == (name == "localhost"), (name, errors)
