# Issue 17 §2 — OTA manifest verification authority

## Scope and baseline

- Review baseline: `5875f8902419278040ea678d636b2a62e415ca81b40987992e4de0278d4418b6` (native Windows Git confirmed `HEAD=5875f89`; checkout initially clean).
- This change handles **only §2** of [Issue 17](https://github.com/HoshiriAki/adh-esp32/issues/17). No fixed-password task inputs or changes are used.
- Changed production files: [ota_service.c](firmware/esp32/esp32_002_local/main/ota_service.c), [ota_manager.c](firmware/esp32/esp32_002_local/main/ota_manager.c), [ota_manager.h](firmware/esp32/esp32_002_local/main/ota_manager.h).
- Focused tests: [test_ota_isp.c](firmware/esp32/esp32_002_local/tests/test_ota_isp.c), [test_ota_isp.py](firmware/esp32/esp32_002_local/tests/test_ota_isp.py). This document is the only other task file.

## Before / after evidence

### Removed duplicate complete manifest verification

At the baseline, the successful service call chain was:

```text
ota_service_tick
  ota_service_parse_manifest
    bounded JSON / field / lowercase-hex decoding
    ota_manifest_encode                         (structural decoding, no RSA)
  ota_manifest_verify                           (service.c:226)
    ota_manifest_encode
    target/model/release-counter/image-size policy
    mbedtls_pk_verify                            (RSA #1)
  ota_manager_install                           (service.c:238)
    ota_manifest_verify                         (manager.c:122)
      same encoding, policy and mbedtls_pk_verify (RSA #2)
    rollback / partition / maintenance / download / image checks
```

The service passes the same local manifest and trusted policy directly to the synchronous installer; there is no intervening mutation. The first complete verification therefore has no independent authority. It also cannot protect callers that invoke the installer directly.

After the change:

```text
ota_service_tick
  ota_service_parse_manifest                     (unchanged input boundary)
  ota_manager_install
    ota_manifest_verify                         (one authoritative call)
    rollback / partition / maintenance / download / image checks
```

The sole complete verification on the **ESP32 installation path** is now [ota_manager_install → ota_manifest_verify](firmware/esp32/esp32_002_local/main/ota_manager.c#L124). The existing [verifier](firmware/esp32/esp32_002_local/main/ota_manager.c#L59-L82) is unchanged: canonical encoding, target/model/release/size policy, pinned RSA key type/size and RSA signature verification remain together. Direct installer callers cannot skip it. The separate ADH ISP boundary is untouched; it is not an ESP32 installer preverification.

### Minimal error classification, not another verifier

`ESP_ERR_INVALID_CRC` can mean either invalid manifest signature or downloaded-image SHA mismatch. Mapping error codes alone would lose the previous final `manifest_rejected` versus `install_failed` distinction.

The [installer API](firmware/esp32/esp32_002_local/main/ota_manager.h#L55-L62) gains one optional `bool *manifest_rejected` output. It is initialized false before all early returns, becomes true **only** when the existing single entry verifier fails, and remains false for transport, rollback, partition, maintenance, image digest, native image validation and boot-commit failures. Return codes are unchanged. There is no new verifier, fallback, callback framework, or second installation entry point.

The [service](firmware/esp32/esp32_002_local/main/ota_service.c#L237-L249) uses that output for final status and event phase:

| Failure | Final status / event |
| --- | --- |
| JSON/field/hex/structural decoding | status `manifest_rejected`, event `manifest_decode_failed` (unchanged) |
| Installer manifest/policy/RSA rejection | `manifest_rejected` |
| Download/image SHA/native image/other installation failure | `install_failed` |
| Successful boot partition commit | `boot_committed` / `boot_partition_committed`; never boot-health confirmation |

Observable ordering note: `install_started` now denotes an **attempt to enter the installer**, not a claim that its manifest has passed. A structurally decoded but invalidly signed manifest can now emit `install_started` followed by `manifest_rejected`; previously the service preverification rejected it before this start event. Preserving that transient ordering would require adding an installer hook or repeating verification, neither warranted here. Final rejection phase and error remain specific. No failure is reported as signature acceptance or boot health.

## Independent authorities deliberately retained

| Boundary | Remaining concrete location |
| --- | --- |
| Response bound, nesting/NUL/trailing data, duplicate keys, numeric types/ranges, string lengths, kind, lowercase digest/signature hex and signature size | [ota_service_parse_manifest and helpers](firmware/esp32/esp32_002_local/main/ota_service.c#L54-L161), unchanged |
| Structural/canonical manifest decode (not a second RSA verifier) | [ota_manifest_encode call in parser](firmware/esp32/esp32_002_local/main/ota_service.c#L155-L158), unchanged |
| Authenticated command permission before GET; immutable manifest generation | [bound_open](firmware/esp32/esp32_002_local/main/ota_service.c#L162-L172), unchanged |
| Current generation plus base transport validity throughout download; short command lease may expire after authorized open | [bound_valid](firmware/esp32/esp32_002_local/main/ota_service.c#L178-L185), unchanged |
| Rollback-enabled build requirement, callback contract, pending boot-health check | [installer entry](firmware/esp32/esp32_002_local/main/ota_manager.c#L118-L131), unchanged except failure classification |
| Actual flash capacity, both OTA slots, inactive destination, slot capacity/address bounds | [partition checks](firmware/esp32/esp32_002_local/main/ota_manager.c#L132-L145), unchanged |
| Exclusive maintenance acquisition, same-owner release on all acquired exits | [acquire](firmware/esp32/esp32_002_local/main/ota_manager.c#L146), [cleanup](firmware/esp32/esp32_002_local/main/ota_manager.c#L195-L200), unchanged |
| Stream validity after open/read and before boot commit; exact byte count; streaming SHA-256 | [download loop and digest](firmware/esp32/esp32_002_local/main/ota_manager.c#L153-L181), [final validity](firmware/esp32/esp32_002_local/main/ota_manager.c#L193), unchanged |
| Native ESP image validation, project/version match before boot partition change, handle abort/close cleanup | [image finalization/boot commit](firmware/esp32/esp32_002_local/main/ota_manager.c#L182-L200), unchanged |
| Boot health and rollback/reboot API boundary | [ota_manager_pending / ota_manager_confirm_health](firmware/esp32/esp32_002_local/main/ota_manager.c#L92-L112), unchanged |

No TLS, HTTP transport, epoch, maintenance, rollback, partition, hardware, SDK, protocol, HTML/CSP or CMake implementation is changed.

## Focused test evidence

The tests compile the actual OTA manager/service and ADH ISP C sources with `gcc -std=c11 -Wall -Wextra -Werror`, actual mbedTLS 2.28.9 and cJSON 1.7.19; only ESP-IDF/device/session/event boundaries are faked. A linker `--wrap=mbedtls_pk_verify` counter calls through to the **real** RSA operation. The production crypto implementation is not instrumented or replaced.

Added/strengthened checks:

- Valid direct installer **and full service** each execute exactly one real RSA verification and commit successfully.
- Bad signature executes one RSA verification, rejects before maintenance/GET/write/boot and reports `manifest_rejected`.
- Wrong target/model/release counter/oversized image reject in the installer policy before RSA or side effects, including the full service flow.
- Direct installer also rejects wrong image kind and noncanonical target padding.
- Manifest classification output is initialized even on invalid transport callbacks; `NULL` output remains supported.
- Every existing streaming fault case retains one successful manifest verification but reports no manifest rejection. Actual downloaded-byte corruption causes `ESP_ERR_INVALID_CRC`, abort/cleanup, **no boot commit**, and service `install_failed` (not signature rejection).
- Additional parser field type/range/length, invalid kind, odd/short signature, invalid digest hex and uppercase signature hex cases reject before RSA or installation. Existing duplicate-key, malformed/truncated JSON, trailing-data, depth and decoded-NUL cases remain.
- Existing busy maintenance, missing slot, insufficient flash, pending rollback, healthy/unhealthy confirmation, read/write/begin/end/description/boot errors, truncation/oversize, generation/stream invalidation, 130-second command-lease expiry, unauthorized open, journal failure and no-update throttle tests are retained.
- Production ISP object still has no simulator entry point.

### Commands actually run

From native PowerShell in the worktree, first run (exit **0**):

```powershell
wsl -d Ubuntu-24.04 -- bash -lc 'cd /mnt/d/Socode/tmp/esp32/adh-esp32/.agents/worktrees/fixed-setup-password/.agents/worktrees/adh-redundancy-cleanup-17 && python3 firmware/esp32/esp32_002_local/tests/test_ota_isp.py'
```

The runner verified the public mbedTLS archive SHA-256:

```text
e4dbcf86a4fb31506482888560f02b161e0ecfb82fee0643abcfc86abee5817e
```

A verified source copy was then cached outside the checkout at `/home/hoshi/esp/cache/cleanup17-ota/mbedtls-2.28.9` for Root's reuse via `MBEDTLS_SOURCE`.

Final rerun after adding the invalid-transport output-initialization assertion:

```powershell
wsl -d Ubuntu-24.04 -- bash -lc 'cd /mnt/d/Socode/tmp/esp32/adh-esp32/.agents/worktrees/fixed-setup-password/.agents/worktrees/adh-redundancy-cleanup-17 && MBEDTLS_SOURCE=/home/hoshi/esp/cache/cleanup17-ota/mbedtls-2.28.9 python3 firmware/esp32/esp32_002_local/tests/test_ota_isp.py'
```

Final rerun result: exit **0**. Actual output:

```text
PASS app-only plan excludes factory/active slot and requires layout+recovery evidence
PASS canonical manifest, real RSA signatures, tamper/target/replay/hash rejection
PASS OTA streaming/abort/boot-commit ordering/generation/size/lock/rollback faults
PASS production ISP fail-closed, full simulated programming/verify and every-stage failure/cancel
PASS single installer RSA authority; manifest policy/signature rejection vs image SHA install failure
PASS OTA survives 130s command-lease expiry; generation/stream loss aborts; unauthorized open sends no GET
PASS strict JSON/NUL/depth validation and real manifest-poll/install/reboot service flow
PASS truthful OTA getter observes query/install/commit/failure/no-update and throttle preserves last check
ALL OTA/ISP HOST TESTS PASSED
PASS production ISP has no simulator entry point
```

Native `git diff --check` also returned exit **0**.

### Deliberately not run by this task

- Full host/sanitizer matrix and ESP-IDF 5.5.6 production/erp/lab/combined/recovery builds: **NOT_RUN here**; Root owns integrated qualification and was explicitly asked to avoid competing builds.
- Real hardware, serial, flash, deployment, Actions: **NOT_RUN**, prohibited by task scope.
- No commit/push performed. `HEAD` remains the review baseline; Root owns any integrated commit/tree evidence.
