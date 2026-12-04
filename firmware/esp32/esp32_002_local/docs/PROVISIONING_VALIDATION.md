# Issue #15 validation and future hardware checklist

## Scope of the delivered evidence

Exact implementation must be identified by the external validation recorder's full Commit/Tree SHA, not a moving branch name. The recorder requires a clean tree and saves the actual command, exit code, log SHA-256, `implementation_unchanged`, and `hardware_test:false`. The PR should link the corresponding immutable commit and evidence summary. Do not amend implementation after those records and reuse their PASS labels.

Host matrix (Linux/WSL; no device, no real service):

```sh
source /home/hoshi/esp/env-idf556-ready.sh
export ML307_MBED_BUILD=/home/hoshi/esp/builds/ml307-native
export CFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie'
export CONFIG_STORE_SANITIZERS=1
python tests/run_all.py
```

The native mbedTLS directory is an environment-specific example; construct it using the existing [cellular testing instructions](CELLULAR_TRANSPORT.md), not an ESP32 cross-compiled archive. `CFLAGS` applies to tests that consume it; some suites have sanitizer flags built in, while some original suites use their own fixed compilation commands. This command is NOT a claim every dependency or every original test binary was sanitizer-instrumented.

Coverage layers:

| Layer | Actual execution and limitation |
|---|---|
| Store/tool | Production snapshot/field/CAS/lease/persist and lost-ACK/uncertain/reboot faults; 3976-byte schema retained; Python/C serialized fields align |
| Button/LED | Production FSM, GPIO adapter, single RMT worker/mailbox and priority timing through fake GPIO/RMT/clock; no physical button or light |
| Wi-Fi/random | Production driver state/event/epoch/reconnect/restore through SDK fakes; real native mbedTLS DRBG with forced reseed proves no SAR during transitional/unknown RF |
| Portal | Production TCP/UDP implementation against actual loopback sockets, strict HTTP/Origin/Host/CSRF/JSON/DNS, malformed/fuzz/deadline/cleanup/restart; not an ESP32 radio or phone captive browser |
| Probe | Production session codec, isolated identity/session, per-boot stable bootId, valid echo/replay/request/nonce handling and actual TLS decorator/DNS lifetime code; ESP TLS transport is mocked, not a real on-board certificate handshake |
| Controller | Complete actual owner/controller C plus real cJSON against boundary fakes; admission, queueing, target/receipt/deadline/epoch, CAS/frozen/reboot and lease restoration order |
| Lab HTTP | Verbatim actual start/stop/open-worker functions with boundary fakes; async drain before server destruction and one worker over repeated resumes; not full HTTP integration |
| Preserved regression | Original actual network/session C main still executes, including 10000 invalidation/recovery cycles, legacy/cellular/backoff. Worker/boot fixtures add mocks/assertions without removing original gates; ERP/ADH/OTA/event/manifest/mutation tests remain |
| Existing real crypto tests | Native mbedTLS loopback CA/hostname/date rejection, mock-server SSL and RSA/canonical-contract tests remain separate from mocked ESP candidate TLS tests |
| Target build | ESP-IDF **5.5.6**, ESP32-S3, isolated production/erp/lab/combined/recovery outputs. No flash command, partition write, eFuse change or remote workflow |

A source review found the console-revision-before-window and console-CAS-during-restore attack class. The fix binds admission to the revision captured before consumers/console and excludes ordinary patches with the original Config Store mutex/lease. Corresponding Store tests exercise actual implementation; controller tests exercise ordering against the documented Store contract. Negative tests also delay receipt access across deadline/change epoch to prove zero CAS, and expire a scan before AP reopening. These are deterministic host fault models, not physical power-cut acceptance.

## Future, separately authorized hardware acceptance — ALL NOT_RUN

Do not execute this section as part of software delivery. First obtain explicit authorization for the actual unit, flashing/partition policy and isolated test environment. Preserve existing credentials and unknown receipts; never initialize/erase a field device to make a test pass.

1. **Board admission:** identify exact YN038 revision/module suffix, meter GPIO0/SW2/CH340 network, verify release level/internal pull-up and no boot-strap interference. Confirm GPIO48 LED electrical/color order. Only then enable the explicit board mapping.
2. **Secure identity/handoff:** issue real device identity and high-entropy Access Key through the trusted path. Establish the reviewed password/QR/USB handoff and prohibit persistent serial recording. Never put secrets into PRs, screenshots or test reports.
3. **Blank/partial/corrupt configuration:** valid absent Wi-Fi opens WPA2 AP without HX118/controller/network; partial credentials do not auto-open. CRC/future-schema/type/init/uncertain faults must fail closed without erasure. Read-only missing identity must refuse verification, not generate one.
4. **Button behavior:** ordinary running 5s hold, bounce/short press, held through boot, stuck-low, multiple presses, release/rearm, serial DTR/RTS and RESET behavior. Repeat with in-flight FC10/OTA/ISP: no forced cancellation, no automatic retry.
5. **AP isolation:** device-local fixed password persists across normal resets/new windows, fresh CSRF per new window (same token within a reopened window), no MAC-derived secret, WPA2-CCMP, correct DHCP. For a private initializer build verify the authorized supplied password, not a randomly substituted value. Missing/corrupt/unavailable AP-key NVS and uncertain writes must fail closed without erasure or password rotation in that boot. Capture both interfaces: only AP-bound HTTP80/DNS53 during the window, no STA portal, LAN broadcast discovery, NAT or control routes. Verify teardown after cancel/expiry/success and after partial-start failures.
6. **Phone/PC:** Android/iOS/Windows captive detection, manual `http://192.168.4.1/`, Unicode/malicious SSID text, hidden SSID, 2.4 GHz discovery. Confirm verify/rescan disconnection notice and same-window reconnection without repeated credential display. Browser/network caches must not retain plaintext credentials.
7. **Network failures:** wrong WPA2 password, missing AP, association success without DHCP, lost IP/stale events, late DHCP, scan/channel changes, time unavailable, DNS NXDOMAIN/slow/failure, dead TCP, native TLS untrusted/expired/future/wrong-host certificate and slow headers/body. Confirm fixed error layers rather than optimistic READY.
8. **Server failures:** wrong key/401/403/identity mismatch, HTTP200 invalid or stale ACK, malformed JSON/echo, lost ready ACK, target offline during each phase. No persistent candidate, business poll, fake site validation or active-session replacement. Existing protocol cannot prove Site binding: record that limitation.
9. **Persistence:** both phases pass and same epoch/deadline persist one revision; all consumers reload it after reboot. Inject real power loss before/during/after NVS writes and lost ACK. Old or new coherent snapshot may be recovered, never mixed fields, reset defaults, blind retry or false saved result.
10. **Receipt/target:** real pending and UNKNOWN outcomes preserved; origin/site switch rejected. Existing target must confirm the old receipt before switching. No old outcome sent to a new target; no FC10 replay. Console update before/during window must require reboot or be lease-rejected as specified.
11. **Restoration/longevity:** repeated windows, failed attempts, rescan, timeout, normal STA/cellular recovery and lab HTTP resume. Measure real heap/stack high-water, DHCP/socket/netif/timer/task counts and usable LED priority. Host 20-cycle/resource models do not substitute for this soak.

Until those observations are captured against a separately authorized exact firmware commit, mark hardware rows **NOT_RUN / NOT_ACCEPTED**, not PASS. The previously flashed PR #14 baseline is not hardware evidence for this new software.


## v12 successor validation boundary

The preceding results apply only to the earlier qualified commit, not this five-page successor. New checks: preverify success/failure with no durable write; same AP/nonce/deadline restoration; exact operation result correlation; final independent re-probe/CAS; terminal AP rejects mutating commands; no client success on 202/disconnect; change to any candidate field invalidates prior UI verification; hardware ADH read-only identity query, ML307 CSQ 99/no IP/disabled, signal thresholds and dual-layer geometry; mobile five-panel transitions and bottom actions. Run the unchanged full host/ASan/UBSan matrix and all five IDF builds on the exact successor HEAD. Real hardware/phone/server acceptance remains NOT_RUN until measured. No merge, deploy or flash is authorized by these source changes.
