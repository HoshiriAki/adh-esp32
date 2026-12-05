# ADH Full-Duplex-Only Communication Contract

**Status:** Approved architectural constraint  
**Applies to:** `esp32-integrated-development` and its successor firmware  
**Implementation language:** C + ESP-IDF  
**Business compatibility baseline:** PR #23 — the field-installed YN038 V1.1 firmware  
**Transport direction:** Full duplex only; no task polling fallback

## 1. Decision

The ADH ESP32 runtime shall use a persistent, authenticated, full-duplex connection as its sole business-control communication model.

The device and ERP server may independently initiate application messages at any time while the session is established.

The device shall not periodically request or claim work. The server shall push commands to the device over the established session.

This is a normative architecture decision, not an optional optimization.

### Explicitly prohibited in the production runtime

- Periodic task polling, including `GET /tasks`, `POST /poll`, or equivalent claim-work loops.
- Long-polling as a substitute for a persistent full-duplex session.
- HTTP polling as an automatic fallback when WSS is unavailable.
- Maintaining two competing task schedulers (push and pull).
- Treating a heartbeat, lease renewal, or reconnect as a task-fetch operation.
- Replaying a physical command merely because its transport acknowledgement was lost.

There is no polling compatibility mode in the production communication architecture. If the full-duplex session cannot be established, the device remains disconnected, preserves durable work/results, applies the defined network recovery policy, and reports the connection failure through local diagnostics. It does not silently fall back to task polling.

## 2. Compatibility and authority boundaries

### 2.1 PR #23 is the business behavior baseline

PR #23 and its field-installed image are the reference for existing stable cabinet behavior. The successor implementation must preserve the behavior and externally observable contract of that version before and throughout communication migration.

The baseline includes, at minimum:

- YN038 V1.1 cabinet operation and the ESP32-S3 / HX118 / ADH814E / E100 device chain.
- Existing E100 identity and capability checks.
- The 10-row by 4-column cabinet coordinate model.
- Existing Modbus RTU framing, FC10 operation semantics, response validation and hardware mapping.
- The single authoritative ADH physical-control owner.
- Serial physical execution.
- Command identity / UUID deduplication.
- Durable pre-execution state recording.
- The distinction between confirmed success, confirmed rejection/failure and an indeterminate physical outcome (`UNKNOWN`).
- Durable result reporting and acknowledgement.
- No automatic replay of an operation whose physical execution may already have occurred.
- Existing local hardware and maintenance behavior, except where an explicitly approved requirement changes it.

Communication refactoring must not change cabinet business semantics. PR #23 remains the compatibility oracle; its polling transport is not retained as a production fallback.

### 2.2 Responsibility boundaries

- The ERP server is authoritative for task creation, scheduling, cancellation, expiry and server-side durable delivery state.
- The ESP32 is authoritative for its local durable receipt state, physical execution state and device telemetry observations.
- The ADH Control Owner is the only component permitted to submit physical cabinet operations.
- The Network Manager is authoritative for active network selection and transport lifecycle.
- The Session Manager is authoritative for authenticated connection/session state.
- The Communication Runtime transports messages; it does not decide whether a physical action is safe to repeat.

## 3. Transport architecture

### 3.1 Business control channel

Use **WSS (WebSocket over TLS)** as the persistent, authenticated, full-duplex business-control channel.

One established session carries both directions:

**Server to device**
- Command delivery.
- Command cancellation or expiry notification.
- Configuration update notification.
- Device management requests.
- OTA availability / release notification.
- Session control messages.

**Device to server**
- Device status and telemetry.
- Events and diagnostics selected for remote reporting.
- Command receipt / acceptance.
- Command execution state.
- Command results.
- Result acknowledgement processing.
- OTA progress and outcome.
- Connection and network state changes.

The device and server must be able to send application messages independently; neither direction waits for a periodic request from the other.

### 3.2 Network bearer abstraction

The same application protocol and session semantics must work over the supported network bearers:

1. Ethernet (W5500) — highest priority.
2. Wi-Fi — second priority where enabled by the product profile.
3. Cellular (ML307R) — fallback.

The field YN038 profile may use Ethernet then Cellular, with Wi-Fi STA excluded from ERP routing where that is the confirmed hardware/product configuration. A provisioning AP is a separate local configuration interface and must not be confused with the ERP uplink.

Each bearer supplies a stream-transport implementation to the shared WSS/TLS and application protocol layers. The application protocol must not contain bearer-specific business logic.

ML307R's current AT Socket / TLS implementation must be evaluated and extended for sustained bidirectional streaming. An HTTP request implementation that opens, posts and closes a socket is not sufficient evidence of WSS support. Validate modem firmware, socket mode, receive behavior, buffer limits, keepalive behavior, TLS support, and reconnect semantics on the actual module.

A bearer change invalidates the old transport and authenticated session. Establish a new connection and authenticate again; do not carry authorization from the previous bearer/session into the new one.

### 3.3 Heartbeat is not polling

WebSocket Ping/Pong and any application-level heartbeat are connection-health mechanisms only.

They may:
- Detect a dead or half-open connection.
- Measure round-trip time.
- Maintain NAT/modem path state where required.
- Trigger connection recovery.

They must not:
- Ask whether work is available.
- Claim or reserve a task.
- Return a task batch.
- Renew a task-fetch cursor as a side effect of fetching work.

The modem driver's UART receive/event loop is not application task polling. The prohibition concerns business-level periodic requests for work.

### 3.4 Reconnection is not polling

After a connection failure, the device may use bounded exponential backoff with jitter to re-establish WSS. Once connected, it performs authenticated session establishment and explicit synchronization over that same WSS connection.

It must not switch to HTTP polling while waiting for WSS recovery.

## 4. Message contract

All application messages use a versioned envelope. The final wire schema is to be defined in a separate protocol specification before implementation, but it must support at least:

- Protocol/schema version.
- Message type.
- Unique message ID.
- Device instance identity.
- Boot/session epoch or equivalent fencing value.
- Creation time and, where relevant, expiry/deadline.
- Correlation ID for request/response relationships.
- Command ID and idempotency key for command-related messages.
- Payload.
- Integrity/authentication protection provided by the authenticated WSS session.

The message protocol must define maximum message size, fragmentation policy, backpressure, queue limits, malformed-message handling, and compatibility rules. Do not assume unbounded RAM or allocate from untrusted message lengths without limits.

### 4.1 Initial message families

Names below are logical message families; exact serialized names and payload schemas are fixed in the protocol specification.

| Direction | Message family | Purpose |
|---|---|---|
| Bidirectional | `HELLO` / `SESSION_ESTABLISHED` | Establish and confirm authenticated session |
| Server → device | `COMMAND_DELIVERY` | Push a command |
| Device → server | `COMMAND_RECEIVED` | Confirm durable receipt |
| Device → server | `COMMAND_ACCEPTED` | Confirm validation and acceptance for execution |
| Device → server | `COMMAND_STATE` | Report queued / started / indeterminate state |
| Device → server | `COMMAND_RESULT` | Report durable execution result |
| Server → device | `RESULT_ACK` | Confirm durable server-side result receipt |
| Server → device | `COMMAND_CANCEL` | Request cancellation subject to execution-state rules |
| Bidirectional | `DEVICE_STATUS` | Device and runtime status |
| Bidirectional | `HEARTBEAT` | Connection health only |
| Server → device | `CONFIG_UPDATE` | Notify of authorized configuration change |
| Server → device | `OTA_AVAILABLE` | Notify of signed firmware release |
| Device → server | `OTA_STATUS` | Report download / verify / install / boot outcome |
| Bidirectional | `SYNC` / `SYNC_RESULT` | Reconcile durable state after reconnect |

The exact names may be normalized during protocol design, but their semantics must remain.

## 5. Durable command delivery and physical safety

The transport is allowed to redeliver a message. The application must not duplicate its effect.

### 5.1 Required command lifecycle

1. The server durably records a command before attempting delivery.
2. The server pushes the command over WSS.
3. The device validates message structure, command identity, target device, model/capability, coordinate, deadline and authorization.
4. Before acknowledging durable receipt, the device persists the command identity and receipt state.
5. The device sends a receipt/acceptance acknowledgement.
6. The ADH Control Owner serializes physical execution.
7. The device persists the physical execution state and result.
8. The device sends the durable result.
9. The server durably records the result and sends `RESULT_ACK`.
10. The device clears the pending result only after validating the matching server acknowledgement.

The exact split between `COMMAND_RECEIVED` and `COMMAND_ACCEPTED` must be explicit: receipt means durably recorded; accepted means validated and admitted by the device's execution policy. Neither means the physical action has succeeded.

### 5.2 Duplicate delivery

- A repeated command ID / idempotency key must resolve to the existing durable state.
- A duplicate must not enqueue a second physical operation.
- If a result is already durable, resend that result rather than execute again.
- A stale, expired, wrong-device, wrong-model or unauthorized command must be rejected with a durable or otherwise auditable reason according to the protocol contract.

### 5.3 Indeterminate physical outcome

If a command may have reached the physical controller but the device cannot prove the outcome, persist `UNKNOWN` (or the equivalent indeterminate state).

- Do not automatically resend the physical FC10 action.
- Reconnect and report the indeterminate result.
- Resolve only through an authoritative reconciliation procedure or a new, separately authorized command.
- Loss of a transport acknowledgement must never be interpreted as proof that the physical operation did not happen.

Exactly-once physical execution cannot be claimed merely from WebSocket delivery or message IDs. The design must provide durable deduplication and safe handling of indeterminate outcomes.

### 5.4 Cancellation

Cancellation is state-dependent:
- A command not yet admitted to physical execution may be cancelled.
- Once physical execution may have started, cancellation cannot claim that the action was undone.
- Cancellation must not erase an existing `UNKNOWN` state or durable result.

## 6. Reconnect and synchronization

On every new WSS session:

1. Establish TLS and validate the server certificate/hostname.
2. Authenticate the device using the approved device identity and credential protocol.
3. Establish a new session epoch/fencing context.
4. Reject or fence messages from an obsolete connection/session.
5. Exchange synchronization metadata over WSS.
6. Reconcile server-pending commands against device durable receipt/execution records.
7. Resend unacknowledged durable results.
8. Resume normal bidirectional messaging.

The sync exchange is event/state reconciliation, not a request for a new task batch. It must not recreate the polling model under another name.

The server must support durable per-device pending delivery and replay of unacknowledged commands. The device must support durable command deduplication and replay of unacknowledged results. Retention, compaction, maximum backlog and conflict rules must be specified.

## 7. Network transition and connection ownership

- Network Manager owns bearer selection and transition.
- Communication Runtime owns the active stream.
- Session Manager owns authentication and session fencing.
- A bearer change closes or invalidates the old stream and session.
- A new bearer must establish a new authenticated session before commands are admitted.
- Pending durable commands/results survive bearer changes and reboot.
- No task polling is used during transition or reconnection.
- Backoff and retry limits must not discard durable business state.
- A connection may be considered ready only after authentication and synchronization requirements are met.

Ethernet > Wi-Fi > Cellular remains the priority order. Product profiles may disable a bearer only when the hardware/profile explicitly requires it; a missing cable or unavailable bearer must not prevent fallback to the next enabled bearer.

## 8. OTA relationship

WSS is the control plane for firmware update notification and status. Firmware image transfer may use a separate authenticated HTTPS download stream.

Required flow:

1. Server sends `OTA_AVAILABLE` over WSS.
2. Device validates release metadata and authorization.
3. Device downloads the artifact over HTTPS into the inactive OTA slot.
4. Device validates signature, target/model, version/counter policy, image integrity and size.
5. Only a complete valid image may be selected for boot.
6. The current active image remains untouched during download.
7. Bootloader pending-verify / health confirmation / rollback semantics remain authoritative.
8. Device reports update and boot outcome over WSS after the new session is established.

A failed WSS connection or interrupted HTTPS download must not damage the active image. OTA transfer must respect modem socket constraints and memory budgets; do not assume control and bulk-download sockets can run concurrently on every bearer.

Factory Recovery remains independent of the normal application and must be qualified on the target hardware. A/B application slots do not replace the need for a tested recovery path.

## 9. Provisioning and autonomous identity

The full-duplex transport depends on a separately specified and qualified device identity/enrollment lifecycle.

The design must support factory-fresh devices without manually pre-writing a per-device business identity during firmware flashing. The exact identity authority, credential bootstrap, key provisioning, rotation and recovery rules must be specified separately; this contract does not silently decide those details.

Provisioning AP availability is independent of ERP uplink validation:
- Testing server connectivity must not unexpectedly disable the configuration AP.
- Reconnecting a phone must resume the existing configuration workflow.
- A failed uplink validation must not erase configuration progress.
- Device identity, server origin, site assignment and authentication credentials remain distinct concepts.

## 10. Implementation constraints

- Continue with C + ESP-IDF. Rust is not introduced by this decision.
- Preserve PR #23 business behavior before and during the communication migration.
- Keep modules independently testable with explicit interfaces and single resource ownership.
- Do not create multiple owners for network, session, event journal or physical ADH control.
- Keep message parsing bounded and non-blocking where required.
- Use bounded queues and explicit backpressure; do not allow a slow network to block the physical control owner.
- Avoid unbounded dynamic allocation and unbounded message accumulation.
- Do not increase every task stack speculatively. Measure stack high-water marks under worst-case TLS, WSS, parsing, USB, Modbus, logging and concurrent workload.
- Preserve the actual field-proven HX118 / E100 / Modbus behavior and test it independently of transport.
- Do not change hardware GPIO or electrical assumptions without confirmed board evidence.

## 11. Required qualification

### Protocol and server tests
- Bidirectional simultaneous send/receive.
- Server push while device is uploading telemetry/results.
- Server restart and reconnect.
- Duplicate delivery and duplicate acknowledgements.
- Lost receipt acknowledgement.
- Lost result acknowledgement.
- Out-of-order messages and stale session fencing.
- Expired and cancelled commands.
- Server durable queue recovery.
- Backpressure and bounded queue exhaustion.
- Malformed, oversized and unsupported-version messages.
- TLS certificate failure and credential rejection.

### Device and network tests
- Ethernet-only WSS.
- Wi-Fi-only WSS where enabled.
- Cellular-only WSS over the actual ML307R firmware and AT Socket mode.
- Ethernet → Wi-Fi → Cellular transitions.
- Cellular registration loss, PDP loss and recovery.
- Link flapping and repeated reconnect.
- Device reboot with pending command/result.
- Server reboot while a command is in progress.
- Long-duration bidirectional traffic with stack/heap monitoring.
- No hidden HTTP polling when WSS is unavailable.

### Physical business regression
- Preserve the PR #23 10×4 cabinet mapping.
- Preserve E100 identity/capability validation.
- Preserve serialized physical execution.
- Verify FC10 response handling.
- Verify duplicate command does not repeat physical action.
- Verify uncertain outcome remains `UNKNOWN`.
- Verify result survives network loss and reboot.
- Verify remote command completion against the actual cabinet.

### Explicit acceptance gates

A successful Host test or WSS handshake alone is not sufficient.

Report separately:
- protocol/server qualification;
- ESP-IDF build qualification;
- each bearer qualification;
- ML307R real-modem WSS qualification;
- physical cabinet business regression;
- reconnect and durable-delivery qualification;
- OTA / Recovery qualification;
- long-duration resource qualification.

Any unexecuted hardware test remains `NOT_RUN`, not PASS.

## 12. Migration rule

Migration is performed against PR #23 as the business compatibility oracle.

- First establish and freeze the field business regression suite.
- Then introduce the modular C architecture.
- Then replace task polling with WSS push delivery.
- Adapt the server and device together.
- Do not keep a production polling fallback.
- Do not alter the physical business contract to simplify the new transport.
- Do not merge or release until the full qualification gates are satisfied.

The old polling implementation may remain temporarily in isolated migration fixtures or historical tests to compare business behavior, but it must not be linked into or enabled by the production runtime.

## 13. Completion definition

The communication migration is complete only when:

1. The production device has no task polling / long-polling path.
2. The server pushes commands over the authenticated persistent WSS session.
3. Device and server can send application messages independently.
4. Commands and results survive disconnects and reboots through durable state and synchronization.
5. Duplicate delivery cannot duplicate physical execution.
6. Indeterminate physical outcomes remain safe and reconcilable.
7. All supported bearers implement the same application protocol.
8. ML307R has passed real-modem sustained bidirectional WSS testing.
9. PR #23 cabinet business behavior is preserved by regression and physical qualification.
10. OTA control and recovery operate without risking the active bootable image.
11. No polling fallback is required to claim service availability.

**Final invariant: one full-duplex business communication model, one authoritative physical-control path, durable delivery in both directions, and no polling fallback.**
