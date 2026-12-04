# ADH / ESP32 runtime architecture

## Baseline and ownership

Implementation reuses the field-tested ESP32-002 runtime at baseline commit `22c3898ba4dfa40252546ac9eb074eacbb2c27c279576de2a5419d6a13808342`. The remote branch was fetched and checked before creating `feature/esp32-complete-runtime-20261203`. The base branch is not edited. No device deployment, eFuse operation, merge or explicit Actions dispatch is part of this work.

| Module | Authority / input / output |
|---|---|
| main | Initializes persistent config/event storage, serial diagnostics, LED, HX118/ADH, STA and optional server worker; checks pending OTA boot health |
| wifi_link | Owns configured STA connection and its address generation; DHCP is not evidence of server readiness |
| network_manager | Owns current upstream link, network state and request generation; no control decisions |
| ml307_at | Sole cellular AT UART command owner, bounded parsing and modem diagnostics; no PPP or invented power GPIO |
| server_session | Versioned two-stage request/ACK association and session validity, sharing the ERP remote identity |
| erp_gateway / erp_https | Existing ERP wire contract / authenticated bounded transport; native TLS identity verification |
| erp_worker | Existing claim/execute/result/recovery orchestration; no second Modbus implementation |
| erp_journal | Independent safety-critical operation UUID/outcome/expiry journal; written before possible FC10 |
| hx118_host / hx118_receive | Existing USB Host/VCP lifetime, allowlist, connection generation and fragmented receive |
| adh_local / modbus_rtu | Sole controller identity and E100 transaction authority; fixed 200 ms and one FC10 |
| event_journal | Independent bounded durable event outbox, exact ACK deletion; no operation authorization |
| ota_manager / ota_service | Signed manifest policy, native OTA stream/write/boot selection and service lifecycle; no trust in a manifest-supplied key |
| adh_isp | Separate upgrade package/preflight/state boundary; production refuses absent real ISP transport |
| config_store | Schema migration and atomic authenticated configuration update; no silent partition erasure |
| local_http / local_http_policy | Existing local identity, same-origin/subnet/coordinate/session checks; lab-only opt-in |
| led_status | Existing GPIO48 bounded event indications |
| serial_console | About and explicit local configuration maintenance; no remote shell |

## Safety-critical execution path

`ERP authorization + unexpired lease + current network generation → erp_worker → pre-write erp_journal(unknown) → adh_open_e100_if → unique bus mutex → fresh FC03 → final authorization guard → one FC10 → accepted / not_sent / unknown → durable ERP outcome → result retry`.

USB reconnect invalidates identity independently of network reconnect. The USB task closes the handle under its transport lock, not inside the disconnect callback. The RX callback only copies into a bounded stream buffer. The Modbus bus lock covers identity+control, while the lower transport lock covers handle/TX/RX ownership. No second opener or ISP path bypasses these owners.

The old `wifi_link_has_ip` check inside ADH runtime is retired: it incorrectly bound a hardware operation to Wi-Fi and would prohibit cellular operation. Network authorization belongs to the supplied ERP/local guard, evaluated immediately before the only FC10. Local HTTP retains its own Wi-Fi session checks. Unknown ACK loss is never handled by replaying FC10. ERP restart recovery only reports already journaled outcomes.

Pending-verify startup allocates the ERP worker but holds it at a task-notification barrier. Only a successful local boot-health decision and native rollback confirmation activate command polling. The local HTTP listener is also deferred until after that decision. This prevents a new application executing an operation before a failed boot can roll back to an older journal reader. Identity reads and modem diagnostics may run before activation; they cannot open a cell.

Maintenance acquires the same nonblocking bus mutex, checks cooldown and marks busy. Identity probes and normal operations cannot run during maintenance. Release invalidates identity and requires requalification. Acquire/release must occur on the same owning task.

## Persistence is not one universal log

- `gateway_cfg` retains address `0x110000`, size `0x6000`; config_store owns migrated configuration snapshots. A firmware application update does not overwrite it.
- Default NVS retains the ERP operation log. The event outbox uses a separate 32 KiB `event_log` NVS partition at `0x118000`, isolating diagnostic queue exhaustion from the safety-critical ERP journal.
- ERP journal writes protect physical at-most-once behavior. A failed operation-journal write forbids execution.
- General events are diagnostic: zero-wait submission stages RAM and is **not durable** until the event writer commits. Logging failure is reported but does not stop ADH control. Synchronous append is only for non-control tasks. Durable outbox entries are retained until the exact authenticated server ACK; full queues reject new events rather than overwrite unacknowledged history.
- Configuration patches are authenticated compare-and-set updates, durably committed before ACK, applied to running modules after reboot. A missing ACK means uncertain outcome, not safe blind retry.

## Network and trust

Wi-Fi and cellular share the application message/session structure and remote ERP credential. Current link generation is distinct from boot ID, request ID, server session ID, command UUID and event ID; these identifiers cannot substitute for one another. Link changes cancel old authorization, not pending result evidence. Hysteresis/backoff prevents rapid link oscillation; actual associated server responses establish readiness, never DHCP alone.

Production requires the two-stage protocol. Explicit legacy ERP mode is a migration exception, not a successful new handshake. The server APIs in DEVICE_PROTOCOL_V1 must be implemented externally; the repository does not demonstrate an already deployed compatible server.

A documented modem command is not proof that a particular modem firmware verifies hostname, trust chain and certificate time correctly. The implemented alternative carries ESP-side mbedTLS over documented AT TCP sockets; ESP verifies the CA chain, hostname and certificate time instead of relying on undocumented modem TLS hostname behavior. It never falls back to cleartext or PPP. AT transcript/TLS host tests and cross compilation still do not prove the actual module firmware or harness works.

Cryptographic randomness is centralized in runtime_random: before Wi-Fi/ADC initialization, a short ESP32-S3 SAR entropy window seeds a mutex-owned mbedTLS CTR_DRBG, then SAR is disabled. The single Wi-Fi owner coordinates every provisioning RF transition using that same mutex. A pre-start SAR-off barrier refuses reseeds until RF startup and PS_NONE succeed; transitional/unknown RF is not treated as fresh entropy. Reseeding uses qualified active RF or a short SAR window only after a confirmed stop. This project has no other ADC user; any future ADC consumer must coordinate the same ownership. TLS, session/request nonces and event installation IDs use this checked source, not an assumption that esp_fill_random always has active hardware entropy. Failure is propagated, never replaced with timestamps or a constant.

Remote authentication and business command authorization are separate checks. TLS/HELLO success does not authorize an arbitrary physical action. Local maintenance uses its separate identity; no third identity is introduced for OTA. Ordinary telemetry never contains passwords, tokens, IMEI or ICCID.

## Security / configuration profiles

All profiles share the same controller implementation. Production and ERP have no cabinet-control HTTP; Lab and Combined require explicit private-lab configuration and cellular configuration suppresses that control HTTP. Issue #15 adds one bounded local provisioning owner reusing Config Store, the Wi-Fi driver, ADH maintenance bus, existing session codec and LED worker. It is not another Network Manager: normal STA business behavior and existing generation/session ownership remain. Only a physical/first-use maintenance window has AP-only WPA2/DHCP and AP-address-bound HTTP/DNS; both stop before candidate STA tests. No APSTA channel-independence assumption, router, bridge, discovery, LAN sweep or remote command shell is introduced. The Config Store write lease binds the entire window to the startup-consumer revision and excludes concurrent console CAS through restoration. See [provisioning boundaries](PROVISIONING.md). TLS redirects are not implicitly followed. Configuration and release signing keys are separate trust roles; the release public key is a controlled build input, not a network-provided credential.

Engineering credits print once at boot or on explicit `about`; the optional page About is static. Credits have no authorization, control or background communication effect. Native serial REPL consumes bounded task/line-buffer memory; the ASCII itself is a constant and allocates no heap.

## Compatibility and release gates

Source interfaces, wire messages, business outcomes, NVS schema and partition migration are reviewed separately. Existing ERP poll/result semantics remain, while new session endpoints require server work. Historical factory/ERP layouts remain as migration references; a true dual-slot layout requires a checked capacity and a deliberate wired migration, not application OTA rewriting the partition table.

Host tests prove parser/state/persistence behaviors under their declared models, not USB electrical behavior, cellular registration, mechanical opening or power-cut rollback on a real board. See HARDWARE_VALIDATION, OTA_DESIGN, CONFIGURATION and the final delivery evidence for exact implementation status and blockers.
