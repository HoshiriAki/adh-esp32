#!/usr/bin/env python3
"""Host tests: real C config store + simulated NVS faults, and Python wire tool.
Run python3 tests/test_config_store.py with gcc/clang (or CC) available. No device I/O.
Set CONFIG_STORE_SANITIZERS=1 to additionally enable ASan/UBSan in the real C suite.
"""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest import mock
from types import SimpleNamespace
import sys

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("make_local_nvs", ROOT / "tools/make_local_nvs.py")
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

STUBS = {
    "esp_err.h": """#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_STATE 1
#define ESP_ERR_INVALID_ARG 2
#define ESP_ERR_NO_MEM 3
#define ESP_ERR_NOT_SUPPORTED 4
#define ESP_ERR_NVS_NOT_FOUND 5
#define ESP_ERR_NVS_INVALID_LENGTH 6
#define ESP_ERR_NVS_TYPE_MISMATCH 7
""",
    "nvs.h": """#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef unsigned nvs_handle_t;
#define NVS_READONLY 0
#define NVS_READWRITE 1
esp_err_t nvs_open_from_partition(const char *,const char *,int,nvs_handle_t *);
void nvs_close(nvs_handle_t);
esp_err_t nvs_get_blob(nvs_handle_t,const char *,void *,size_t *);
esp_err_t nvs_get_str(nvs_handle_t,const char *,char *,size_t *);
esp_err_t nvs_get_u8(nvs_handle_t,const char *,uint8_t *);
esp_err_t nvs_get_u16(nvs_handle_t,const char *,uint16_t *);
esp_err_t nvs_get_u32(nvs_handle_t,const char *,uint32_t *);
esp_err_t nvs_get_i32(nvs_handle_t,const char *,int32_t *);
esp_err_t nvs_set_blob(nvs_handle_t,const char *,const void *,size_t);
esp_err_t nvs_commit(nvs_handle_t);
""",
}


class ToolTests(unittest.TestCase):
    def test_wire(self):
        self.assertEqual(tool.encode_patch({"device_cfg": {"protocol": 1}}), b"CFG2\x01\x0e\x02\x01\x00\x01")
        self.assertEqual(tool.encode_patch({"wifi_cfg": {"ssid": "abc"}})[-4:], b"abc\0")

    def test_invalid(self):
        for config in ({}, {"bogus": {"token": "secret"}}, {"local_cfg": {"private_lab": 2}},
                       {"device_cfg": {"protocol": True}}, {"erp_cfg": {"base_url": "http://bad"}},
                       {"cell_cfg": {"rx": -1}}, {"wifi_cfg": {"ssid": "a\0b"}}):
            with self.subTest(config=config), self.assertRaises(ValueError):
                tool.encode_patch(config)

    def test_setup_field_boundaries_and_serialization(self):
        key = ''.join(chr(0x21 + i % 94) for i in range(192))
        wire = tool.encode_patch({"erp_cfg": {"token": key}})
        self.assertEqual(wire[:9], b"CFG2\x01\x0a\x01\xc1\x00")
        self.assertEqual(wire[9:], key.encode("ascii") + b"\0")
        for value in (key + "X", "a" * 31, " " + "a" * 31, "a" * 31 + "\x7f", "a" * 31 + "é"):
            with self.subTest(value=repr(value)), self.assertRaises(ValueError):
                tool.encode_patch({"erp_cfg": {"token": value}})
        origin = "https://" + "a" * 63 + "." + "b" * 55
        self.assertEqual(len(origin), 127)
        self.assertEqual(tool.validate("erp_cfg", "base_url", origin)[2], origin.encode() + b"\0")
        for value in (origin + "b", "https://a" + "b" * 63, "https://127.0.0.1", "https://[::1]",
                      "https://a:443", "https://a/", "https://a?b", "https://a#b", "https://u@a",
                      "https://a..b", "https://-a.b", "https://a-.b", "https://a.", "https://."):
            with self.subTest(origin=value), self.assertRaises(ValueError):
                tool.validate("erp_cfg", "base_url", value)
        self.assertEqual(tool.validate("erp_cfg", "site_id", "s" * 32)[2], b"s" * 32 + b"\0")
        with self.assertRaises(ValueError):
            tool.validate("erp_cfg", "site_id", "s" * 33)

    def test_nonempty_apn_is_explicitly_unsupported(self):
        with self.assertRaisesRegex(ValueError, r"nonempty cell_cfg\.apn.*unsupported"):
            tool.encode_patch({"cell_cfg": {"apn": "private.operator"}})
        # Explicit empty is an operator-authorized change to default policy;
        # missing APN in unrelated patches never erases existing legacy APN.
        self.assertEqual(tool.encode_patch({"cell_cfg": {"apn": ""}})[-1:], b"\0")
        self.assertEqual(tool.encode_patch({"local_cfg": {"private_lab": 0}})[4], 1)

    def test_duplicate_json(self):
        with tempfile.TemporaryDirectory() as d:
            source = Path(d) / "input.json"
            source.write_text('{"wifi_cfg":{"ssid":"a","ssid":"b"}}')
            with self.assertRaises(ValueError):
                tool.load_private_json(source)

    def test_patch_is_not_apply(self):
        with tempfile.TemporaryDirectory() as d:
            source, output = Path(d) / "input.json", Path(d) / "output.json"
            source.write_text('{"local_cfg":{"private_lab":0}}')
            tool.main(["patch", "--input", str(source), "--expected-revision", "7", "--output", str(output)])
            doc = json.loads(output.read_text())
            self.assertEqual(doc["expected_revision"], 7)
            self.assertNotIn("token", doc)
            with self.assertRaises(SystemExit):
                tool.main(["patch", "--input", str(source), "--expected-revision", "7", "--output", str(output)])

    def test_init_requires_explicit_destructive_confirmation(self):
        with self.assertRaises(SystemExit):
            tool.main(["init-image", "--output-dir", "must-not-be-created"])

    def test_serial_requires_exact_ack(self):
        class FakePort:
            def __init__(self, response):
                self.response = response
                self.sent = b""
            def __enter__(self):
                return self
            def __exit__(self, *args):
                return False
            def reset_input_buffer(self):
                pass
            def write(self, data):
                self.sent = data
            def flush(self):
                pass
            def read(self, count):
                response, self.response = self.response, b""
                return response
        args = SimpleNamespace(port="FAKE", baud=115200, timeout=12)
        for response, success in ((b"CFG_OK 2 reboot_required\n", True),
                                  (b"CFG_OK 3 reboot_required\n", False),
                                  (b"boot successful\n", False),
                                  (b"CFG_ERROR rejected_or_uncertain\n", False)):
            port = FakePort(response)
            with self.subTest(response=response), mock.patch.dict(sys.modules, {"serial": SimpleNamespace(Serial=lambda *a, **k: port)}), mock.patch.object(tool.time, "monotonic", side_effect=[0, 0, 100]):
                if success:
                    tool.serial_exchange(args, "config-update secret 1 wire", r"CFG_OK 2 reboot_required")
                else:
                    with self.assertRaises(ValueError):
                        tool.serial_exchange(args, "config-update secret 1 wire", r"CFG_OK 2 reboot_required")
                self.assertEqual(port.sent, b"config-update secret 1 wire\n")

    def test_wire_ids_match_real_c(self):
        import re
        source = (ROOT / "main/config_store.c").read_text()
        table = source.split("static const field_t fields[] = {", 1)[1].split("};", 1)[0]
        pairs = re.findall(r'\{"([a-z_]+)","([a-z_]+)",', table)
        self.assertEqual(pairs, [f[:2] for f in tool.FIELDS])

    def test_real_c_store(self):
        cc = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
        if not cc:
            self.fail("host C compiler required (CC); run in WSL if necessary")
        with tempfile.TemporaryDirectory(prefix="config-test-") as d:
            build = Path(d)
            for name, text in STUBS.items():
                (build / name).write_text(text)
            exe = build / ("test.exe" if os.name == "nt" else "test")
            sanitizer_flags = (["-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
                               if os.environ.get("CONFIG_STORE_SANITIZERS") == "1" else [])
            subprocess.run([cc, *sanitizer_flags, "-std=c11", "-Wall", "-Wextra", "-Werror", "-DCONFIG_STORE_HOST_TEST",
                            "-I", str(build), "-I", str(ROOT / "main"), str(ROOT / "tests/test_config_store.c"), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
