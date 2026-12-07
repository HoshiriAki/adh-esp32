# ESP32 OTA update / ADH ISP boundary

## Hardware evidence, not assumptions

- [ADH programming instructions](../../../adh814e/README.md#L250-L255): STC8G2K48S4, UART1 P3.0/P3.1, 24 MHz IRC, cold-start download using STC-ISP. [Verified pinout](../../../adh814e/PINOUT_TODO.md#L90-L96) distinguishes runtime UART3/RS485 from the reserved UART1 ISP port. No repository document specifies a supported STC ISP framing/handshake, ESP-controlled power/reset/boot-entry circuit, or validated UART1 electrical harness.
- [Board configuration](../../../adh814e/board_config.h#L95-L105) explicitly says the supposedly safe-off physical MOSFET state is NOT proven. `outputs_inhibited` requires verified physical isolation; clearing a software output word is not sufficient.
- [YN038 vendor inventory](../../../../hardware/yn038-esp32s3dev/README.md) identifies actual schematic/module datasheets but does NOT establish the purchased module flash size or PSRAM option. Do not infer N16R8 from the old SDK defaults. No device or eFuse was operated during this work.

## Opt-in migration layout

[New partition table](../partitions.ota.csv) preserves deployed ERP factory (0x10000/1 MiB), gateway_cfg (0x110000/0x6000), otadata (0x116000/0x2000) and ota_0 (0x120000/2 MiB); adds **event_log** NVS at **0x118000/0x8000 (32 KiB)** in the previously unused gap, and ota_1 at 0x320000/2 MiB. The independent event-log partition keeps bounded telemetry snapshots from exhausting default NVS/ERP operation-history space; no existing partition moves and no legacy events are auto-migrated. End is 0x520000; selected supported flash configuration is **at least 8 MiB**, verified at runtime through `esp_flash_get_size`. Both slots must exist. Original single-slot table is insufficient and rejected.

[OTA SDK overlay](../sdkconfig.ota.defaults) enables native rollback. This is NOT an over-the-air partition migration: perform a separately authorized **wired** migration with configuration backup/restore and read-only capacity identification first. Do not erase NVS, rewrite the running partition, or silently enable this layout on unknown hardware. The retained 1 MiB factory partition must contain a purpose-built recovery app that actually fits; the full gateway image may not fit. Build-size verification is mandatory.

### Build result is not a safe factory flash bundle

The integration build reported production app size **0x118450 bytes**, exceeding the retained factory size **0x100000** by **0x18450**. Both 2 MiB OTA slots can contain it. The new full image is **for ota_0/ota_1 only**, not a factory recovery image. **Do not run default `idf.py flash` with this layout**: generated default app flash arguments may point at factory **0x10000**, overwriting into the preserved configuration region. A partition-size warning must not be treated as permission to flash.

[Offline manifest generator](../tests/ota_flash_manifest.py) prints a review-only app-only flash plan without accessing any device. It requires independently confirmed installed-layout SHA-256, active slot, and retained factory recovery SHA-256; only an inactive ota_0/ota_1 destination is allowed. It refuses running-slot writes and explicitly excludes partition-table/bootloader/otadata/NVS/factory/eFuse. The plan does **not** activate the slot or replace the remote OTA manifest. Its SHA inventory records local artifact identity; it is not publisher authentication.

No exact <=1 MiB recovery binary/hash and no complete wired migration bundle are delivered by this task. **Fresh-device provisioning / partition migration remains BLOCKED pending a separately verified compatible small factory recovery image, its exact hash, configuration backup/restore and activation procedure.** Do not invent a recovery digest or claim the current single production binary is a usable full-board flash package. Existing devices with a separately verified retained recovery and the already-migrated layout can use the authenticated app-only OTA path.

No secure-boot, flash-encryption or hardware anti-rollback provisioning is performed. `CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK` is explicitly rejected at compilation because the IDF health-confirm API would otherwise update a secure-version eFuse. The R1 Owner decision removes ESP32 OTA publisher-signature authentication; SHA-256 only detects a mismatch against the delivered manifest and does not protect against a server that replaces both manifest and image. This is an intentional project-scope trade-off.

## ESP32 OTA manifest and integrity contract (R1 unsigned mode)

**Owner decision, 2026-12-08:** ESP32 application OTA kind=1 does not authenticate the firmware publisher. There is no RSA key pair, digital signature, pinned public key, signing private key, PKI, or external release-policy header. Do not generate or request OTA release keys.

The device uses the existing authenticated WSS session for OTA_AVAILABLE notification and the existing TLS/HTTPS transport for image download. These authenticate/protect the configured connection, not the firmware publisher. SHA-256 checks that downloaded image bytes match the digest in the manifest. If a server/storage operator or compromise changes both manifest and image and supplies a matching digest, the device cannot detect that. This limitation is explicitly accepted.

The manifest is an unsigned JSON object with exactly these fields:

```json
{
  "kind": 1,
  "release_counter": 2,
  "image_size": 123456,
  "model": 1,
  "target": "YN038-V1.1",
  "version": "1.0.1",
  "url": "https://same-origin.example/firmware/app.bin",
  "sha256": "64 lowercase hex characters"
}
```

The values above are structural examples only. The production [YN038 overlay](../sdkconfig.r1.yn038.defaults) selects `CAB_R1_OTA_YN038_V11`; [compiled metadata](../main/ota_release_policy.h) maps the board revision confirmed by [PR #23 archive](../release/huangpu-20261205/README.md) to `YN038-V1.1` and uses ESP-IDF's actual `ESP_CHIP_ID_ESP32S3` (`0x0009`) as the native image discriminator. This numeric OTA model is distinct from an authenticated principal's provisioned model/revision strings; the SDK binds that actual principal explicitly to the target/model pair. `version` is the real `esp_app_desc_t.version`; the local compiled release counter starts at 1 and advances for each subsequent application release. Counter is ordinary release metadata and a downgrade guard against stale/accidental delivery, not a security boundary.

`ota_manifest_encode` may retain the existing **392-byte** canonical `ADHUPD1\0` encoding for deterministic C/Node field equality:

| Offset | Size | Meaning |
|---:|---:|---|
| 0 | 8 | bytes `41 44 48 55 50 44 31 00` (`ADHUPD1` + NUL) |
| 8 | 4 | image kind: 1 ESP32; uint32 big-endian |
| 12 | 4 | release_counter; uint32 big-endian |
| 16 | 4 | exact image_size; uint32 big-endian |
| 20 | 4 | model discriminator from the actual profile; uint32 big-endian |
| 24 | 48 | exact board/hardware-revision target, NUL-terminated and zero-padded |
| 72 | 32 | version, NUL-terminated and zero-padded |
| 104 | 256 | HTTPS URL, NUL-terminated and zero-padded |
| 360 | 32 | SHA-256 of exact downloaded image bytes |

This canonical byte sequence is **not signed or authenticated**. Keep it only if useful for stable cross-language serialization/tests; otherwise the implementation may simplify it in one coordinated C/TypeScript protocol change. The JSON object contains no `signature` field. The device validates bounded printable fields, kind=1, exact target/model, version/counter relationship, URL policy, image size and SHA-256 format. After streaming, it verifies exact byte count and recomputed SHA-256, then lets ESP-IDF validate native image format, chip compatibility, project name and version.

Do not retain kind=1 RSA verification, RSA public-key parsing, signature-size fields, signing APIs, release-key fixtures or a formal-build dependency on `ADH_OTA_RELEASE_HEADER`. Do not replace them with HMAC or another publisher-authentication scheme. Keep ordinary WSS device session authentication and TLS/HTTPS transport.

## WSS notification and shared HTTPS image transport

R1 receives `OTA_AVAILABLE` through the existing authenticated WSS control channel. The announcement carries the unsigned manifest described above. Do not call `server_session_post("firmware/manifest",...)`, add a periodic manifest poll, or create a legacy polling fallback. When no update is available, the server simply sends no OTA_AVAILABLE message; device status and release metadata remain available through the normal WSS status/sync path.

The image is downloaded through the existing HTTPS transport and authenticated device/image endpoint. Verify TLS certificate and hostname, use the existing device/session credentials where required by the current image endpoint, reject redirects and cross-origin URLs, bound timeout/response sizes, and bind the transfer to one immutable network generation and WSS session generation. A generation/session change aborts the current transaction without changing the boot partition. Do not introduce a second device identity, CA policy, auth store or background HTTP control client. HTTPS is only the OTA image data path, never a command or task-polling path.

The Server SDK's `OtaProvider` selects an immutable image for the authenticated device principal and returns its unsigned manifest. Before sending bytes, the SDK checks same HTTPS origin, exact immutable path, image length and SHA-256. The device repeats the length and digest check independently. No release signing key or signature API exists in the kind=1 OTA path.

## ESP32 transaction and rollback

1. Validate manifest kind, target, model, version, release counter, URL and image-size bounds BEFORE flash erase, open, or maintenance lease. No signature check is performed.
2. Reject unconfirmed pending application, absent dual slots, undersized flash, image larger than destination, or rollback-disabled build.
3. Acquire nonblocking exclusive ADH maintenance lease; prevent probe/dispense/other ISP operations. All acquired exit paths release in the same task.
4. Open shared HTTPS stream; `esp_ota_begin` on inactive slot only. Stream in 1024-byte buffers, checking generation after every read, exact length, rolling SHA-256; EOF/extra byte/error/stale generation abort without changing the boot partition.
5. `esp_ota_end` performs native image validation. Check image project/version, check generation again, then `esp_ota_set_boot_partition`. Service reboots only on successful commit. No automatic retransmit of physical lock commands occurs.
The service emits bounded credential-free `RUNTIME_EVENT_OTA` JSON for `install_started`, `manifest_decode_failed`/`manifest_rejected`, `install_failed`, and `boot_partition_committed`. Start/failure events use nonblocking `event_journal_submit`. Before reboot the non-control worker makes one synchronous `event_journal_append` attempt for boot commit; a full/broken journal is not retried and cannot cause another install. Every such payload explicitly says `boot_health_confirmed:false`: image write/boot selection is NOT evidence of a successful new boot. Append failure means no durable event is promised.

6. On next boot `ota_manager_pending` identifies `PENDING_VERIFY`. Main must run bounded configuration/storage/task self-tests and `ota_manager_confirm_health(true)` only after success. ADH online is not mandatory. Failure/timeout calls `ota_manager_confirm_health(false)` for native rollback+reboot. Unexpected reset while pending is handled by IDF bootloader rollback. A known-good factory/previous valid slot must remain available. Do not mark healthy merely because `app_main` began.

Power loss before commit leaves the old boot selection; interrupted inactive slot is never selected. IDF redundant otadata provides boot-selection crash consistency. After commit/new boot, native rollback semantics apply. Real power-cut and watchdog boot tests remain required; host tests cannot prove flash electrical behavior.

## ADH package/state machine: honest fail-closed

[ADH ISP](../main/adh_isp.c) has no production package consumer. The host-only kind=2 simulator retains a distinct package and policy boundary, including fixture authentication, exact board/model/release counter, a **raw binary** ≤48 KiB and exact length/SHA-256. Its preflight models safe supply, verified target identity and physically inhibited outputs. ESP32 kind=1 manifests cannot enter that interface.

Production `adh_isp_run` **always returns ESP_ERR_NOT_SUPPORTED**; it never acquires hardware, resets/power-cycles the STC, sends ISP, erases or writes a target. Missing protocol cannot be enabled by a server flag. The host-only successful simulation is not successful physical programming, and no current production signing key is required for this disabled path.

The host-only semantic simulator covers ENTERING -> IDENTIFYING -> ERASING -> PROGRAMMING (128-byte chunks) -> VERIFYING -> REBOOTING -> COMPLETE, with explicit FAILED/CANCELLED terminal states, maintenance exclusion and accurate programmed byte count. It operates against an in-memory fake flash, not fabricated STC frames. It is only compiled with `ADH_ISP_HOST_SIM`; defining that on `ESP_PLATFORM` is a compile error. Production object exports no simulator entry point. These are simulated state-machine results, **not a hardware ISP claim**.

**This kind=2 STC ISP boundary is separate from the 2026-12-08 ESP32 kind=1 OTA decision.** Before production ISP can exist, obtain authenticated vendor protocol and validate UART1 wiring/levels, cold-start power/reset circuit, output isolation, boot entry/identity/erase/write/readback/exit, interruption recovery and permitted timing; then separately review/implement an actual backend. Until then cold-start STC-ISP is a manual authorized wired operation only.

## Validation

Run the existing ISP-specific suite from the project root: `python firmware/esp32/esp32_002_local/tests/test_ota_isp.py`. It may continue to exercise the separate disabled kind=2 ADH ISP validation/simulator boundary. That test suite does not justify retaining RSA authentication in ESP32 application OTA kind=1.

The R1 kind=1 OTA suite must exercise the actual C manager/service and Node SDK without generating or requiring RSA keys. Cross-language tests verify the unsigned manifest fields/canonical encoding, target/model/version/counter checks, exact image length and SHA-256 agreement. Fault-inject read/erase-begin/write/end/description/boot-commit errors, truncated/extra/tampered streams, generation expiry, maintenance busy, insufficient flash/slots, pending health confirmation/failure, strict JSON/duplicate/truncation/fraction/decoded-NUL/depth rejection, WSS OTA_AVAILABLE delivery, HTTPS image install, expired session/legacy-mode rejection and throttling. Verify that changing image bytes without updating the manifest digest is rejected; do not claim this detects coordinated manifest+image replacement.

No hardware is touched by host tests. Device power-cut, actual server interoperability, physical partition migration and hardware rollback qualification remain field acceptance work. Exact target IDF headers/build remain the authority for integration.

## References

IDF native API behavior was checked against [Espressif esp_ota_ops.c v5.5.2](https://github.com/espressif/esp-idf/blob/v5.5.2/components/app_update/esp_ota_ops.c), including factory state returning NOT_SUPPORTED, handle lifetime at end, and the anti-rollback health API's eFuse side effect. Exact target IDF headers/build should remain the authority for integration.
