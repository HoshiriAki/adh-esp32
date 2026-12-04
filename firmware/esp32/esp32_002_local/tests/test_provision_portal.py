#!/usr/bin/env python3
"""Linux/WSL real TCP/UDP regression against the actual portal C (ASan + UBSan).
Run: python3 tests/test_provision_portal.py
No hardware, target SDK, external Python packages or privileged ports required.
"""
from html.parser import HTMLParser
import json
import os
from pathlib import Path
import random
import socket
import struct
import subprocess
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
TOKEN = 'a' * 64


def free_port(kind):
    with socket.socket(socket.AF_INET, kind) as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


class Portal(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix='portal-socket-')
        d = Path(cls.tmp.name)
        (d / 'esp_err.h').write_text('#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\n#define ESP_ERR_INVALID_ARG 0x102\n#define ESP_ERR_INVALID_STATE 0x103\n')
        # ld's binary embedding provides the exact same symbols as IDF EMBED_TXTFILES.
        subprocess.run(['ld', '-r', '-b', 'binary', 'provisioning.html', '-o', str(d / 'page.o')], cwd=ROOT / 'main', check=True)
        cls.exe = d / 'portal'
        subprocess.run(['gcc', '-std=c11', '-D_POSIX_C_SOURCE=200809L', '-DHOST_TEST', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-g', '-O1', '-no-pie', '-pthread',
                        '-Wl,-z,noexecstack', '-I' + str(d), '-I' + str(ROOT / 'main'),
                        str(ROOT / 'main/provision_portal.c'), str(ROOT / 'tests/test_provision_portal.c'),
                        str(d / 'page.o'), '-o', str(cls.exe)], check=True)
        cls.http = free_port(socket.SOCK_STREAM)
        cls.dns = free_port(socket.SOCK_DGRAM)
        cls.host = f'127.0.0.1:{cls.http}'
        cls.origin = 'http://' + cls.host
        cls.log = open(d / 'sanitizer.log', 'w+')
        env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1', UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
        cls.proc = subprocess.Popen([str(cls.exe), str(cls.http), str(cls.dns)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=cls.log, text=True, env=env)
        if cls.proc.stdout.readline().strip() != 'READY':
            cls.log.seek(0)
            raise RuntimeError(cls.log.read())

    @classmethod
    def tearDownClass(cls):
        if cls.proc.poll() is None:
            cls.proc.stdin.write('quit\n')
            cls.proc.stdin.flush()
        rc = cls.proc.wait(timeout=5)
        cls.log.seek(0)
        errors = cls.log.read()
        cls.proc.stdin.close()
        cls.proc.stdout.close()
        cls.log.close()
        cls.tmp.cleanup()
        if rc or errors:
            raise AssertionError(f'sanitizer fixture exit={rc}: {errors}')

    def exchange(self, data, timeout=3):
        with socket.create_connection(('127.0.0.1', self.http), timeout=timeout) as s:
            s.sendall(data)
            result = bytearray()
            while True:
                try:
                    b = s.recv(16384)
                except ConnectionResetError:
                    break
                if not b:
                    break
                result.extend(b)
        return bytes(result)

    def req(self, method='GET', path='/', body=None, headers=None):
        h = {'Host': self.host}
        if headers:
            h.update(headers)
        payload = b'' if body is None else body if isinstance(body, bytes) else json.dumps(body, ensure_ascii=False).encode()
        if body is not None:
            h.update({'Content-Length': str(len(payload)), 'Content-Type': 'application/json'})
        return self.exchange((f'{method} {path} HTTP/1.1\r\n' + ''.join(f'{k}: {v}\r\n' for k, v in h.items()) + '\r\n').encode() + payload)

    def post(self, path, body):
        return self.req('POST', path, body, {'Origin': self.origin, 'X-Setup-Token': TOKEN})

    def code(self, response, code):
        self.assertTrue(response.startswith(f'HTTP/1.1 {code} '.encode()), response[:180])

    def candidate(self):
        return dict(ssid='test-网络', password='wifi-secret', origin='https://server.example', site='s1', access_key='K' * 192)

    def stats(self):
        self.proc.stdin.write('stats\n'); self.proc.stdin.flush()
        return list(map(int, self.proc.stdout.readline().split()))

    def test_01_page_status_scan_no_secret(self):
        r = self.req()
        self.code(r, 200)
        self.assertIn(b"script-src 'nonce-" + TOKEN.encode(), r)
        self.assertIn(b'name="setup-token" content="' + TOKEN.encode() + b'"', r)
        self.assertNotIn(b'{{CSRF}}', r)
        self.assertIn(b'Cache-Control: no-store', r)
        self.assertNotIn(b'Access-Control-Allow', r)
        self.assertNotIn(b'innerHTML', r)

        class Layout(HTMLParser):
            def __init__(self):
                super().__init__()
                self.sections = []
                self.current = None
                self.heading = False
                self.in_form = False
                self.identity_in_form = None

            def handle_starttag(self, tag, attrs):
                attrs = dict(attrs)
                if tag == 'form':
                    self.in_form = True
                elif tag == 'section' and attrs.get('data-panel'):
                    self.current = {'title': '', 'inputs': []}
                    self.sections.append(self.current)
                elif tag == 'h2':
                    self.heading = self.current is not None and not self.current['title']
                if attrs.get('id') == 'identity':
                    self.identity_in_form = self.in_form
                    self.identity_tag = tag
                if tag == 'input' and self.current is not None:
                    self.current['inputs'].append(attrs.get('id'))

            def handle_endtag(self, tag):
                if tag == 'section':
                    self.current = None
                elif tag == 'h2':
                    self.heading = False
                elif tag == 'form':
                    self.in_form = False

            def handle_data(self, data):
                if self.heading and self.current is not None:
                    self.current['title'] += data

        layout = Layout()
        layout.feed(r.split(b'\r\n\r\n', 1)[1].decode())
        self.assertFalse(layout.identity_in_form)
        self.assertEqual(layout.identity_tag, 'pre')
        self.assertEqual([s['title'] for s in layout.sections], ['选择 Wi-Fi 网络', '输入网络密码', '连接你的服务器', '检查物理设备', '完成设备设置'])
        self.assertEqual([s['inputs'] for s in layout.sections], [['manual-ssid-input'], ['wifi-password'], ['server-origin', 'site-id', 'access-key'], [], []])
        for path in ['/api/status', '/api/scan']:
            self.code(self.req(path=path), 403)
            r = self.req(path=path, headers={'X-Setup-Token': TOKEN})
            self.code(r, 200)
            self.assertNotIn(b'wifi-secret', r)
            self.assertNotIn(b'K' * 32, r)
            json.loads(r.split(b'\r\n\r\n', 1)[1])

    def test_02_queue_five_fields_only(self):
        before = self.stats()[0]
        response = self.post('/api/verify', self.candidate())
        self.code(response, 202)
        self.assertNotIn(b'wifi-secret', response)
        self.assertNotIn(b'K' * 32, response)
        self.assertEqual(self.stats()[0], before + 1)
        self.code(self.post('/api/preverify', self.candidate()), 202)
        self.code(self.post('/api/preverify', {}), 400)
        self.code(self.post('/api/rescan', {}), 202)
        self.code(self.post('/api/cancel', {}), 202)
        for key in ['device_id', 'hw_rev', 'model', 'revision', 'token']:
            c = self.candidate(); c[key] = 'forbidden'
            self.code(self.post('/api/verify', c), 400)
        for key in self.candidate():
            c = self.candidate(); del c[key]
            self.code(self.post('/api/verify', c), 400)
            c = self.candidate(); c[key] = 123
            self.code(self.post('/api/verify', c), 400)
        for key, length in [('ssid', 33), ('password', 64), ('origin', 128), ('site', 33), ('access_key', 193)]:
            c = self.candidate(); c[key] = 'X' * length
            self.code(self.post('/api/verify', c), 400)
        # Well-formed, in-buffer JSON must still pass the input validator before
        # submit (not just the JSON decoder/field-capacity checks above).
        for key, value in [('ssid', ''), ('password', 'short'), ('origin', 'http://server.example'),
                           ('site', ''), ('access_key', ''), ('access_key', 'K' * 31)]:
            c = self.candidate(); c[key] = value
            self.code(self.post('/api/verify', c), 400)
        self.assertEqual(self.stats()[0], before + 2)

    def test_03_http_policy(self):
        auth = {'Origin': self.origin, 'X-Setup-Token': TOKEN}
        self.code(self.req('OPTIONS', '/api/verify', {}, auth), 405)
        for host in ['evil.example', '127.0.0.1.evil', self.host + '.evil', '127.0.0.1:80']:
            self.code(self.req('POST', '/api/verify', self.candidate(), dict(auth, Host=host)), 403)
        for origin in ['null', 'https://' + self.host, 'http://' + self.host + '/', 'http://evil.example']:
            self.code(self.req('POST', '/api/verify', self.candidate(), dict(auth, Origin=origin)), 403)
        for token in ['', 'a' * 63, 'a' * 65, 'b' * 64]:
            self.code(self.req('POST', '/api/verify', self.candidate(), dict(auth, **{'X-Setup-Token': token})), 403)
        for name, value in [('Host', self.host), ('Origin', self.origin), ('Content-Length', '2'), ('X-Setup-Token', TOKEN)]:
            raw = (f'POST /api/cancel HTTP/1.1\r\nHost: {self.host}\r\nOrigin: {self.origin}\r\nX-Setup-Token: {TOKEN}\r\nContent-Type: application/json\r\nContent-Length: 2\r\n{name}: {value}\r\n\r\n{{}}').encode()
            self.code(self.exchange(raw), 400)
        for headers, status in [('Transfer-Encoding: chunked\r\nContent-Length: 2', 400),
                                ('Transfer-Encoding: identity\r\nContent-Length: 2', 400),
                                ('Content-Length: +2', 400), ('Content-Length: -1', 400),
                                ('Content-Length: 1025', 413), ('Content-Length: 99999999999999999999', 413),
                                ('Content-Length: 2\r\nContent-Type: text/plain', 400)]:
            raw = (f'POST /api/cancel HTTP/1.1\r\nHost: {self.host}\r\nOrigin: {self.origin}\r\nX-Setup-Token: {TOKEN}\r\nContent-Type: application/json\r\n{headers}\r\n\r\n{{}}').encode()
            self.code(self.exchange(raw), status)
        raw = f'POST /api/cancel HTTP/1.1\r\nHost: {self.host}\r\nOrigin: {self.origin}\r\nX-Setup-Token: {TOKEN}\r\nContent-Type: text/plain\r\nContent-Length: 2\r\n\r\n{{}}'.encode()
        self.code(self.exchange(raw), 415)
        self.code(self.req(path='/api/status?access_key=bad', headers={'X-Setup-Token': TOKEN}), 404)
        self.code(self.req('POST', '/api/verify', self.candidate()), 403)
        self.code(self.exchange(f'GET / HTTP/1.1\r\nHost: {self.host}\r\nX-Fill: '.encode() + b'x' * 2200 + b'\r\n\r\n'), 413)
        self.code(self.exchange(f'GET http://{self.host}/ HTTP/1.1\r\nHost: {self.host}\r\n\r\n'.encode()), 400)
        self.code(self.exchange(f'GET / HTTP/1.0\r\nHost: {self.host}\r\n\r\n'.encode()), 400)
        self.code(self.exchange(f'POST /api/cancel HTTP/1.1\r\nHost: {self.host}\r\nOrigin: {self.origin}\r\nX-Setup-Token: {TOKEN}\r\nContent-Type: application/json\r\n\r\n{{}}'.encode()), 400)

    def test_04_json_faults(self):
        good = json.dumps(self.candidate()).encode()
        samples = [b'', b'{}', b'[]', good + b'x', good[:-1], good + b'\x00', b'{"ssid":"\\u0000"}',
                   good.replace(b'"ssid":', b'"device_id":'), good.replace(b'"ssid":', b'"ssid":"x","ssid":'),
                   good.replace(b'"ssid":', b'"ss\\u0069d":"x","ssid":'),
                   good.replace(b'test-', b'\xff'), good.replace(b'test-', b'\\ud800'),
                   b'{"ssid":"' + b'x' * 1000 + b'"}']
        before = self.stats()[0]
        for b in samples:
            self.code(self.post('/api/verify', b), 400)
        # Deterministic malformed-body corpus through actual TCP parser under ASan.
        rng = random.Random(2101)
        for _ in range(250):
            b = bytes(rng.randrange(256) for _ in range(rng.randrange(0, 700)))
            self.code(self.post('/api/verify', b), 400)
        self.assertEqual(self.stats()[0], before)

    def test_05_captive(self):
        for path in ['/generate_204', '/gen_204', '/hotspot-detect.html', '/ncsi.txt', '/connecttest.txt', '/']:
            r = self.req(path=path, headers={'Host': 'captive.example'})
            self.code(r, 302)
            self.assertIn(b'Location: http://192.168.4.1/\r\n', r)
        self.code(self.req(path='/api/status', headers={'Host': 'evil.example', 'X-Setup-Token': TOKEN}), 403)

    def dns_packet(self, qtype=1, name=b'\x07example\x03com\0'):
        return struct.pack('!HHHHHH', 123, 0x0100, 1, 0, 0, 0) + name + struct.pack('!HH', qtype, 1)

    def dns_exchange(self, packet):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.settimeout(.15)
            s.sendto(packet, ('127.0.0.1', self.dns))
            try:
                return s.recv(1024)
            except socket.timeout:
                return None

    def test_06_real_dns(self):
        a = self.dns_exchange(self.dns_packet())
        self.assertIsNotNone(a)
        self.assertEqual(struct.unpack('!H', a[6:8])[0], 1)
        self.assertEqual(a[-4:], socket.inet_aton('127.0.0.1'))
        aaaa = self.dns_exchange(self.dns_packet(28))
        self.assertEqual(struct.unpack('!H', aaaa[6:8])[0], 0)
        self.assertEqual(aaaa[3] & 15, 0)
        edns = bytearray(self.dns_packet()); edns[11] = 1
        opt = b'\x00\x00\x29\x04\xd0\x00\x00\x80\x00\x00\x00'
        answer = self.dns_exchange(bytes(edns) + opt)
        self.assertIsNotNone(answer)
        self.assertEqual(answer[10:12], b'\x00\x00')
        self.assertEqual(answer[-4:], socket.inet_aton('127.0.0.1'))
        self.assertIsNone(self.dns_exchange(bytes(edns) + opt[:-1]))
        self.assertIsNone(self.dns_exchange(self.dns_packet() + b'x' * 600))
        for bad in [b'', b'x' * 11, self.dns_packet(name=b'\xc0\x0c'), self.dns_packet(name=b'\x40' + b'x' * 64 + b'\0'),
                    self.dns_packet()[:-1], self.dns_packet() + b'x', self.dns_packet().replace(b'\0\x01\0\0', b'\0\x02\0\0', 1)]:
            self.assertIsNone(self.dns_exchange(bad))
        rng = random.Random(53)
        for _ in range(40):
            self.assertIsNone(self.dns_exchange(bytes(rng.randrange(256) for _ in range(rng.randrange(0, 512)))))
        self.code(self.req(), 200)

    def test_06_edns_opaque_and_record_boundary(self):
        # OPT data has no consumer: neither interpret nor reflect any suboptions.
        opt = b'\x00\x00\x29\x04\xd0\x00\x00\x80\x00'
        for qtype in (1, 28):
            question = self.dns_packet(qtype)
            expected = self.dns_exchange(question)
            self.assertIsNotNone(expected)
            edns = bytearray(question); edns[11] = 1
            self.assertEqual(self.dns_exchange(bytes(edns) + opt[:7] + b'\x00\x00\x00\x00'), expected)
            for options in (b'',
                            b'\x00\x0a\x00\x08abcdefgh',  # COOKIE
                            b'\x00\x0c\x00\x04\x00\x00\x00\x00',  # padding
                            b'\xfd\xe9\x00\x03xyz\x00\x0c\x00\x00',  # unknown + empty
                            b'\xff', b'\xff\xee\xdd',
                            b'\xfd\xe9\xff\xffopaque'):
                with self.subTest(qtype=qtype, options=options):
                    packet = bytes(edns) + opt + struct.pack('!H', len(options)) + options
                    # Byte-exact plain response proves ARCOUNT=0, no OPT or data echo,
                    # A still local and AAAA still NODATA, regardless of opaque bytes.
                    self.assertEqual(self.dns_exchange(packet), expected)

        edns = bytearray(self.dns_packet()); edns[11] = 1
        empty = bytes(edns) + opt + b'\x00\x00'
        invalid = [empty[:-1], empty + b'x',
                   bytes(edns) + opt + b'\x00\x02x',  # RDLEN too large
                   bytes(edns) + opt + b'\x00\x01xy',  # RDLEN too small
                   empty + opt + b'\x00\x00']  # uncounted extra record
        for offset, value in ((0, 0xc0), (1, 1), (2, 40), (5, 1), (6, 1)):
            bad = bytearray(empty); bad[len(edns) + offset] = value
            invalid.append(bytes(bad))  # owner/type/extended RCODE/version
        for offset in (4, 6, 8, 10):
            bad = bytearray(empty); bad[offset] = 1
            invalid.append(bytes(bad))  # high question/answer/authority/additional count
        for offset, flags in ((2, 0x80), (2, 0x08), (2, 0x04), (2, 0x02),
                              (3, 0x80), (3, 0x40), (3, 1)):
            bad = bytearray(empty); bad[offset] |= flags
            invalid.append(bytes(bad))  # existing DNS header flag constraints
        for offset, count in ((5, 2), (7, 1), (9, 1), (11, 2)):
            bad = bytearray(empty); bad[offset] = count
            invalid.append(bytes(bad))
        two_opts = bytearray(empty + opt + b'\x00\x00'); two_opts[11] = 2
        invalid.append(bytes(two_opts))
        for packet in invalid:
            with self.subTest(packet=packet):
                self.assertIsNone(self.dns_exchange(packet))
        self.code(self.req(), 200)

    def test_07_bind_scope_and_deadline_stop(self):
        # 127.0.0.2 is another local interface/address: wildcard binding would accept it.
        with socket.socket() as s:
            s.settimeout(.3)
            self.assertNotEqual(s.connect_ex(('127.0.0.2', self.http)), 0)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.settimeout(.15); s.sendto(self.dns_packet(), ('127.0.0.2', self.dns))
            with self.assertRaises((socket.timeout, ConnectionRefusedError)):
                s.recv(1024)
        # Silent headers have a hard total deadline (not a per-byte timeout).
        with socket.create_connection(('127.0.0.1', self.http)) as s:
            start = time.monotonic(); s.sendall(b'G'); s.settimeout(3)
            r = s.recv(1024)
            self.assertLess(time.monotonic() - start, 2.5)
            self.assertEqual(r, b'')
        # Header drip never resets the absolute deadline.
        with socket.create_connection(('127.0.0.1', self.http)) as s:
            start = time.monotonic(); s.settimeout(3)
            for byte in b'GET / ':
                s.sendall(bytes([byte])); time.sleep(.32)
            self.assertEqual(s.recv(1024), b'')
            self.assertLess(time.monotonic() - start, 2.5)
        # Stop while body is stalled, then immediately reuse both ports.
        with socket.create_connection(('127.0.0.1', self.http)) as s:
            s.sendall(f'POST /api/verify HTTP/1.1\r\nHost: {self.host}\r\nOrigin: {self.origin}\r\nX-Setup-Token: {TOKEN}\r\nContent-Type: application/json\r\nContent-Length: 500\r\n\r\n{{'.encode())
            time.sleep(.03)
            start = time.monotonic(); self.proc.stdin.write('restart\n'); self.proc.stdin.flush()
            self.assertEqual(self.proc.stdout.readline().strip(), 'RESTARTED')
            self.assertLess(time.monotonic() - start, .7)
        self.code(self.req(), 200)
        self.assertIsNotNone(self.dns_exchange(self.dns_packet()))

    def test_08_repeated_stop_and_descriptor_reuse(self):
        # Repeated accept/close/rebind cycles exercise reuse of the worker's fd.
        # Keep the old peer open across restart; stop must wait for worker close,
        # not shut down a stale descriptor after the next listener/client opens.
        for cycle in range(12):
            with socket.create_connection(('127.0.0.1', self.http)) as slow:
                slow.sendall(b'G' if cycle % 2 else
                             f'POST /api/cancel HTTP/1.1\r\nHost: {self.host}\r\nOrigin: {self.origin}\r\nX-Setup-Token: {TOKEN}\r\nContent-Type: application/json\r\nContent-Length: 2\r\n\r\n{{'.encode())
                time.sleep(.01)
                start = time.monotonic()
                self.proc.stdin.write('restart\n'); self.proc.stdin.flush()
                self.assertEqual(self.proc.stdout.readline().strip(), 'RESTARTED')
                self.assertLess(time.monotonic() - start, .7)
                slow.settimeout(.7)
                self.assertEqual(slow.recv(1024), b'')
                self.code(self.req(), 200)
                self.assertIsNotNone(self.dns_exchange(self.dns_packet()))
            # Abruptly disconnected clients must also leave the next fd usable.
            with socket.create_connection(('127.0.0.1', self.http)) as dropped:
                dropped.sendall(b'GET / HTTP/1.1\r\n')
            self.code(self.req(), 200)


if __name__ == '__main__':
    unittest.main(verbosity=2)
