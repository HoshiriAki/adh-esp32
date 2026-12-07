# ADH device server SDK — Node.js 22+

A small TypeScript protocol adapter for an **existing** business server. No runtime
packages, Web framework, database driver, ERP replacement, or device runtime.
Runtime dependencies are Node built-ins only. Development dependencies are
TypeScript and Node type declarations. See the
[R1 engineering workpackage](../../firmware/esp32/esp32_002_local/docs/R1_WORKPACKAGE.md),
[ESP32 v2 wire implementation](../../firmware/esp32/esp32_002_local/main/r1_wire.c), and
[store contract](STORAGE.md). The RAM-only Python simulator is not a production adapter.

## R1 production integration: WSS v2 only

```ts
import { DeviceLinkV2, DeviceImageServer, nodeDeviceLinkV2Upgrade, nodeHandler } from '@adh/device-server';

// Inject your DeviceStore, or explicitly opt into the local SQLite reference
// (Node >=22.13): await SqliteDeviceStore.open(approvedAbsoluteDirectory).
const link = new DeviceLinkV2({
  origin: 'https://devices.example.com',
  store: yourDurableStore,
  // Resolve the immutable provisioned device/site/model/hardware tuple. Return
  // exact key bytes, not a bearer digest, hex encoding, or a normalized string.
  resolveAccessKey: lookupProvisionedDeviceKey,
});
const imageHandler = nodeHandler(new DeviceImageServer({
  origin: 'https://devices.example.com',
  authenticate: authenticateImageBearer,
  ota: { image: fetchVettedImmutableRelease },
}));
// Install on an actual Node HTTPS server. Do not trust X-Forwarded-Proto.
httpsServer.on('upgrade', nodeDeviceLinkV2Upgrade(link));
// Route only your immutable firmware image GETs to imageHandler in the existing
// HTTPS request handler. Regular GET /api/device/v2/link is not a WSS connection.
```

`GET /api/device/v2/link` upgrades only over TLS 1.2+ as configured by the host
and selects exactly `adh.v2`. Do not mount `DeviceServer` (alias
`LegacyDeviceServer`) on the R1 device origin. There is no HTTP control fallback.
Keep one live SDK actor/process for a given authenticated principal; if multiple
processes accept upgrades, route that principal and its business API calls to the
same actor, with exclusive failover and the same durable store. The transaction
boundary protects storage across processes but is not a shared live socket router.
Configure TLS trust/renewal, ingress limits, and credential-resolver/database timeouts.

A valid `HELLO` → `CHALLENGE` → `AUTH_PROOF` → `SESSION_ESTABLISHED` → `SYNC` →
`SYNC_RESULT` does **not** authorize delivery. Only the device's subsequent
`READY` commits the selection and fences the old connection. Server IDs, boot,
session and nonces are lowercase 32-hex, and generation is `uint32` except zero.
Each text message is an exact 11-key v2 envelope, at most 4096 UTF-8 bytes, depth
8 and 192 JSON nodes. Expiry is strictly after creation, at most 120 seconds;
clock skew into the future is capped at 5 seconds. The WebSocket parser rejects
unmasked client frames, extensions in frames, binary data, invalid UTF-8, bad
control frames, and oversized fragmentation. Limits: 16 fragments, 15 seconds
per incomplete frame, 25 seconds per fragmented message, 8 waiting inbound
messages, and 32 KiB buffered writes. Backpressure closes rather than silently
dropping an ACK; reconnect reconciles persisted work.

The business API `link.issueCommand(principal, command)` uses the existing
immutable `Command` DTO. v2 maps `id` to both `commandId` and `idempotencyKey`,
and maps canonical `expiresAt` to `expiresAtMs`. Expiry strictly increases at
issuance and remains immutable across pushes; maximum TTL is 17 seconds. One
issued command at a time, bounded waiting queue (64 pending by default), no
later push while an issued result or a synchronized durable result is unresolved.
If no durable receipt arrived, the link retries an eligible push with a new
message ID and the same command/expiry; receipt, acceptance, and execution start
are not terminal. An issued command does not become `not_sent` merely because of
timeout or master restart. `link.cancelCommand` can close unissued work locally;
issued cancellation is a persisted request, not proof of physical non-execution.
An UNKNOWN result is immutable and holds later delivery for audited review.
For cutover, disable legacy ingress and retain its ledger in the same principal
store. A ready v2 device can reconcile an already issued/terminal legacy UUID
only when that exact UUID was named in `SYNC`; it is never pushed over v2.
`RESULT_ACK`, `EVENT_ACK` and `LOG_ACK` echo the relevant message ID and are sent
only after the matching durable transaction completes.

Use `link.announceOta(principal, manifest)` to announce the image selected by the existing business server for that authenticated device principal; the wire payload is `{schema:1,available:true,manifest}`. The ESP32 kind=1 manifest is unsigned; do not require publisher signatures or release keys.
`announceConfig(principal, revision)` reports availability only, not a remote
write to the device. `requestDiagnostic(principal, request, authorize)` checks a
host operator authorizer, persists the request, then sends the allowlisted
operation; response correlation, expiry and device/session are checked. No
arbitrary shell, file, memory, or actuation operations are exposed. Structured
log ingestion is allowlisted; avoid logging raw device bodies or credentials.
The image HTTPS stream keeps existing Bearer/device authentication and SHA-256 byte-integrity checks; it carries image bytes only, never commands, OTA polling, or diagnostic requests.

## Legacy-only v1 Ethernet compatibility / deployment order

`status.transport` accepts exactly `wifi | ethernet | cellular | none`; unknown
values are still rejected. This is an enum-only v1 extension: no new DTO fields,
endpoints, ACKs or protocol major version. Existing `networkState` numbers are
unchanged; any Ethernet states are appended by firmware, not renumbered.

**Upgrade the business server to this SDK before enabling device Ethernet.**
Older strict SDK releases reject `transport=ethernet`; they are not compatible
with Ethernet reports merely because both sides use `version=1`. Existing
Wi-Fi/cellular/none reports remain accepted. Ethernet has no radio RSSI, so the
firmware reports `rssiDbm:null`, not Wi-Fi signal or an invented value. All session,
durable-event, ERP expiry/idempotency and OTA authorization rules remain unchanged.

## Standalone commands

From this directory with Node 22+ and pnpm installed (no root package needed):

```sh
pnpm install --frozen-lockfile --ignore-scripts
pnpm build
pnpm typecheck
pnpm test
```

The HTTPS fixture uses `openssl` from PATH (override with `OPENSSL`). It creates a
one-day localhost certificate/private key in an OS temporary directory, trusts
that certificate only for the fixture, checks untrusted TLS rejection, and
removes the temporary material afterward. No checked-in private keys or tokens.
Temporary HTTPS fixture credentials are generated only for tests; no production OTA release key is needed. The R1 kind=1 OTA tests cover unsigned manifest/canonical-field and SHA-256 integrity checks, not publisher signatures. The separate disabled kind=2 ISP fixture may retain its own test-only signature material. After building, run the actual C/Node cross-language test from the repository root, with ESP-IDF activated (or `CJSON_DIR` pointing to its cJSON source), Node22+ and gcc available:

```sh
python firmware/esp32/esp32_002_local/tests/test_sdk_ota_contract.py
```

`NODE_BINARY` and `CC` may explicitly select the executables. The test passes unsigned manifest fixtures to the actual firmware JSON parser, 392-byte canonical encoder (if retained), and image SHA-256 verifier, and checks malformed fields, tampering, target/model mismatch and release-counter rejection. Any mbedTLS dependency is for the retained hash/other firmware functions, not RSA OTA signing. No production or test release key is required for ESP32 kind=1 OTA. Neither the Node tests nor this cross-language check constitutes hardware OTA acceptance.

## Embed the legacy HTTP API on a separate compatibility origin

```ts
import { DeviceServer, nodeHandler, staticBearerAuth } from './dist/src/index.js';
const sdk = new DeviceServer({
  origin: 'https://devices.example.com',
  store: yourDurableStore, // implement DeviceStore; see STORAGE.md
  authenticate: staticBearerAuth([{ token: secretFromYourVault, principal: {
    deviceId: 'gateway-1', siteId: 'site-1', model: 'YN038', hwRev: 'rev-a',
    // protocol omitted => strict v1. Set exactly 0 only for provisioned legacy.
  }}]),
  onError: () => metrics.increment('device_sdk_storage_or_internal_failure'),
});
const deviceHandler = nodeHandler(sdk);
// In your existing server callback: await deviceHandler(req, res).
// Route only owned device/image paths to it; other business routes stay yours.
```

For a non-Node host adapter call `sdk.handle({method,path,authorization,body,
contentType})`; `body` is the **raw** UTF-8 bytes, not an already parsed object.
A Web framework's ordinary JSON parser may erase duplicate fields and must not
run first. The SDK returns `{status, headers, body}` and never redirects. The
Node adapter checks duplicate authentication/content headers, explicit body
length, 8 KiB body limit and disallows transfer-encoding. Configure the surrounding
HTTPS server/reverse proxy with body/header/socket timeouts, connection limits,
rate limits, certificate renewal, and raw-header protections. Production traffic
must use verified HTTPS; a trusted TLS-terminating proxy is an explicit host trust
boundary, never a reason to expose the plaintext backend publicly.

The injected authenticator resolves **one immutable device/site/model/hardware
principal** from the Bearer credential. Never derive principal from JSON or the
site URL. The static helper compares SHA-256 token digests in constant time; a
custom authenticator can use your vault/credential database. It must fail closed
and must not log credentials. Provision distinct credentials for distinct
principals and handle token rotation without dropping durable device history.

[examples/https.ts](examples/https.ts) is a complete minimal Node HTTPS demo.
Set `DEVICE_ORIGIN`, `DEVICE_TOKEN`, `DEVICE_ID`, `DEVICE_SITE`, `DEVICE_MODEL`,
`DEVICE_HW_REV`, `TLS_CERT_FILE`, `TLS_KEY_FILE`; optional `PORT` defaults to 8443.
The demo binds loopback, uses `MemoryDemoStore`, and deliberately emits a RAM-only
warning. The real firmware origin is `https://DNS-name` **without a port or path**;
use externally managed port 443/TLS routing for an actual provisioned device.
The ephemeral local fixture port is a test connection detail, not a new wire
configuration. Never copy the demo memory store into a production server.

## Endpoints and exact wire

The table below documents the legacy HTTP v1 compatibility surface only. It is not the R1 production control or OTA path. R1 receives OTA_AVAILABLE over WSS and downloads image bytes over HTTPS; it does not poll an HTTP manifest endpoint.

All POSTs use JSON and `Authorization: Bearer <credential>`. HTTP 200 with the exact
application ACK is required; errors have `{ "error": "fixed_code" }`. Bootstrap
alone never authorizes polling. Strict JSON rejects duplicate decoded keys, NUL,
invalid UTF-8, nonfinite values, excess depth and bodies larger than 8192 bytes.
Required DTO fields/types are validated, including all telemetry subobjects and
PDP states/CID0/IPv4/IPv6. Forward-compatible extra HELLO/REPORT fields are ignored,
not promoted into identity/authority. OTA and ERP envelopes are exact.

| Method | Path | Contract |
| --- | --- | --- |
| POST | `/api/device/v1/session/bootstrap` | DEVICE_HELLO → SERVER_HELLO_ACK; pending 30s session |
| POST | `/api/device/v1/session/ready` | DEVICE_SESSION_REPORT → SERVER_REPORT_ACK; lease 5000..120000ms |
| POST | `/api/device/v1/events` | DEVICE_EVENT → EVENT_ACK only after durable commit |
| POST | `/api/lockers/gateway/{siteId}/poll` | `{}` → `{command:null}` or immutable command |
| POST | `/api/lockers/gateway/{siteId}/commands/{uuid}/result` | `{outcome}` → `{operation:{id,status}}` |
| POST | `/api/device/v1/firmware/manifest` | legacy v1 only; not used by R1; snake_case query → schema/available/manifest |
| GET | provider's immutable manifest image path | same principal/Bearer; exact bytes; no redirect |

HELLO example (all random fields below are illustrative only):

```json
{"version":1,"type":"DEVICE_HELLO","deviceId":"gateway-1","model":"YN038","hwRev":"rev-a","firmwareVersion":"1.0.0","bootId":"11111111111111111111111111111111","generation":7,"sessionNonce":"22222222222222222222222222222222","requestId":"33333333333333333333333333333333","capabilities":["erp-e100","events-v1"]}
```

The ACK copies deviceId/bootId/generation/sessionNonce/requestId exactly and adds
`type:SERVER_HELLO_ACK` and a cryptographically random restricted sessionId.
REPORT copies the same session tuple with a **new requestId**, full frozen
`adh`/`status` snapshot; ACK changes type to `SERVER_REPORT_ACK` and adds
`leaseMs:60000` by default. See [fixtures](test/fixtures.ts) for a complete current
report including PDP fields. Repeated request IDs or nonces return 409; no cached
ACK can bless a different request. Parallel active/probe sessions are supported.

```json
{"version":1,"type":"DEVICE_EVENT","sessionId":"example-session","generation":7,"id":"55555555555555555555555555555555-0000000000000001","sequence":"1","uptimeMs":"12345","eventType":4,"encoding":"hex","payload":"7b7d"}
```

```json
{"version":1,"type":"EVENT_ACK","sessionId":"example-session","generation":7,"id":"55555555555555555555555555555555-0000000000000001"}
```

uint64 sequence/uptime are decimal **strings**. Event ID suffix equals sequence.
Same ID/content is ACKed again without a second business effect, even in a new
session. Changed immutable event payload/type/sequence/uptime returns 409.

## ERP immutable issuance and receipt semantics

Business code calls `await sdk.issueCommand(principal, command)`; there is no
remote issuance endpoint in this SDK. Example command wire:

```json
{"id":"00000000-0000-0000-0000-000000000001","siteId":"site-1","mappingVersion":"E100","holdMs":200,"row":10,"column":4,"expiresAt":"2030-01-01T00:00:00.000Z"}
```

Rows 1..10, columns 1..4; only E100/200ms. UUID and **every** command field,
including original expiry, are immutable. Expiry must be future UTC with
milliseconds (year 2025+), strictly greater than the durable issuance watermark,
and remaining TTL **1..17000ms** at issuance/poll to match the firmware's 17s
physical execution guard (use margin for network latency/clock skew). Queue
selection is oldest-expiry first; claim is one-shot and committed before reply.
If an HTTP poll reply is lost, the issued command stays unresolved for manual
reconciliation, never automatically leased again. Subsequent polls return null
while one issued operation is unresolved. Expired queued operations are skipped,
not given a new expiry. The original UUID/watermark remain durable.

`{"outcome":"accepted"}` returns `completed` (controller ACK, **not** observed
physical door-open); `not_sent` returns `failed`; `unknown` returns `needs_review`.
Duplicate identical outcomes are idempotent, conflicting outcomes 409. Unknown
must enter your audited human workflow, never be requeued or retried with a new
expiry. Receipt delivery is authenticated but allowed after session loss, as the
firmware has a durable pending receipt. Unknown command IDs are rejected.
Explicit principal `protocol:0` allows ERP migration without sessions, disables
v1 events/OTA and never auto-downgrades a failing strict-v1 principal.

## OTA publishing — unsigned ESP32 application manifest

Inject `OtaProvider` with `manifest(principal, request)` and `image(principal,path)`. No provider => `{schema:1,available:false}`. R1 production devices receive `OTA_AVAILABLE` over WSS; the image is downloaded through the HTTPS image endpoint. Do not add HTTP manifest polling or use the image stream for control messages.

The unsigned manifest uses exact snake_case fields:

```json
{
  "kind": 1,
  "release_counter": 2,
  "image_size": 123456,
  "model": 1,
  "target": "YN038-V1.1",
  "version": "1.0.1",
  "url": "https://devices.example.com/firmware/app.bin",
  "sha256": "64 lowercase hex characters"
}
```

Values are illustrative; production target/model must come from the real device/profile. The first R1 candidate starts at release counter 1 and subsequent releases increment it. Counter is ordinary release metadata/downgrade guard, not publisher authentication.

Use `createManifest({release_counter,model,target,version,url}, image)` (or an equivalently named helper) to derive exact `image_size` and SHA-256 from the image. No `createSignedManifest`, `signManifest`, `verifyManifest`, RSA key, private key, public key or external signing configuration is required for ESP32 kind=1 OTA. The C and TypeScript implementations must agree on the exact field types, bounds and canonical representation. If the existing 392-byte `ADHUPD1\0` encoding is retained, it is for deterministic cross-language serialization only and is not signed.

The provider selects an immutable image for the authenticated device principal. `image` returns `{bytes,manifest}` for that immutable release path. SDK checks same HTTPS origin, exact requested path, image length and SHA-256 **before** sending bytes; the device independently repeats exact-length and SHA-256 checks before committing the inactive slot. No external fetch/proxy/redirect behavior exists. Do not change a release path's bytes after manifest creation. The existing device Bearer/session authentication and HTTPS transport remain; they do not authenticate the firmware publisher. If both manifest and image are replaced together, the SHA-256 check cannot identify that replacement. This limitation is intentional for this project.

Only ESP32 kind=1 is supported by this OTA publishing contract; it is not ADH ISP. The separate kind=2 ISP path remains `NOT_SUPPORTED`.
## Errors and persistence

400 invalid DTO/JSON; 401 missing/invalid credential; 403 identity mismatch or
legacy-disabled v1; 404 unknown path/site/image; 405 wrong method; 409 replay,
session/event/command conflict or watermark violation; 411 missing length (Node
adapter); 413 oversized body; 415 non-JSON; 500 storage/internal/provider failure.
No token, body or database error details are returned to the device. Use
`onError` to record sanitized operational telemetry; do not throw from it.

Read [STORAGE.md](STORAGE.md) before integrating a DB. It specifies atomic
nonce/request replay, sessions, event ledger/outbox, immutable command issuance,
expiry watermark, claims/receipts, isolation, retention and crash behavior.
The controlled-store tests establish commit ordering and failure propagation;
they **do not prove your chosen database adapter is durable**. No hardware PDP,
cellular TLS, disconnect switching, OTA partition/rollback or door-state claim is
made by these host/HTTPS fixtures.
