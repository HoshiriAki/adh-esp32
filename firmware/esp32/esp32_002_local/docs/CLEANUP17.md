# Issue #17 — bounded redundancy cleanup

Baseline: `5875f8902419278040ea678d636b2a62e415ca81b40987992e4de0278d4418b6`, target `feature/esp32-softap-provisioning-15`. This branch deliberately excludes the separate, uncommitted fixed-setup-password worktree. No device/serial/flash/deploy/merge/Actions work is authorized or performed.

## Removed duplication and remaining authorities

| Issue | Before → after | Remaining authority / focused evidence |
|---|---|---|
| §2 OTA | Service and installer both fully verified Manifest/RSA → only installer verifies, optional rejection classification returned to service | [OTA evidence](CLEANUP17_OTA.md): real RSA call counts, policy/signature/SHA failures, independent installer, locks/transport/rollback. `install_started` now means an installer attempt, not successful signature verification. |
| §3 candidate worker | HTTP `candidate_parse` → `config_store_setup_validate`, then queued worker called it again → worker duplicate removed | HTTP parse still calls real preflight before queueing; final ConfigStore commit still validates generated snapshot. Worker test's validator stub aborts if called; real controller still exercises radio/time/DNS/TLS/auth/bootstrap/ready, receipt, lease, revision and uncertain commit. Portal invalid-input tests and real ConfigStore tests exercise their separate boundaries. |
| §4 ConfigStore | Loose token character test plus strict hex loop; identity content checked again; outer setup CAS repeated under the same lock → remove duplicate expressions | [ConfigStore/Session/ERP evidence](CLEANUP17_CONFIG_SESSION_ERP.md). Strict `valid()` on load/commit and final `commit_locked()` under the same mutex remain authoritative. |
| §5 stored Wi-Fi | Getter output-size arithmetic plus `configure_sta` actual string validation → remove arithmetic duplicate | Getter errors and RAM password wipe remain; `configure_sta()` still bounds actual SSID/password before driver copies. Existing real-driver harness covers restored credentials, missing getters, candidate configuration and resource faults. |
| §5 ownership | `prepared` and non-null `setup_owner` represented the same lifecycle → remove `prepared` | Non-null owner alone denotes preparation. Capture `previous_http_ready` only when first assigning owner, before clearing it; same-owner repeats do not overwrite it. Successful restore alone clears ownership. New assertions cover initial capture/repeated prepare, restore failure retaining owner, wrong-task restore rejection and successful restore restoring HTTP readiness. Existing scan/AP/candidate/event-fence/restore tests remain. |
| §6 Session | Persisted identity strings revalidated after validated getters/snapshot → remove duplicate identity content checks | [Session evidence](CLEANUP17_CONFIG_SESSION_ERP.md). Getter/missing/protocol/legacy checks, independent probe input and server ACK identifier/bindings are unchanged. |
| §7 ERP | Revalidate persisted origin/site/token again → consume validated getters directly | [ERP evidence](CLEANUP17_CONFIG_SESSION_ERP.md). ConfigStore validation, getter failures, Bearer construction, command/result/ACK validation remain. |
| §8 Portal | Write-only `p.client` and unused EDNS option-subitem parsing → remove both | [Portal evidence](CLEANUP17_PORTAL_BUTTON.md). Worker-local accepted fd owns close, stop/join stays; OPT outer envelope remains bounded, opaque options ignored/not reflected. HTTP/CSP/page/JSON/timeouts untouched. |
| §9 Button | Handle rollback of production monotonic clock plus `last_ms` state → specify monotonic contract and remove branch/state | [Button evidence](CLEANUP17_PORTAL_BUTTON.md). Initial/NULL/debounce/release/hold/rearm/boot-held and disabled hardware behavior remain. |
| §10 Network | `online` plus authenticated generation → remove boolean | `authenticated_epoch == 0` means unauthenticated; invalidate clears it; online derives from `network_manager_is_current(authenticated_epoch)`. Defer uses the same derived predicate, so lost cellular availability cannot retain server-ready via an old boolean. Added normal/cellular authentication, unavailable transport before refresh, stale/zero result rejection, invalidation and reauthentication assertions; existing 10,000 recovery cycles, fallback/hysteresis, ACK/session lease tests remain. Generation's existing non-wrapping zero lockout is unchanged. |

Production edits are deletions of the listed duplication, plus the minimal OTA rejection output and derived-state replacement. No second validator, fallback path, generic validation framework, new configuration storage, protocol or dependency was added. Comments explain only the trust boundary that now owns validation.

## Validation

Focused tests were executed in WSL Ubuntu-24.04, GCC 13.3.0. Each delegate evidence file records its executed commands/results. Root focused controller, Wi-Fi (including native real crypto), and network/session/transport/worker-gate regressions passed using:

```sh
export IDF_PATH=/home/hoshi/esp/esp-idf-v5.5.6
export MBEDTLS_SOURCE=/home/hoshi/esp/cache/cleanup17-ota/mbedtls-2.28.9
export ML307_MBED_BUILD=/home/hoshi/esp/cache/cleanup17-mbed3
python3 firmware/esp32/esp32_002_local/tests/test_provisioning_controller.py
python3 firmware/esp32/esp32_002_local/tests/test_provision_wifi.py
sh firmware/esp32/esp32_002_local/tests/test_network_session.sh
```

Root initially omitted `ML307_MBED_BUILD`; the basic controller/Wi-Fi tests passed, but the real-crypto stage stopped with the explicit missing-native-library prerequisite. After setting the already-built native archive path, the complete focused command passed. Native dependency setup also had an initial shell variable-expansion path error; using the explicit existing IDF source path fixed it. Neither was a firmware failure; failed logs were retained, not relabelled as passes.

Full exact-commit qualification is recorded outside Git with the existing `tools/record_validation.py`, avoiding circular commit attribution. See the Draft PR's validation table for actual immutable commit/tree IDs, complete host/sanitizer matrix, new real ConfigStore integration test, fresh IDF 5.5.6 production/erp/lab/combined/recovery builds and log hashes. A pending or failed command is never represented as PASS by this document. These are host/build results, NOT hardware acceptance.

## Deliberately unchanged

- `provisioning.html`, CSP/nonce/embed paths and CMake resource configuration;
- HTTP Host/Origin/CSRF, JSON limits/duplicate-field and `candidate_parse()` preflight;
- final ConfigStore validation/CAS/lease and uncertainty semantics, schema/NVS partitions;
- installer authority, stream generations, SHA, maintenance/boot/rollback guards;
- probe input, ACK/session identity, command authorization, legacy migration;
- SDK/Device Protocol/business protocol, GPIO mapping/default-disabled button;
- PR #14 and the running device, including its separately installed fixed password.
