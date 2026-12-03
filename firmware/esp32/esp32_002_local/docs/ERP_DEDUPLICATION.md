# ERP durable deduplication boundary

## What the firmware now enforces

The ERP task owns a single `erp_ops/last_claim` NVS blob. Version 2 stores the
latest claim/outcome/pending flag, its expiry watermark, and a bounded ring of
64 distinct claimed UUIDs. A claim with conservative `unknown` outcome must
commit this complete blob before physical FC10 is attempted. Outcome and receipt
acknowledgement updates replace the same blob. They do not evict UUID history.

A UUID found anywhere in the retained history is spent: the worker only reports
its recorded outcome, including `unknown`, even if an authenticated poll changes
its expiry. It never treats a changed expiry as permission to actuate again.
A UUID absent from history must have expiry strictly above the retained watermark
and must still pass the current network/session/expiry authorization checks.

The 65th distinct claim evicts the oldest UUID, not the watermark. This is a
bounded-flash design, not an unbounded ledger. It intentionally does not stop
normal business after 64 operations. Within the window, the firmware prevents
A -> B -> A replay even when A's expiry changes and the device reboots between B
and the replay. Beyond the window, an unchanged old expiry is still rejected by
the watermark.

## Required server contract and explicit limitation

The server MUST keep UUID, coordinates, mapping, hold duration, and the originally
issued expiry immutable. A completed or uncertain operation MUST NOT be leased
again with a refreshed expiry. A genuine new user action requires a new UUID;
uncertain physical outcomes require review, not automatic physical retry. Claims
must be issued in strictly increasing expiry order for the watermark scheme.

After eviction, this finite history cannot recognize a very old UUID whose expiry
is maliciously rewritten above the watermark by an authenticated server. The
firmware does **not** promise unlimited historical UUID deduplication against a
malicious/compromised authenticated server. That stronger property needs an
unbounded durable ledger or a protocol with signed immutable monotonic operation
sequence/epoch, not silent claims about a 64-entry ring.

## Compatibility, persistence and failures

The original version-1 single-claim blob remains readable. Load imports that one
known UUID into RAM; the next normal journal commit atomically writes version 2
under the same NVS key. Migration never erases NVS or drops the legacy receipt.
Other pre-upgrade UUIDs cannot be reconstructed and therefore have only the
legacy immutable-expiry watermark protection. Old firmware cannot parse version
2 and must fail closed rather than erase or resume operations.

Malformed/version-unknown journal data blocks worker startup. NVS blob CRC and
power-loss atomic replacement are delegated to ESP-IDF NVS. If claim persistence
returns an error, the worker does not actuate and stops, even if the commit might
actually have reached flash. After reboot, the journal may contain the complete
old state or the complete new `unknown` claim. An outcome-update error retains a
conservative pending unknown receipt in memory; only receipts, never FC10, retry.

## Network/expiry submission boundary

ADH first reads fresh controller identity, then checks the caller's guard. It
passes the same callback/context into HX118. HX118 takes its USB session lock,
checks stale receive data and the required USB generation, and runs the final
network/session/expiry guard immediately before the single USB transmit call.
No logging, waiting or allocation is inserted between this guard and submission.
This final authorization decision is the defined submission linearization point.

An invalidation observed before that point prevents FC10. An invalidation after
that point cannot retract bytes already submitted to USB/UART or undo a physical
pulse. Authorization and result evidence are separate: a valid FC10 ACK remains
`accepted` even if the network generation or lease changes after submission.
Transport failure, timeout or invalid/missing ACK produces `unknown` with
`possibly_sent=true`; there is no physical retry. USB-session continuity is still
checked to prevent responses from a different USB session being accepted.
There is no claim of an atomic wall-clock check at the physical UART edge: scheduler
preemption and downstream USB/UART buffering can cross an expiry immediately
after the final check. Strict edge-time cancellation would require hardware and
protocol support. No FreeRTOS critical section spans a blocking USB call.

## Host evidence

Run `python -B tests/test_erp_journal.py` from the project directory (C compiler
required). The test includes the real journal C source and extracts the current
worker `persist`/`may_send`/`outcome_for`/`execute` verbatim. It mocks only external
NVS, authorization, report and physical boundaries; it does not access a device,
GitHub Actions or rewrite firmware source. Builds live in a temporary directory.

Covered: unknown/accepted A -> B -> reboot -> changed-expiry A/B; 130 successful
claims across ring wrap; old-expiry watermark; version-1 migration; set failure,
pre-commit failure and durable commit with lost ACK; uncertain final outcome;
expiry mutation and invalid schema. These are host fault tests, not measured
flash power-cut or physical relay acceptance tests.

`python -B tests/test_hx118_guard.py` separately compiles the verbatim HX118
exchange functions with mocked RTOS/USB boundaries. It checks expiry introduced
while acquiring the transport lock prevents TX, network invalidation during TX
does not discard returned RX, a missing ACK is ambiguous with exactly one submit,
stale receive/USB generation rejection, and
link compatibility of both original unguarded wrappers. It does not simulate
real USB callbacks or the physical UART edge.
