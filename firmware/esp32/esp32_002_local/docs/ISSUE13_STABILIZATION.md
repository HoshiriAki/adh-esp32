# Issue #13 — Final stabilization and device server SDK

Scope: [Issue #13](https://github.com/HoshiriAki/adh-esp32/issues/13), based on PR #12 commit `f622fac76268256301f70066c46013c3186c5205f37276fe74433f207debbf36`. No changes to E100 mapping, ADH control firmware, HX118 main transport, event capacity or OTA partition layout. W5500 remains deferred. No flashing, deployment, eFuse operation, merge or Actions dispatch.

## Firmware changes

### Read-only PDP qualification

SIM readiness, registration and `CGATT` alone cannot qualify cellular. The actual socket/UART owner additionally queries **`AT+CGACT?` then `AT+CGPADDR`**. It records contexts CID0..15, actual activation and IPv4/IPv6 addresses; no CID1/APN assumption and no PDP write command.

States are `unknown`, `inactive`, `active_without_address`, `ready`. Malformed, duplicate, unknown or missing active CID responses, query failure and timeout fail closed. At least one actual active context with a usable assigned address is required in addition to SIM/registration/attachment. The full bounded context table and query error remain in modem status. Telemetry reports the state/count and selected actually-ready CID/address; CID0 is legal, not an unavailable sentinel. Non-ready telemetry has null CID/addresses. This does not certify the actual operator/module data path.

Evidence source: [OneMO 4G AT Commands Reference Guide V1.8.1](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1189/AT_Commands_Reference_Guide_4G_Series_V1.8.1.pdf), §7.4 pp94–95 and §7.5 pp96–97. Original vendor PDF SHA-256: `f3b3f42c42b969f15d18ca1697788174569a413a8fd791d3308715f3d7a8d415`. Downloaded vendor material is not added to the repository.

### UART ownership

ML307R exclusively uses **UART2 (`UART_NUM_2`), GPIO11 RX / GPIO12 TX, default 115200 8N1**; the existing 9600..921600 baud range remains. UART0 stays the existing debug/flashing path; UART1 is reserved for possible future ADH ISP, not implemented here. No new EN/PWRKEY/reset or wiring assumption. Compile-time and source/header/four-document resource checks prevent silent drift. ESP uses the actual lwIP sockets declarations for `inet_pton`/address families; host uses POSIX declarations.

### Independent Wi-Fi retry clocks

Without cellular backup, a failed Wi-Fi server handshake selects `NETWORK_NONE` until its retry deadline: 1/2/4/8/16/32/60-second exponential delay, capped at 60. Worker refresh/fallback cannot bypass it. Physical Wi-Fi epoch change or a successful Wi-Fi server session resets this failure history.

With active cellular, the independent 60-second candidate Wi-Fi probe clock remains. Failed candidate HELLO/REPORT preserves the active cellular route/generation/session and defers the next candidate 60 seconds. A physical Wi-Fi epoch change does not expedite that probe or revoke a good cell session.

### Minimal additional blocker: OTA lease versus stream lifetime

Review found the service wrapper still checked the short physical-command session lease on every download read, despite the existing base stream's separate bounded generation lifetime. At default 115200 8N1 with HEX transfer, even ideal image-only throughput is at most 5760 bytes/s: a ~1.18 MB image takes >204 seconds, above the maximum 120-second command lease. The synchronous worker cannot renew during this operation.

A real-C time-advance regression was run **before** the fix and failed at the 130-second lease-expiry success assertion. Minimal fix: keep the valid session check at stream open; after open use its captured network generation plus the existing bounded base stream, not physical-command permission. No new deadline, partition or architecture. Re-running the actual OTA/ISP test passes lease expiry, generation-loss abort, base-stream-loss abort and expired-before-open zero GET, alongside existing signed-install/rollback faults. Hardware download remains unverified.

## Business server integration

Use the [independent Node22+/TypeScript SDK](../../../../sdk/server/README.md), not the RAM-only Python mock as production storage. It has no runtime package, framework or database dependency. An existing server supplies authenticated principals, a durable serializable store and optional immutable OTA artifacts.

- Real current DTOs and bounded raw JSON decoding; duplicate decoded fields, invalid UTF-8/NUL, excess nesting and body length rejected.
- Bearer binds device/site/model/hardware. Request bodies never create an identity. Strict v1 is default; legacy0 must be explicitly provisioned.
- Two-phase bootstrap/ready, exact echoes, replay reservations and finite leases.
- Events ACK **after** durable commit. Same full ID/content is idempotent even in a new session; changed content conflicts. Business ledger/outbox effects belong in the same transaction.
- ERP immutable UUID/coordinates/E100/200ms/original expiry and monotonically increasing expiry watermark. The actual firmware TTL is **0 < remaining <= 17000 ms**, including its boundary. One-shot issuance is committed before response; missing delivery is never an automatic physical retry. `accepted` is controller ACK; `unknown` is manual review, never requeued or re-expired.
- Current snake_case OTA query/envelope; exact 392-byte `ADHUPD1\0` canonical encoder; injected RSA2048..4096 PKCS#1 v1.5 SHA-256 key; same-origin authenticated GET with exact image length/hash, no redirect.
- Store interfaces and [durability/isolation contract](../../../../sdk/server/STORAGE.md), failure/concurrency tests, minimal HTTPS example. MemoryDemoStore is explicitly test/demo, not production durability.

The DTO includes this issue's PDP telemetry fields. Business integration must deploy a matching firmware/server schema; do not silently downgrade old strict devices to legacy0. Last-operation diagnostic coordinates retain the firmware's full unsigned width, including rejected input; command issuance remains restricted to 10x4.

## Reproduction and evidence

With ESP-IDF **5.5.6** active, from the ESP32 project:

```sh
python tests/run_all.py
python tests/test_ml307_resources.py
python tools/build_matrix.py --output-dir /absolute/external-builds/issue13 --variant all
```

From the SDK directory with Node22+ and pnpm:

```sh
pnpm install --frozen-lockfile --ignore-scripts
pnpm typecheck
pnpm build
pnpm test
```

After SDK build, from the repository root (Node22+, gcc and IDF cJSON available):

```sh
python firmware/esp32/esp32_002_local/tests/test_sdk_ota_contract.py
```

The latter generates an ephemeral signing key in Node memory and verifies the SDK JSON, exact canonical bytes and RSA signatures using the **actual firmware C parser/encoder/verifier**, with boundary-width fields, tamper and release replay rejection. No test private key is committed or written by this harness. Its mbedTLS download is SHA-pinned; source can be supplied with `MBEDTLS_SOURCE`.

Final delivery records commit/tree, executable environment, actual command/time/exit and log SHA-256 outside the source tree, including SDK and C/Node cross-validation. Iteration builds and development notes are not substitutes for those final clean-commit records.

## Not hardware acceptance

Actual Flash size, PDP/operator readiness, cellular TLS, Wi-Fi/cell switching, stack high-water under real TLS load, OTA wired migration/rollback/recovery and LAN packet capture remain UNVERIFIED/NOT_RUN. Five builds prove compilation and intended-slot fit, not electrical or boot behavior. Known Xtensa own-frame sizes are recorded separately; they are not a complete call-chain/worst-case stack proof. The 1536-byte snapshot buffer and 12 KiB worker stack are unchanged.

Custom APN reconfiguration and real ADH ISP remain unsupported. Production release trust policy and a real database adapter are Owner integration requirements. Never run the full runtime's default `idf.py flash` into the retained 1 MiB factory slot.
