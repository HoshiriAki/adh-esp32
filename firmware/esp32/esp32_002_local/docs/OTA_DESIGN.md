# Software-authenticated ESP32 OTA / ADH ISP boundary

## Hardware evidence, not assumptions

- [ADH programming instructions](../../../adh814e/README.md#L250-L255): STC8G2K48S4, UART1 P3.0/P3.1, 24 MHz IRC, cold-start download using STC-ISP. [Verified pinout](../../../adh814e/PINOUT_TODO.md#L90-L96) distinguishes runtime UART3/RS485 from the reserved UART1 ISP port. No repository document specifies a supported STC ISP framing/handshake, ESP-controlled power/reset/boot-entry circuit, or validated UART1 electrical harness.
- [Board configuration](../../../adh814e/board_config.h#L95-L105) explicitly says the supposedly safe-off physical MOSFET state is NOT proven. `outputs_inhibited` requires verified physical isolation; clearing a software output word is not sufficient.
- [YN038 vendor inventory](../../../../hardware/yn038-esp32s3dev/README.md) identifies actual schematic/module datasheets but does NOT establish the purchased module flash size or PSRAM option. Do not infer N16R8 from the old SDK defaults. No device or eFuse was operated during this work.

## Opt-in migration layout

[New partition table](../partitions.ota.csv) preserves deployed ERP factory (0x10000/1 MiB), gateway_cfg (0x110000/0x6000), otadata (0x116000/0x2000) and ota_0 (0x120000/2 MiB); adds **event_log** NVS at **0x118000/0x8000 (32 KiB)** in the previously unused gap, and ota_1 at 0x320000/2 MiB. The independent event-log partition keeps bounded telemetry snapshots from exhausting default NVS/ERP operation-history space; no existing partition moves and no legacy events are auto-migrated. End is 0x520000; selected supported flash configuration is **at least 8 MiB**, verified at runtime through `esp_flash_get_size`. Both slots must exist. Original single-slot table is insufficient and rejected.

[OTA SDK overlay](../sdkconfig.ota.defaults) enables native rollback. This is NOT an over-the-air partition migration: perform a separately authorized **wired** migration with configuration backup/restore and read-only capacity identification first. Do not erase NVS, rewrite the running partition, or silently enable this layout on unknown hardware. The retained 1 MiB factory partition must contain a purpose-built recovery app that actually fits; the full gateway image may not fit. Build-size verification is mandatory.

### Build result is not a safe factory flash bundle

The integration build reported production app size **0x118450 bytes**, exceeding the retained factory size **0x100000** by **0x18450**. Both 2 MiB OTA slots can contain it. The new full image is **for ota_0/ota_1 only**, not a factory recovery image. **Do not run default `idf.py flash` with this layout**: generated default app flash arguments may point at factory **0x10000**, overwriting into the preserved configuration region. A partition-size warning must not be treated as permission to flash.

[Offline manifest generator](../tests/ota_flash_manifest.py) prints a review-only app-only flash plan without accessing any device. It requires independently confirmed installed-layout SHA-256, active slot, and retained factory recovery SHA-256; only an inactive ota_0/ota_1 destination is allowed. It refuses running-slot writes and explicitly excludes partition-table/bootloader/otadata/NVS/factory/eFuse. The plan does **not** activate the slot or replace a signed remote OTA manifest. Its SHA inventory is not a signature.

No exact <=1 MiB recovery binary/hash and no complete wired migration bundle are delivered by this task. **Fresh-device provisioning / partition migration remains BLOCKED pending a separately verified compatible small factory recovery image, its exact hash, configuration backup/restore and activation procedure.** Do not invent a recovery digest or claim the current single production binary is a usable full-board flash package. Existing devices with a separately verified retained recovery and the already-migrated layout can use the authenticated app-only OTA path.

No secure-boot, flash-encryption or hardware anti-rollback provisioning is performed. `CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK` is explicitly rejected at compilation because the IDF health-confirm API would otherwise update a secure-version eFuse. Application signature checks protect the software update path, **not physical reflashing or malicious already-running firmware**.

## Authenticity contract v1

[Manager API](../main/ota_manager.h) uses a signed canonical manifest, not a naked SHA-256 or an HTTPS success response. Signature is **RSA PKCS#1 v1.5 SHA-256**, RSA >=2048 bits, signature <=512 bytes. Public key is pinned release-engineering input; it is never fetched from the manifest, ERP credentials, or ordinary configuration patch. Signing private keys never enter devices or this repository.

`ota_manifest_encode` emits exactly **392 bytes**:

| Offset | Size | Meaning |
|---:|---:|---|
| 0 | 8 | bytes `41 44 48 55 50 44 31 00` (`ADHUPD1` + NUL) |
| 8 | 4 | image kind: 1 ESP32, 2 ADH; uint32 big-endian |
| 12 | 4 | strictly increasing release_counter; uint32 big-endian |
| 16 | 4 | exact image_size; uint32 big-endian |
| 20 | 4 | release-policy model discriminator; uint32 big-endian |
| 24 | 48 | exact board/hardware-revision target, NUL-terminated and zero-padded |
| 72 | 32 | version, NUL-terminated and zero-padded |
| 104 | 256 | HTTPS URL, NUL-terminated and zero-padded |
| 360 | 32 | SHA-256 of exact downloaded image bytes |

Strings must be nonempty printable ASCII 0x21..0x7e; space, hidden suffixes, missing NUL, HTTP URLs, URL userinfo, fragment and backslash are rejected. Encode first, SHA-256 canonical bytes, sign that digest using the release private RSA key. Fields cannot be substituted without invalidating the signature. Image bytes additionally undergo exact size and hash verification. ESP-IDF validates native app format/chip compatibility; app description must match the running project name and manifest version.

Policy comes from [controlled release constants](../main/ota_release_policy.h): exact target/model, pinned PEM public key, compiled running counter. **Default constants are deliberately empty/zero: service refuses updates until provisioned.** Each new signed image MUST compile the same incremented running counter as its signed release counter; otherwise replay protection cannot survive reboot. A release CI check must enforce this. Optional stronger software NVS floor must be raised only after successful health confirmation, never while pending; it is not implemented by this manager. A physical recovery to old software can reset the software floor and is outside this threat model.

## Real server client and shared HTTPS

[OTA service](../main/ota_service.c) is called by the existing ERP network worker, uses `server_session_post("firmware/manifest",...)`, and obtains `https_ota_transport()` from the network agent. No second device identity, CA policy, auth store or background HTTP client is introduced. Strict v1 session required; legacy ERP mode disables OTA. Poll at most hourly after `available=false`; failures retry no earlier than five minutes. Calls run synchronously on the worker, not control/UART callbacks.

Endpoint: `POST /api/device/v1/firmware/manifest`, same origin and credentials as all other session endpoints. Request:

```json
{"schema":1,"session_id":"current-authenticated-session","target":"board-hw-rev","release_counter":12,"version":"1.2.0"}
```

No-update response: `{"schema":1,"available":false}`. Available response:

```json
{"schema":1,"available":true,"manifest":{"kind":1,"release_counter":13,"image_size":123456,"model":9,"target":"board-hw-rev","version":"1.3.0","url":"https://same-origin.example/firmware/app.bin","sha256":"64 lowercase hex characters","signature":"512 lowercase hex characters for a 2048-bit RSA signature"}}
```

Numbers are bounded integral uint32; SHA-256 is exactly 32 bytes; RSA signature is 256..512 bytes (key-dependent). Duplicate keys, trailing content, decoded NULs, nesting deeper than eight containers, oversized/truncated fields and invalid canonical encoding are rejected. JSON is a transport envelope: **only the 392-byte canonical data is signed**, not JSON serialization or the `available` boolean. The service accepts only kind=1; an ADH package must go through the separate disabled ISP path.

The network stream must verify TLS certificate + hostname, use ERP credentials, reject redirects and cross-origin URLs, bound timeout/response sizes, and stay bound to one immutable network generation. Service additionally binds its original server session generation through download and boot commit. Wi-Fi uses IDF HTTPS. Unproven modem SSL hostname validation is NOT replaced with an insecure AT fallback: cellular downloads fail closed until the network implementation has a proved authenticated transport.

## ESP32 transaction and rollback

1. Verify signature + board/model/version counter BEFORE flash erase, open, or maintenance lease.
2. Reject unconfirmed pending application, absent dual slots, undersized flash, image larger than destination, or rollback-disabled build.
3. Acquire nonblocking exclusive ADH maintenance lease; prevent probe/dispense/other ISP operations. All acquired exit paths release in the same task.
4. Open shared HTTPS stream; `esp_ota_begin` on inactive slot only. Stream in 1024-byte buffers, checking generation after every read, exact length, rolling SHA-256; EOF/extra byte/error/stale generation abort without changing the boot partition.
5. `esp_ota_end` performs native image validation. Check image project/version, check generation again, then `esp_ota_set_boot_partition`. Service reboots only on successful commit. No automatic retransmit of physical lock commands occurs.
The service emits bounded credential-free `RUNTIME_EVENT_OTA` JSON for `install_started`, `manifest_decode_failed`/`manifest_rejected`, `install_failed`, and `boot_partition_committed`. Start/failure events use nonblocking `event_journal_submit`. Before reboot the non-control worker makes one synchronous `event_journal_append` attempt for boot commit; a full/broken journal is not retried and cannot cause another install. Every such payload explicitly says `boot_health_confirmed:false`: image write/boot selection is NOT evidence of a successful new boot. Append failure means no durable event is promised.

6. On next boot `ota_manager_pending` identifies `PENDING_VERIFY`. Main must run bounded configuration/storage/task self-tests and `ota_manager_confirm_health(true)` only after success. ADH online is not mandatory. Failure/timeout calls `ota_manager_confirm_health(false)` for native rollback+reboot. Unexpected reset while pending is handled by IDF bootloader rollback. A known-good factory/previous valid slot must remain available. Do not mark healthy merely because `app_main` began.

Power loss before commit leaves the old boot selection; interrupted inactive slot is never selected. IDF redundant otadata provides boot-selection crash consistency. After commit/new boot, native rollback semantics apply. Real power-cut and watchdog boot tests remain required; host tests cannot prove flash electrical behavior.

## ADH package/state machine: honest fail-closed

[ADH ISP](../main/adh_isp.c) validates the same signature envelope with kind=2, exact board/model/release counter, a **raw binary** <=48 KiB, exact package length and SHA-256; callers must explicitly convert sparse Intel HEX using a trusted release tool before signing (a `.hex` text file is NOT flashed as binary). Preflight additionally requires safe supply, verified target identity, and physically inhibited outputs.

Production `adh_isp_run` **always returns ESP_ERR_NOT_SUPPORTED** after successful validation: it never acquires hardware, resets/power-cycles the STC, sends Modbus ISP fiction, erases or writes a target. Missing protocol cannot be enabled by a server flag. Successful firmware package validation is not a claim of successful programming. Caller-owned status tracks VALIDATING/READY/REJECTED and result. Reinitialization is explicit; no blind resume/retry after failed programming.

The host-only semantic simulator covers ENTERING -> IDENTIFYING -> ERASING -> PROGRAMMING (128-byte chunks) -> VERIFYING -> REBOOTING -> COMPLETE, with explicit FAILED/CANCELLED terminal states, maintenance exclusion and accurate programmed byte count. It operates against an in-memory fake flash, not fabricated STC frames. It is only compiled with `ADH_ISP_HOST_SIM`; defining that on `ESP_PLATFORM` is a compile error. Production object exports no simulator entry point. These are simulated state-machine results, **not a hardware ISP claim**.

Before production ISP can exist, obtain authenticated vendor protocol and validate UART1 wiring/levels, cold-start power/reset circuit, output isolation, boot entry/identity/erase/write/readback/exit, interruption recovery and permitted timing; then separately review/implement an actual backend. Until then cold-start STC-ISP is a manual authorized wired operation only.

## Validation

Run from any directory: `python firmware/esp32/esp32_002_local/tests/test_ota_isp.py` (adjust path from project root). Requires gcc, Python cryptography and network access for versioned test dependencies (cJSON 1.7.19, plus mbedTLS unless an existing source is supplied). `CC` overrides gcc path; `MBEDTLS_SOURCE` uses an existing mbedTLS source. Otherwise runner downloads SHA256-pinned mbedTLS 2.28.9 to an OS temporary directory and compiles actual manager/service/state-machine C sources with real RSA/SHA-256; IDF flash/boot and network are fault-injected mocks. No hardware is touched. Temporary test signing keys are generated in memory and never committed. Manager has mbedTLS 2/3 compatibility aliases; device compatibility is additionally checked by the lead's exact IDF cross-build.

Coverage includes independent Python-sign/C-verify canonical equality, every signature-byte mutation, signed field/hash/target/replay rejection, read/erase-begin/write/end/description/boot-commit errors, truncated/extra/tampered streams, generation expiry, maintenance busy, insufficient flash/slots, pending health confirmation/failure, strict JSON/duplicate/truncation/fraction/decoded-NUL/depth rejection, real manifest-poll/install/reboot service flow, expired session/legacy-mode rejection and throttling, production ISP refusal, real in-memory full programming+digest verification, every simulator phase failure, cancellation and absence of simulator symbols in production. Device power-cut, actual server interoperability, real release-key provisioning and physical rollback qualification remain deployment acceptance work.

## References

IDF native API behavior was checked against [Espressif esp_ota_ops.c v5.5.2](https://github.com/espressif/esp-idf/blob/v5.5.2/components/app_update/esp_ota_ops.c), including factory state returning NOT_SUPPORTED, handle lifetime at end, and the anti-rollback health API's eFuse side effect. Exact target IDF headers/build should remain the authority for integration.
