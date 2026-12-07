# ADH-R1-20261207 — unified engineering delivery

**Software source and test image, not a field candidate.** Owner authorized software implementation on `esp32-integrated-development`. Hardware qualification remains deferred. The approved production OTA signing policy is not present; the official profile is intentionally blocked instead of silently deploying an updater with missing trust inputs. Do not flash or deploy the test image.

## Exact subjects

| Item | Identity |
|---|---|
| R1 contract baseline | `2375b85707daf05bf0def4eab3da58cc26ccbef31d0ffe7c5bcc09755b9e973f` / `2874bef46803f5d3f8e3206cbd36363dbb86b8ecc91e0e41b676b62ce353b0e8` |
| Actual tested source / Tree | `410b9089c3efeb521186ee1e29a90324f6cfaa786f1b5bc656621f7d9c1f0801` / `ec76003ba0ee81b4c3e23f141bdf8f587d73c4251b9b6e9010ba4d312dde1c09` |
| PR #23 field compatibility | [PR #23](https://github.com/HoshiriAki/adh-esp32/pull/23), Head `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc`, Base `fd9459d880bde7e7319523e2ef16b2df7090185c686eee71c64b91cbe04b551a`; unchanged |
| Original regression | `62c86ac` historical failures and `28c0726` G0.1 remain independent; not used as R1 results |
| This report and evidence index | documentation-only descendant; not the runtime tested SHA |

## One implementation

| Domain | Implemented and traced | Remaining boundary |
|---|---|---|
| Device, wire, business | [v2 wire contract](R1_WIRE_PROTOCOL.md); [WSS framing](../main/r1_wss.c), [authenticated session](../main/r1_link.c) and [one WSS ERP worker](../main/r1_worker.c). TLS, HMAC-SHA256 challenge, SYNC then READY, finite envelopes, idle fencing, receipt/result/event ACK. Original ADH/HX118/RTU owner unchanged; write-ahead UNKNOWN and one call with final session/expiry guard. Retained unresolved UNKNOWN prevents new actions and maintenance; no automatic replay. | Authentication assumes legitimate provisioned Access Key and server principal. Durable history is bounded, not infinite exactly-once. Operator reconciliation and field mechanics are not inferred from ACK. |
| Server / SDK | [SDK](../../../../sdk/server/README.md) includes TLS-only `adh.v2` upgrade, push, durable commit before result/event/log ACK, stale READY replacement, legacy result-only reconciliation, OTA/diagnostic adapters and opt-in [SQLite store](../../../../sdk/server/src/sqlite-store.ts) with atomic outbox, SQL uniqueness and process interruption recovery. Old HTTP API is explicitly a separate legacy lane, not a new firmware fallback. | Reference SQLite is single-host; a production service/DB and operator binding are not deployed or verified here. Production authority was not assumed in another repository. |
| Network / defaults | Existing Manager remains route owner (Ethernet > Wi-Fi > Cellular), route/physical generation fences, signed-in candidate handshakes then promotion; shared [transport](../main/r1_transport.c) binds native DNS/TLS to the actual netif and hostname and reuses exclusive ML307R AT TCP + verified mbedTLS. [YN038 defaults](../sdkconfig.r1.yn038.defaults) select the previously confirmed board GPIOs, STA and A/B product profile. Cellular missing-field migration is atomic; retain existing V2 zero or explicit disable and all existing credentials. | A v2 stored zero cannot be distinguished from an explicit opt-out, so it is not overwritten. Missing interfaces, Wi-Fi credentials or PDP are not marked ready. Real module/board behavior remains deferred. |
| Maintenance AP | [Provisioning](../main/wifi_provisioning.c) keeps APSTA and the original portal during candidate check/failure. TCP and DNS listeners are bound to the actual AP netif. Candidate authenticates and performs SYNC without READY and cannot promote itself as business bearer. | Shared-radio channel changes can cause phone reassociation; the firmware does not intentionally close the AP on validation failure. RF continuity must be measured in the field. |
| OTA | [OTA adapter](../main/ota_service.c) accepts WSS announcement, preserves existing 392-byte RSA/SHA-256 manifest, same-origin generation-bound HTTPS, inactive-slot install, durable status and actual native boot confirmation/rollback. For Cell, release WSS first to reuse the single modem socket without allowing business execution in the install window. Durable boot commit is required before reboot. | Official build requires an audited public key/target/model/release counter. No production trust fixture invented. Interrupted inactive downloads restart from scratch; no unverified resume. A permanently failed/full event store or loss of event ACK connectivity may keep the device quiescent after boot selection rather than reboot without the durable marker. STC physical write stays `NOT_SUPPORTED`. |
| Diagnostics | [Structured diagnostics](../main/r1_diagnostics.c) via authenticated WSS only. Bounded ring (32) and chunks (≤6), exact ACK/reconnect, scope and TTL, temporary per-module log level, snapshots, pure observational health request, restart only with lease, durable audit and no pending/UNKNOWN. | Logs are a selected in-memory label stream, not arbitrary UART/memory/file access; restart may lose RAM log chunks. On-device TLS/heap/stack diagnosis is exposed but not measured on actual hardware yet. |

## Software results and evidence

[R1_EVIDENCE.json](R1_EVIDENCE.json) binds each run to the exact Git source/Tree, separate stdout/stderr, configuration and toolchain hashes, exit codes, log and artifact hashes, and negative control expectations. [record_r1.py](../tools/record_r1.py) refuses dirty source/overwriting, detects missing Host entries and mutation cases, and validates SDK totals and required artifacts. Full logs, maps and ELF/BIN are in the separate Owner delivery bundle; public Git records only reproducible summaries and digests. The failed first exact SDK cross-compiler launch is retained and linked to the subsequent passing run; its cause was Windows/WSL path argument loss, not a change to tested C or TS sources.

- **Original Host regression:** 25 commands in the exact original order, 25 PASS, aggregate exit 0. Includes all 5 mutations with expected runtime assertion signals after successful compilation; separate compiler failure and unrelated abort negative controls passed.
- **R1 feature suites:** WSS/framing malformed inputs and TLS hostname rejection, actual ML307 socket/mbedTLS byte stream on an isolated loopback, independently matched device HMAC transcript, stale/half-open session rejection and 75 reconnects, versioned migration and AP ingress isolation, signed OTA + simulated slot/rollback and no legacy OTA poll linkage, diagnostic policy/queue pressure including 10,000 ring submissions. Host fixture coverage and sanitizer observations do not establish actual ESP heap, stack or UART headroom.
- **Server:** 34/34 SDK tests; real TLS loopback upgrade and bidirectional receipts, durable replay/commit checks, SQLite close/reopen and interrupted process recovery. The C/TS check commits a receipt generated by actual ESP32 wire C from SDK delivery; byte-identical transcript and six C negative controls. This is not an all-bearer physical/device-to-production service soak.
- **Image qualification:** ESP-IDF v5.5.6 builds the explicitly test-only YN038 profile. The formal profile without an authorized policy header rejects at configure by design. Linker map and binary verify the v2 endpoint and absence of linked old poll/session/event/OTA business entry points; [evidence index](R1_EVIDENCE.json) has exact artifact sizes and SHA-256. Test application is **1,362,720 B**, SHA-256 `e6b3667f99a4f4937d51e2d896a2c0480091eabe62fc8661102d3fd74065728c`; ELF is **12,635,968 B**, SHA-256 `14d84914a19802672d6338c394fda4b0ee2b1df689cec799c60215035da606ab`. The BIN fits the 2 MiB OTA slot but exceeds the 1 MiB factory partition by **314,144 B**. Never use default flash instructions. Exact formal signed candidate build was not performed.
- **R0 custody correction:** New independent anonymous download from the immutable R0 commit checked the exact final manifest, **13 objects, two ZIPs, 142 members**, then offline verification. This closes the missing final 13-object evidence reference without overwriting the earlier 9-object record or any R0 index.

## Delivery decision and requirements

```ini
R1_IMPLEMENTATION=PARTIAL_NOT_FIELD_CANDIDATE
R1_SOFTWARE_VERIFICATION=PASS_EXECUTED_MATRIX
R1_BUILD=PASS_TEST_ONLY_OFFICIAL_BLOCKED
R1_FIELD_QUALIFICATION=DEFERRED_NOT_RUN
R1_DELIVERY=ENGINEERING_IMPLEMENTATION_NOT_RELEASED
```

To produce the official candidate, the release owner must provide an **approved external public-input header** through `ADH_OTA_RELEASE_HEADER` with `OTA_RELEASE_TARGET`, `OTA_RELEASE_MODEL`, `OTA_RELEASE_COUNTER` and `OTA_RELEASE_PUBLIC_KEY_PEM`. The signing private key is neither required for the build nor accepted in this repository. Compile `sdkconfig.defaults` plus [sdkconfig.r1.yn038.defaults](../sdkconfig.r1.yn038.defaults) with native rollback; never apply the unqualified test override in official builds. Repeat evidence and static checks against its exact config and image. Confirm the production service adapter and its durable storage/credential policy before deployment; test execution here did not access the production endpoint.

[Field handoff and HW-01–HW-17](R1_FIELD_HANDOFF.md) preserve the full field matrix and OTA/Factory recovery stops. No hardware, real cabinet, production network/business, NVS, eFuse, merge, deploy or release occurred. No production or field qualification is granted by this report.
