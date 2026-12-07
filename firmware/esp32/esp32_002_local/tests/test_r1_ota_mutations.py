#!/usr/bin/env python3
"""Mutation checks for the actual R1 kind-1 OTA manager against host-only ESP A/B mocks.

No downloads, hardware, Git writes or deployment. Set MBEDTLS_INCLUDE and
MBEDCRYPTO_ARCHIVE to matching headers and a host-built static archive, or set
MBEDTLS_SOURCE to a local mbedTLS 2.28.x source directory. Set CC if needed.
Mutated source is temporary and outside the checkout; it is never installed.
"""
import argparse
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT.parents[2]
APIS = ("base", "observed")
DIRECTIONS = ("a", "b")
FAIL_EXIT = 91

STUBS = {
    "sdkconfig.h": "#define CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE 1\n",
    "esp_err.h": """#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_INVALID_VERSION 0x10a
#define ESP_ERR_INVALID_CRC 0x109
""",
    "esp_app_desc.h": """#pragma once
#include <stdint.h>
typedef struct { char project_name[32]; char version[32]; uint8_t app_elf_sha256[32]; } esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
""",
    "esp_flash.h": """#pragma once
#include <stdint.h>
#include "esp_err.h"
esp_err_t esp_flash_get_size(void *, uint32_t *);
""",
    "esp_ota_ops.h": """#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_app_desc.h"
#include "esp_err.h"
typedef struct { uint32_t address, size; int subtype; } esp_partition_t;
typedef unsigned esp_ota_handle_t;
typedef int esp_ota_img_states_t;
#define ESP_PARTITION_TYPE_APP 0
#define ESP_PARTITION_SUBTYPE_APP_FACTORY 0
#define ESP_PARTITION_SUBTYPE_APP_OTA_0 16
#define ESP_PARTITION_SUBTYPE_APP_OTA_1 17
#define ESP_OTA_IMG_PENDING_VERIFY 1
#define ESP_OTA_IMG_VALID 2
#define ESP_OTA_IMG_INVALID 3
#define ESP_OTA_IMG_ABORTED 4
#define ESP_ERR_OTA_VALIDATE_FAILED 0x1503
#define ESP_ERR_OTA_SELECT_INFO_INVALID 0x1502
const esp_partition_t *esp_ota_get_running_partition(void);
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *);
const esp_partition_t *esp_partition_find_first(int, int, const char *);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void);
esp_err_t esp_ota_begin(const esp_partition_t *, size_t, esp_ota_handle_t *);
esp_err_t esp_ota_write(esp_ota_handle_t, const void *, size_t);
esp_err_t esp_ota_end(esp_ota_handle_t);
esp_err_t esp_ota_abort(esp_ota_handle_t);
esp_err_t esp_ota_get_partition_description(const esp_partition_t *, esp_app_desc_t *);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *);
""",
}


@dataclass(frozen=True)
class Mutation:
    category: str
    name: str
    case: str
    marker: str
    edits: tuple
    apis: tuple = APIS


BOOT = "    err = esp_ota_set_boot_partition(dest);\n"
NATIVE_END = "    err = esp_ota_end(handle); /* consumes handle even on failure */\n"
NATIVE_DESC = "    err = esp_ota_get_partition_description(dest, &desc);\n"
ERR_GATE = "    if (err != ESP_OK) goto cleanup;\n"

# One named functional fault per build; replacements are exact and anchored.
# An anchor drift is a test error, not proof that the guard is covered.
MUTATIONS = (
    Mutation("digest", "sha-compare", "sha", "native-end-before-digest-acceptance", (
        ("    if (memcmp(digest, m->sha256, 32)) { err = ESP_ERR_INVALID_CRC; goto cleanup; }\n", ""),
    )),
    Mutation("length", "extra-before-write", "extra", "write-past-declared-length", (
        ("if ((size_t)n > sizeof buffer || (uint32_t)n > m->image_size - received)",
         "if ((size_t)n > sizeof buffer)"),
        # After removing the guard, the receiving counter remains used at EOF.
    )),
    Mutation("length", "exact-at-eof", "short", "native-end-before-exact-length", (
        ("    if (received != m->image_size) { err = ESP_ERR_INVALID_SIZE; goto cleanup; }\n", ""),
    )),
    Mutation("target-model", "target-match", "target", "policy-rejection-before-io", (
        ("strcmp(m->target, policy->target) || ", ""),
    )),
    Mutation("target-model", "model-match", "model", "policy-rejection-before-io", (
        (" || m->model != policy->model", ""),
    )),
    Mutation("running-policy", "running-version", "running-version", "policy-rejection-before-io", (
        (" || !strcmp(m->version, policy->running_version)", ""),
    )),
    Mutation("running-policy", "release-counter", "counter", "policy-rejection-before-io", (
        ("m->release_counter <= policy->running_release || ", ""),
    )),
    Mutation("write-slot", "wrong-write-slot", "normal", "active-or-unapproved-slot-write", (
        ("err = esp_ota_begin(dest, m->image_size, &handle);",
         "err = esp_ota_begin(running, m->image_size, &handle);"),
    )),
    Mutation("boot-commit", "wrong-boot-slot", "normal", "incorrect-boot-slot", (
        (BOOT, "    err = esp_ota_set_boot_partition(running);\n"),
    )),
    Mutation("boot-commit", "premature-commit", "normal", "boot-before-prerequisites", (
        (BOOT, ""),
        (NATIVE_END, BOOT + ERR_GATE + NATIVE_END),
    )),
    Mutation("boot-commit", "ignore-native-end", "native-end", "boot-attempt-after-native-end-failure", (
        (NATIVE_END + "    begun = false;\n" + ERR_GATE, NATIVE_END + "    begun = false;\n"),
    )),
    Mutation("boot-commit", "ignore-native-description", "native-description",
             "boot-attempt-after-native-description-failure", ((NATIVE_DESC + ERR_GATE, NATIVE_DESC),)),
    Mutation("boot-commit", "ignore-embedded-version", "embedded-version",
             "boot-attempt-after-embedded-version-mismatch", (
        (" ||\n        strncmp(desc.version, m->version, sizeof desc.version)", ""),
    )),
    Mutation("boot-commit", "ignore-native-select", "native-boot", "native-boot-failure-reported-as-success", (
        (BOOT, "    (void)esp_ota_set_boot_partition(dest);\n    err = ESP_OK;\n"),
    )),
    Mutation("boot-commit", "ignore-observer-refusal", "observer-refusal", "boot-attempt-after-observer-refusal", (
        ("        err = observer->integrity_checked(observer->ctx, &image);\n"
         "        if (err != ESP_OK) goto cleanup;\n", "        err = observer->integrity_checked(observer->ctx, &image);\n"),
    ), ("observed",)),
)


def digest(contents):
    return hashlib.sha256(contents).hexdigest()


def fixture_header():
    stream = bytes((i * 29 + 17) % 256 for i in range(49))
    # Give each length a digest of its exact actual stream, so an unrelated
    # hash mismatch cannot accidentally save the exact-length tests.
    arrays = {
        "fixture_bytes": stream,
        "fixture_full_sha": hashlib.sha256(stream[:-1]).digest(),
        "fixture_short_sha": hashlib.sha256(stream[:-2]).digest(),
        "fixture_extra_sha": hashlib.sha256(stream).digest(),
    }
    return "".join(f"static const unsigned char {name}[] = {{{','.join(map(str, data))}}};\n"
                   for name, data in arrays.items())


def apply_mutation(source, mutation):
    updated = source
    for before, after in mutation.edits:
        hits = updated.count(before)
        if hits != 1:
            raise RuntimeError(f"{mutation.name}: expected exactly one source anchor, found {hits}")
        updated = updated.replace(before, after, 1)
    if updated == source:
        raise RuntimeError(f"{mutation.name}: mutation did not change source")
    return updated


def compile_cmd(build, steps, purpose):
    proc = subprocess.run(steps, cwd=build, capture_output=True, text=True, timeout=90)
    if proc.returncode:
        raise RuntimeError(f"{purpose}: compile/link exited {proc.returncode}; not a detected mutation\n"
                           f"{proc.stdout}{proc.stderr}")


def run_case(build, exe, api, case, direction, marker=None):
    proc = subprocess.run([str(exe), api, case, direction], cwd=build,
                          capture_output=True, text=True, timeout=10)
    expected_out = "" if marker else f"PASS R1_OTA_BASELINE {api} {case} {direction}\n"
    expected_err = f"FAIL R1_OTA_MUTATION {api} {case} {marker}\n" if marker else ""
    expected_exit = FAIL_EXIT if marker else 0
    if (proc.returncode, proc.stdout, proc.stderr) != (expected_exit, expected_out, expected_err):
        raise RuntimeError(f"{exe.stem} [{api}/{case}/{direction}]: expected exit {expected_exit}, "
                           f"stdout={expected_out!r}, stderr={expected_err!r}; got exit {proc.returncode}, "
                           f"stdout={proc.stdout!r}, stderr={proc.stderr!r}")
    return {"api": api, "case": case, "running": direction, "exit": proc.returncode,
            "line": (proc.stderr or proc.stdout).rstrip("\n")}


def get_crypto(args):
    if args.mbedtls_include or args.mbedcrypto_archive:
        if not (args.mbedtls_include and args.mbedcrypto_archive):
            raise RuntimeError("set both MBEDTLS_INCLUDE and MBEDCRYPTO_ARCHIVE")
        include = args.mbedtls_include.resolve(strict=True)
        inputs = [args.mbedcrypto_archive.resolve(strict=True)]
    elif args.mbedtls_source:
        source = args.mbedtls_source.resolve(strict=True)
        include = source / "include"
        inputs = [source / "library" / name for name in ("sha256.c", "platform_util.c")]
    else:
        raise RuntimeError("set MBEDTLS_INCLUDE + MBEDCRYPTO_ARCHIVE, or MBEDTLS_SOURCE; no network fallback")
    for item in [include / "mbedtls" / "sha256.h", include / "mbedtls" / "version.h", *inputs]:
        if not item.is_file():
            raise RuntimeError(f"missing crypto input: {item}")
    return include, inputs


def execute(build, args):
    files = list((ROOT / "main" / name) for name in ("ota_manager.c", "ota_manager.h", "erp_https.h"))
    files.extend((Path(__file__).resolve().with_suffix(".c"), Path(__file__).resolve()))
    snapshots = {file: file.read_bytes() for file in files}
    for file in files[:-1]:
        (build / file.name).write_bytes(snapshots[file])
    for name, content in {**STUBS, "r1_mutation_fixture.h": fixture_header()}.items():
        (build / name).write_text(content, encoding="ascii")
    print(f"R1_OTA_MUTATION_WORKDIR {build}", flush=True)
    inputs = {file.name: digest(data) for file, data in snapshots.items()}
    print(f"R1_OTA_MANAGER_SHA256 {inputs['ota_manager.c']}", flush=True)

    include, crypto_inputs = get_crypto(args)
    cmd = [*shlex.split(args.cc, posix=os.name != "nt"), "-std=c11", "-Wall", "-Wextra", "-Werror",
           "-DCONFIG_CAB_R1_WSS=1", "-I", str(build), "-I", str(include)]
    fixture = build / "fixture.o"
    compile_cmd(build, [*cmd, "-c", files[-2].name, "-o", str(fixture)], "platform fixture")
    links = []
    for crypto in crypto_inputs:
        if crypto.suffix == ".c":
            obj = build / (crypto.stem + ".o")
            compile_cmd(build, [*cmd, "-c", str(crypto), "-o", str(obj)], crypto.name)
            links.append(str(obj))
        else:
            links.append(str(crypto))

    def build_manager(name, source_file):
        exe = build / (name + (".exe" if os.name == "nt" else ""))
        compile_cmd(build, [*cmd, str(source_file), str(fixture), *links, "-o", str(exe)], name)
        return exe

    baseline = build_manager("baseline", build / "ota_manager.c")
    baseline_results = []
    for api in APIS:
        cases = dict.fromkeys(["normal"] + [m.case for m in MUTATIONS if api in m.apis])
        for direction in DIRECTIONS:
            for case in cases:
                baseline_results.append(run_case(build, baseline, api, case, direction))
        print(f"PASS baseline {api}: {len(cases) * len(DIRECTIONS)} scenarios", flush=True)

    source = snapshots[files[0]].decode("utf-8").replace("\r\n", "\n")
    mutation_results = []
    for mutation in MUTATIONS:
        mutant = build / (mutation.name + ".c")
        payload = apply_mutation(source, mutation).encode("utf-8")
        mutant.write_bytes(payload)
        exe = build_manager(mutation.name, mutant)
        results = [run_case(build, exe, api, mutation.case, direction, mutation.marker)
                   for api in mutation.apis for direction in DIRECTIONS]
        mutation_results.append({"category": mutation.category, "name": mutation.name,
                                 "source_sha256": digest(payload), "results": results})
        print(f"KILLED {mutation.category}/{mutation.name}: {len(results)} x {FAIL_EXIT} "
              f"[{results[0]['line']}]", flush=True)
        # The enclosing TemporaryDirectory removes all generated source and binaries.

    if any(file.read_bytes() != snapshot for file, snapshot in snapshots.items()):
        raise RuntimeError("test inputs changed during run; rerun against stable sources")
    evidence = {"inputs": inputs, "crypto": {p.name: digest(p.read_bytes()) for p in crypto_inputs},
                "baseline": baseline_results, "mutants": mutation_results}
    category_count = len({m.category for m in MUTATIONS})
    kills = sum(len(m["results"]) for m in mutation_results)
    print(f"PASS {len(baseline_results)} baseline runs; {len(MUTATIONS)} mutants across "
          f"{category_count} categories; {kills} exact assertion exits", flush=True)
    payload = json.dumps(evidence, sort_keys=True).encode("ascii")
    if args.evidence_output:
        path = args.evidence_output.resolve()
        if path == REPO or REPO in path.parents:
            raise RuntimeError("mutation evidence must be outside the checkout")
        with path.open("xb") as stream:
            stream.write(payload)
    print("R1_OTA_MUTATION_EVIDENCE_SHA256 " + digest(payload), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    parser.add_argument("--mbedtls-include", type=Path, default=os.environ.get("MBEDTLS_INCLUDE"))
    parser.add_argument("--mbedcrypto-archive", type=Path, default=os.environ.get("MBEDCRYPTO_ARCHIVE"))
    parser.add_argument("--mbedtls-source", type=Path, default=os.environ.get("MBEDTLS_SOURCE"))
    parser.add_argument("--evidence-output", type=Path, help="new file outside the checkout for exact assertion evidence")
    args = parser.parse_args()
    base_dir = Path(tempfile.gettempdir()).resolve()
    if base_dir == REPO or REPO in base_dir.parents:
        parser.error("TMPDIR must be outside the checkout")
    with tempfile.TemporaryDirectory(prefix="r1-ota-mutations-", dir=base_dir) as tmp:
        execute(Path(tmp), args)


if __name__ == "__main__":
    main()
