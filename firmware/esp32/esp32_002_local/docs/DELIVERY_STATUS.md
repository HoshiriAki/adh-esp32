# Delivery scope and release gates

> Historical complete-runtime/Issue #11 baseline below, preserved as provenance. Issue #13 added SDK/stabilization; current Issue #15 additionally has a bounded physical/first-use SoftAP provisioning window, not general LAN control. Its current scope, prototype credential distribution, default-disabled unconfirmed button mapping, Site-validation limitation, and hardware NOT_RUN gates are in [PROVISIONING](PROVISIONING.md). Historical “STA only” below describes normal operation, not the new explicit maintenance window.

## Baseline and preserved behavior

The remote `esp32-hx118-erp-20261203` branch was fetched at task start and resolved to `22c3898ba4dfa40252546ac9eb074eacbb2c27c279576de2a5419d6a13808342`. Work is isolated on `feature/esp32-complete-runtime-20261203`. The original branch, unrelated ADH controller firmware, and vendor originals are not rewritten.

Reused implementations: HX118 Host/VCP and fragmented receive, descriptor probe and configured USB allowlist; ADH identity and the 40-cell E100 codec; the single bus transaction boundary; ERP poll/result parsing, leases and pre-transmission conservative journal; local HTTP authentication/origin/coordinates; GPIO48 event indicators. No second Modbus implementation or ADH identity authority is introduced.

Critical changes protect existing semantics rather than replace them: the controller no longer depends directly on Wi-Fi IP; upstream/local authorization reaches the final USB-lock submission check. After submission, a valid ACK remains accepted even if the network changes, while absent/invalid ACK remains unknown. No automatic FC10 retry is added. ERP journal adds a bounded durable UUID history and retains the expiry watermark, with explicit immutable-server-command requirements.

## Implemented package

| Area | Implemented boundary | Required external validation |
|---|---|---|
| Network | Candidate/active link state, generation cancellation, Wi-Fi priority, verified recovery probe and hysteresis | Real AP/server outage, registration loss and cutback |
| Cellular | Documented AT UART/socket transactions, DNS, cache/HEX framing, SIM/registration/attachment diagnostics; ESP-side mbedTLS rather than undocumented modem hostname validation; default/already-provisioned PDP only | Actual YN028 firmware transcripts, baud, power/SIM and long transfers. Automatic custom APN/PDP reconfiguration is NOT_IMPLEMENTED: nonempty APN is explicitly refused, not ignored |
| Time | Wi-Fi SNTP and modem-documented clock/network-time bootstrap; invalid dates refuse TLS | Operator-reviewed time source and actual modem behavior; these bootstrap sources are not authenticated clocks |
| Session | Versioned HELLO/REPORT, nonce/request/boot/generation/session association, heartbeat/lease and strict-mode command gate | Deploy the matching server endpoints; no claim an existing external server already supports them |
| Telemetry | Measured runtime/heap/network/controller/operation/event/OTA fields; unavailable values remain unavailable | Field freshness, production telemetry retention and privacy review |
| Events | Independent 32 KiB NVS outbox, unique installation+sequence IDs, exact ACK, restart/fault semantics, full-queue preserve-old | Physical power cuts and flash wear/endurance |
| ESP OTA | Signed canonical manifest, pinned release policy, SHA/size/target/counter, bounded authenticated stream, inactive-slot native install, boot health/rollback | Release key/policy, real download interruption and failed-boot rollback |
| Recovery | Small read-only factory UART project; no control/network/config writes | Actual recovery boot/ROM serial restore |
| ADH ISP | Signed package validation, preflight, exclusive maintenance boundary, complete semantic simulator | **Production hardware update BLOCKED** pending real ISP entry/wiring/framing/checksum/recovery contract |
| Config | Schema 2 atomic snapshot migration; one remote identity; separate local identity; authenticated revision-CAS patch and exact ACK tooling | Real serial apply and power interruption; Windows private ACL setup |
| Security | STA only, explicit private-lab HTTP opt-in, cellular excludes local HTTP, no discovery/router/remote shell, checked entropy ownership | LAN packet capture, physical credential handling and public-Wi-Fi exercise |
| Credits | One ASCII boot banner, explicit about, README Credits and static optional page About | Serial display/restart observation |

## What the tests do and do not prove

The host matrix compiles real component C and tests real codecs, state transitions and persistence code against declared fault models. It includes original regression, pthread bus contention, final USB authorization boundaries, changed-expiry UUID replay, atomic journal fault recovery, bounded event storage/corruption, configuration migration/ACK behavior, network/session correlation and stress, cryptographic manifest verification, OTA/ISP failure/cancellation, HTTPS simulator contracts, cryptographic RNG lifecycle and compiled semantic mutations.

Some ESP-IDF and electrical APIs necessarily use host boundary mocks. C function extraction tests explicitly identify their boundary; they are not a claim that a host PC ran ESP USB peripherals. Simulator ISP operations are not invented on-wire STC commands. The mock server uses bounded RAM and is not production durable storage; an ACK there is not evidence of a production database commit. An OTA no-upgrade response is not a download/verification test.

Only executed test commands may be marked PASS. Compilation does not establish functionality. No changed firmware has HARDWARE_PASS evidence in this task. GPIO power, mechanical behavior, actual modem protocol behavior, packet captures, power-cut flash tests and first OTA/recovery boot remain NOT_RUN/UNVERIFIED until measured.

Final validation is performed after committing a clean tree. The external evidence records exact Commit SHA, Tree SHA, command, UTC interval, tool/platform, exit status and output SHA-256. It refuses overwriting old evidence and does not embed a self-referential future commit hash into this source document. The separate final report and evidence manifest carry the actual tested commit/tree and image digests; earlier live-iteration build results do not substitute for that final evidence.

## Partition and deployment gates

The layout preserves default NVS, factory `0x10000 / 1 MiB`, `gateway_cfg 0x110000 / 24 KiB`, and `otadata 0x116000`. It adds `event_log 0x118000 / 32 KiB` and two 2 MiB OTA slots. The build selects 8 MiB and runtime verifies capacity; neither proves the actual board marking or capacity. N16R8 is not assumed.

The full gateway exceeds the retained factory slot. **Do not execute its default `idf.py flash` or use its generated default factory flash command.** The separate small recovery fits that slot, but has not been boot-validated. Existing devices may retain their known-good recovery. A reviewed wired migration with checked bootloader/partition/configuration backups and boot selection is required before normal dual-slot OTA. No application remotely rewrites its partition table. No deployment, irreversible eFuse operation, secure boot/fuse enable, release publication or PR merge is performed here.

## Owner/external actions

1. Verify the board marking and read-only flash ID; confirm GPIO11/12 harness, USB host power and ML307R supply/SIM/APN.
2. Provide the one remote server identity and implement the documented new session/events/manifest APIs while preserving ERP immutable UUID/lease semantics and durable event deduplication.
3. Provision a controlled release public key, model/hardware policy and monotonic release counter matching the actual signed image. Never ship test keys as production trust.
4. Review and perform the documented wired partition/recovery migration, then hardware fault/rollback tests. Do not overwrite configuration during normal application updates.
5. Obtain the complete real ADH ISP hardware/protocol documentation; do not substitute RS-485 E100 for UART1 cold-start ISP.
6. Execute the actual LAN capture and hardware acceptance procedure; retain redacted logs/hashes with the tested image commit/tree.
7. Publication target was explicitly changed by the owner to `https://github.com/HoshiriAki/adh-esp32` (current account has ADMIN). The original source repository remains read-only upstream; it is not modified. Publish the independent feature branch and a Draft PR against the owned repository's `main`, which is a verified ancestor of the field-tested baseline. This intentionally carries the six original ESP32 baseline commits as well as the runtime refactor, without rebasing the tested implementation or modifying other firmware. Do not merge, deploy or dispatch Actions.
