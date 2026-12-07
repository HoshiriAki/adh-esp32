# ADH-R1-20261207 — unified engineering delivery

> **Historical snapshot, not the current OTA contract.** This report records the implementation state at its original source/test baseline, when ESP32 kind=1 OTA still used RSA-signed manifests and the official profile was blocked on release-policy inputs. Owner decision on 2026-12-08 superseded that publisher-authentication requirement: current R1 must use an unsigned manifest with SHA-256 image-integrity checking. This document remains unchanged as historical evidence; its old signing-policy blocker is not a current Owner input requirement. The firmware code has not yet been changed by this documentation decision.

**Software source and test image, not a field candidate.** Owner authorized software implementation on `esp32-integrated-development`. Hardware qualification remains deferred. The approved production OTA signing policy is not present; the official profile is intentionally blocked instead of silently deploying an updater with missing trust inputs. Do not flash or deploy the test image.

## Exact subjects

| Item | Identity |
|---|---|
| R1 contract baseline | `2375b85707daf05bf0def4eab3da58cc26ccbef31d0ffe7c5bcc09755b9e973f` / `2874bef46803f5d3f8e3206cbd36363dbb86b8ecc91e0e41b676b62ce353b0e8` |
| Original tested source / Tree | `410b9089c3efeb521186ee1e29a90324f6cfaa786f1b5bc656621f7d9c1f0801` / `ec76003ba0ee81b4c3e23f141bdf8f587d73c4251b9b6e9010ba4d312dde1c09` |
| Latest tested source / Tree (receipt recovery) | `b515aa9b2da34450f0e60544158e02bc3083dccbfec0a3e96ee853d222c889ab` / `d6ad7c42ccafb1f6dee16a14d7c21c7d8bd63ebdba3f50a896c46372b4603b66`; [independent retest](R1_RECEIPT_RECOVERY_EVIDENCE.json) |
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
- **Additional composition test:** [Cellular C ↔ SDK evidence](R1_CELL_SDK_E2E_EVIDENCE.json) records a later clean test-only commit `e170667b5cfe4b57e9d821466b7f7caada6c4249a0bd6c67745357635f9411c2`, Tree `9bcda728305f3345d5ae33badd9eccdd5a898c442f565ddf6d199bef880a6db5`. Actual C session, WebSocket framing, ML307 AT/socket logic and mbedTLS ran with ASan/UBSan through an emulated AT platform against the actual SDK TLS server on Linux localhost. The SDK pushed a command, committed one explicit NOT_SENT result and one event, returned exact correlated ACKs, and its SQLite outbox retained both entries after reopening. The test never invokes the cabinet; it does not prove real modem or three-bearer field behavior. The initial POSIX `send` naming failure is retained and linked to the successful run. No production or build-profile input changed; the original image evidence remains bound to `410b908…` and is not claimed to be a fresh build of the follow-up commit.

### Receipt failure before actuation: latest requalification

The original worker left a durable UNKNOWN after a failed initial `COMMAND_RECEIVED` send, although this owner had not queued or invoked the cabinet operation. The [fault-injection fixture](../tests/test_r1_worker_faults.py) compiled the production transition functions verbatim and reproduced the unnecessary hold. The [fix](../main/r1_worker.c) persists `NOT_SENT` only on that known pre-invocation failure. If the second write is uncertain, the worker is fenced and the write-ahead UNKNOWN remains the safe reboot record. Lost transport receipt and physical uncertainty are still distinct; neither permits replay.

The [latest evidence](R1_RECEIPT_RECOVERY_EVIDENCE.json) links the first failing run to the passing ordinary and sanitizer fault runs. The retest exercises failure before the first write, after write-ahead but before admission, stale generation, cancellation, exact result ACK, and replay after actual unknown. It also records **19 passing exact-source runs** (including the designed formal build rejection): Host **25/25**, Mutation **5/5** with negative controls, SDK **34/34**, C wire and actual TLS/SQLite loopback, other R1 feature suites, and ESP-IDF v5.5.6 YN038 **test-only** build. The linked map and application were inspected again; the legacy polling entry points remain absent.

The new **test-only** BIN is **1,362,736 B**, SHA-256 `8dcb96aae6118fef70d36c563cbd1dce9f626c2314f6f1245c5ad83770ee7981`; ELF is **12,635,984 B**, SHA-256 `f6a60bf460b279df02083a775a056dc15201e805553f3fbecfc0f76a03c1f83a`. Factory overflow is now **314,160 B**; this is not a flash candidate. Prior artifacts and qualification remain in their original indexes and are not reused as this fix's evidence. Both the formal policy gate and hardware deferral remain unchanged.

## Delivery decision and requirements

```ini
R1_IMPLEMENTATION=PARTIAL_NOT_FIELD_CANDIDATE
R1_SOFTWARE_VERIFICATION=PASS_EXECUTED_MATRIX
R1_BUILD=PASS_TEST_ONLY_OFFICIAL_BLOCKED
R1_FIELD_QUALIFICATION=DEFERRED_NOT_RUN
R1_DELIVERY=ENGINEERING_IMPLEMENTATION_NOT_RELEASED
```

To produce the official candidate, the release owner must provide an **approved external public-input header** through `ADH_OTA_RELEASE_HEADER` with `OTA_RELEASE_TARGET`, `OTA_RELEASE_MODEL`, `OTA_RELEASE_COUNTER` and `OTA_RELEASE_PUBLIC_KEY_PEM`. The signing private key is neither required for the build nor accepted in this repository. Confirm the production service adapter and its durable storage/credential policy before deployment; test execution here did not access the production endpoint.

A [public-input helper](../tools/prepare_r1_ota_policy.py) is available if the owner supplies the RSA SPKI public PEM plus the SHA-256 fingerprint of its DER via an independently approved channel. It checks the RSA parameters and firmware signature-size limits, matches the fingerprint, checks the exact supplied target/model and counter bounds, and generates a data-only C header with a separate SHA-256 audit. It does not approve keys or choose values. A previous counter of zero is valid only when the owner has confirmed this is the first release.

From the application directory, set the six owner input variables to the **approved** values, and use new paths outside the checkout:

```sh
python tools/prepare_r1_ota_policy.py \
  --public-key "$OWNER_RSA_PUBLIC_PEM" \
  --approved-spki-sha256 "$OWNER_APPROVED_SPKI_SHA256" \
  --target "$OWNER_RELEASE_TARGET" --model "$OWNER_RELEASE_MODEL" \
  --previous-counter "$OWNER_PREVIOUS_COUNTER" --counter "$OWNER_RELEASE_COUNTER" \
  --output-directory "$EXTERNAL_POLICY_DIR"
```

Only after checking `policy-preflight.json` and the header hash, supply its absolute path as `-D ADH_OTA_RELEASE_HEADER=/absolute/path/adh_r1_ota_policy.h`. Compile `sdkconfig.defaults` plus [sdkconfig.r1.yn038.defaults](../sdkconfig.r1.yn038.defaults) with native rollback and a fresh external SDKCONFIG. Never apply the unqualified test override in official builds. Bind the supplied header, exact config and image to a new `record_r1.py` run; repeat the static findings and image checks. This is **not** a flash command.

[Public-input helper evidence](R1_OTA_PUBLIC_INPUT_EVIDENCE.json) records seven host cases plus the independently rerun formal missing-header rejection (exit `2`) at exact tool-only commit `300dccba057700b1f34dc83d682135c5bc3430f36ea5c183a9a89ae82e0a427b`, Tree `c55d0137b3486f65ab56f8073fef0f7a79d455e0600b24c4506f6c102420ef3d`. The host cases include real fixture RSA validation, compiling C literals, private/mixed input rejection, different algorithms, malformed input and counter rollback rejection. Synthetic inputs did not enter the repository or build any image. No authorized release inputs were available; the runtime and tested image remain bound to the existing receipt-recovery source, not to this tool-only follow-up.

[Field handoff and HW-01–HW-17](R1_FIELD_HANDOFF.md) preserve the full field matrix and OTA/Factory recovery stops. No hardware, real cabinet, production network/business, NVS, eFuse, merge, deploy or release occurred. No production or field qualification is granted by this report.
