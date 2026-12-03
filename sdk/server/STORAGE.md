# Durable store contract (normative)

`DeviceStore` is the production integration seam, not a database implementation.
`MemoryDemoStore` is only a bounded test/demo implementation: **restart destroys
replay defenses, event accounting and physical-command safety history**. TLS does
not make RAM durable. The Python simulator has the same RAM-only limitation.

## Transaction guarantees

An adapter MUST provide a SERIALIZABLE transaction per authenticated principal
(device/site/model/hardware tuple), across **all server processes**, not merely a
JavaScript mutex. Every read/write in the callback uses that transaction's DB
connection/snapshot. Resolve the returned Promise only after the durable commit
barrier (WAL/fsync, replication quorum as required by your failure model). A
successful callback is not a successful commit. Reject on commit/IO/serialization
failure; roll back every mutation, including nonce/request reservations. Never
swallow errors or substitute RAM when the database is unavailable. SDK returns a
non-ACK 500 and calls `onError` for unexpected storage failures. Observability
handlers must not throw or log tokens, bodies or unredacted error messages.

The callback may be retried on serialization failure. It must not perform network
calls, publish messages or modify business state outside the transaction. SDK
callbacks only use the typed transaction. Return detached records: callers cannot
mutate a committed record by keeping a JavaScript object reference. Transaction
objects must not escape the callback.

Suggested relational schema (adapt names, not guarantees):

- principal row/key with a transactional lock; stable immutable ownership binding;
- request IDs UNIQUE(principal, request_id), nonce UNIQUE(principal, session_nonce);
- sessions UNIQUE(principal, session_id), boot/generation/nonce, ready, expiry,
  frozen telemetry JSON; indexes for active-ready lookup;
- events UNIQUE(principal, full_event_id), immutable sequence/uptime/type/encoding/
  payload, original envelope and business-ingestion outbox;
- commands UNIQUE(principal, uuid), immutable signed-off wire fields, state,
  immutable terminal outcome, audited operator-review linkage;
- one nondecreasing expiry watermark per principal.

Use parameterized SQL, constraints and conditional updates; do not implement
`get` outside the transaction followed by an unguarded insert. A principal row
lock is a simple implementation; SERIALIZABLE + transaction retry is another.
Do not leak device state across credential ownership or provisioning migrations.

## Exact atomic boundaries

1. HELLO: reserve request ID and nonce + create pending session atomically. Nonce
   uniqueness spans boots/generations, so replay cannot be hidden by changing boot.
2. REPORT: reserve request ID + validate pending/current session + renew ready
   lease + store frozen telemetry atomically. Epoch/nonce/boot must all match.
3. EVENT: validate session + compare full immutable event content + insert event
   exactly once. Business accounting/outbox insertion MUST be in the **same DB
   transaction** as first event insertion. Duplicate uploads must not reapply the
   business effect. Session/generation are transport envelope fields and excluded
   from immutable content so an unACKed journal item can survive reconnection.
   `EVENT_ACK` becomes externally visible only after durable commit resolves.
4. Issue: create immutable UUID command + advance expiry watermark atomically.
   Expiry strictly increases at issuance with remaining TTL 1..17000ms (firmware
   guard); queued commands are delivered oldest
   expiry first. Reject rewritten UUIDs even after completion/manual review.
5. Poll: ready-session authorization + queued-to-issued claim atomically. Only
   one unresolved issued command is allowed. Claim commit precedes HTTP 200.
   Concurrent polls cannot deliver the same operation. A lost poll response is
   ambiguous: **never automatically requeue**. This conservative SDK favors
   manual reconciliation over potentially repeating a physical action.
6. Receipt: issued-to-terminal outcome + business ledger/outbox atomically.
   Repeat identical receipt is idempotent. A different terminal result conflicts.
   `unknown` => `needs_review`, never requeue, never change expiry. `accepted`
   means controller ACK only, not a measured physical door-open state.

Pending receipts intentionally require authentication but not a current session;
firmware must deliver durable receipts after reset or loss of ADH identity.
Unknown UUIDs are rejected rather than fabricating operation records. Import
historical issued operations through a controlled audited migration if needed.

## Retention, expiry and failures

Do not TTL-delete replay keys, event IDs, UUID history or expiry watermark merely
because the session lease expired. Their lifetime is longer than a connection or
boot; define archival/tombstone retention with the device provisioning lifecycle
and threat model. Never lower the watermark on backup restore. Never garbage
collect an unresolved issued command to unblock the next command. Manual review
is an ERP/business workflow outside this SDK; preserve the old immutable record
and explicit audit, do not mutate/reissue it as a new lease.

Use a trustworthy UTC clock with bounded skew; server leases are milliseconds and
ERP expiry is canonical ISO UTC with milliseconds. Enforce transaction/storage
capacity, timeouts, request concurrency and per-credential rate limits at the
host. Fail closed at capacity. Sessions may coexist because WiFi cutback probes
run alongside an active cellular session. Do not invalidate all other sessions
on HELLO. Image authorization uses the same principal; a multi-minute firmware
GET deliberately does not require a still-live short control lease.

## Adapter acceptance checklist

Run SDK tests and equivalent tests against the actual DB adapter:

- pause after callback completion but before durable commit: no EVENT_ACK;
- fail commit after insert: no ACK and no event/business ledger row;
- concurrent identical/different event payloads: one effect / conflict;
- restart and replica failover: previously committed replay keys remain;
- concurrent polls/issuance: one issued delivery and strict watermark order;
- commit failure at every session/claim/receipt write: full rollback;
- crash after claim commit before response: no automatic physical replay;
- unknown receipt retries: stable `needs_review`, no requeue;
- backup restore and archive: immutable UUIDs and watermark survive.

The bundled controlled-store tests prove handler commit ordering and rollback
expectations, not the durability of a particular database engine.
