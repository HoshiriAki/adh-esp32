# Independent persistent event journal

## Scope and integration

This is the **real ESP-IDF NVS implementation**, not the existing ERP operation
journal. `main/event_journal.c` uses its own **dedicated `event_log` NVS
partition**, `evt_journal` namespace and `snapshot` key. It never opens the default
`nvs` partition and neither reads nor modifies `erp_ops` / `last_claim`; ERP
actuation deduplication and this telemetry outbox have different lifetimes and
must remain separate. Partition separation prevents telemetry traffic from
consuming storage needed by the persistent ERP operation history.

Integrator changes (not made by this task): add `event_journal.c` to the existing
component sources; dependencies are `nvs_flash`, FreeRTOS and the shared
`runtime_random` service. Seed that service with `runtime_random_init()` early in
boot as specified by its API, before initializing event storage. Call
`event_journal_init()` **once**, before producers start.
It internally calls `nvs_flash_init_partition("event_log")` and opens storage via
`nvs_open_from_partition("event_log", "evt_journal", ...)`; main does not need to
initialize this partition. Default NVS initialization remains a separate concern.
It loads/validates the durable queue, creates eight RAM staging slots and starts
a priority-1 `event_writer` task with 3072-byte stack. There is no extra
worker/flush owner required in main.

The OTA partition table reserves `event_log,data,nvs,0x118000,0x8000`: 32 KiB in
the gap after OTA metadata and before `ota_0`. Legacy configuration offsets and
the existing default NVS are unchanged. No old-default-partition event migration
is performed: this is a new, unreleased feature with no deployed event data.
Legacy partition layouts without `event_log` return an initialization error;
there is **no fallback to default NVS** and local control must remain available.

Do not automatically erase NVS on init failure: that also destroys unsent events
and ERP actuation history. Log a maintenance fault, keep local control available,
and leave remote functions requiring persistent safety state disabled. Journal
failure is returned, not asserted, and must not become `ESP_ERROR_CHECK()` in the
local control path. This component never erases a namespace or the partition.

### APIs

See `main/event_journal.h` for exact declarations and return values.

| Caller | API | Guarantee / handling |
| --- | --- | --- |
| Control task | `event_journal_submit(type, bytes, len, uptime_ms)` | Zero-wait bounded RAM copy; no NVS/network/mutex wait. `ESP_OK` means staged **not durable**. Ignore/report failure without waiting or retry-spinning. Not ISR-safe. |
| Boot/critical-event non-control task | `event_journal_append(type, bytes, len, uptime_ms, optional_record)` | Synchronous NVS set+commit; `ESP_OK` means durable, optional output includes full ID. Can block on flash. `ESP_ERR_TIMEOUT` means mutex busy; reschedule outside control. |
| Network worker | `event_journal_peek(&record)` | Oldest **durable** event; `NOT_FOUND` means empty. Copy retains ID across retry, reboot, and Wi-Fi/cellular changes. |
| Network worker | `event_journal_ack(exact_id)` | Remove only the current durable head, after authenticated server acceptance of this exact ID. Wrong/stale/out-of-order ACK does not write. No local timeout/age/range deletion. |
| Diagnostics | `event_journal_get_stats(&stats)` | Durable/staged counts and latched storage error. `TIMEOUT` means busy; try next tick. |

`flush_one()` is exposed for deterministic tests/maintenance; the production
writer owns normal flushing. It persists at most one staged record per invocation.
The writer wakes immediately on submit and successful ACK, and retries on a
one-second timer when full or mutex-busy. There is **no strict durability deadline**
under full storage, long flash operations or task starvation. Do not rely on the
one-second poll as a power-fail hold-up guarantee.

Only nonzero `uint16_t` event types are accepted. Type meanings and payload schema
are versioned by the application protocol; suggested integration allocation is
control types below `0x100`, network/session types `0x100..0x1ff`. Payload is binary,
0..256 bytes, copied by value; network code must use `payload_len`, not `strlen()`.
Use protocol-appropriate escaping/base64/hex rather than assuming NUL termination.
`uptime_ms` is the producer's capture uptime, not UTC. No pointers are persisted.

Example nonblocking control emission:

```c
/* Perform/finish local control independently; never undo it because logging fails. */
esp_err_t log_result = event_journal_submit(1, event_bytes, event_length, uptime_ms);
/* Accumulate an in-RAM diagnostic if log_result != ESP_OK; no retry loop here. */
```

The server must durably deduplicate by authenticated device identity + full event
ID, then return that exact ID in an authenticated ACK. Merely sending a request,
receiving HTTP 200 without the expected ID, a transport timeout, a session change,
or an ERP command acknowledgement is **not** event acceptance. If the server
accepted an event but the device lost its ACK, the same event is uploaded again.
Duplicate ACKs return `INVALID_STATE` once the head advanced and cannot accidentally
remove the next event. This is at-least-once upload, **not exactly-once delivery**.

## Durable representation and identity

The queue is bounded at **16 durable events**, plus **8 RAM staging events**. Full
queues **reject newest**; they never overwrite or age out an unacknowledged event.
When durable storage is full, the writer leaves staging untouched. Producers may
fill remaining RAM staging, after which submit returns `ESP_ERR_NO_MEM`. Overflow
must be visible through return handling and counts; no unlimited offline claim is
made. Synchronous append may overtake RAM-staged events; sequence orders durable
insertion, while uptime records capture order.

One 4480-byte, explicitly little-endian blob contains the complete state:

- 64-byte header: magic `EVTJ`, version 1, capacity 16, count, 128-bit installation
  ID, next 64-bit sequence, CRC32; unused bytes zero on encode.
- Sixteen 276-byte slots: sequence, capture uptime, type, payload length, 256-byte
  zero-padded binary payload. Inactive slots are zero on encode.
- CRC32 covers **all** bytes with the checksum field treated as zero. Decode also
  checks schema version, exact blob size, count, nonzero types, payload lengths,
  strictly increasing nonzero sequences and `sequence < next_sequence`.

A fresh installation gets 128 random bits from `runtime_random_fill()`, backed
by the shared securely seeded CTR-DRBG, committed before exposing any event ID.
It never calls `esp_fill_random()` directly: early boot or pure-cellular operation
must not silently depend on inactive RF as an entropy source. Random-service
failure is propagated unchanged; even partial random output is not persisted and
the journal stays disabled. Loading an existing durable installation does not
regenerate its identity or require a new random draw. An ID is 32 lowercase installation hex digits,
`-`, and 16 lowercase sequence hex digits: 49 characters + NUL. The high-water
sequence remains persisted after the queue becomes empty, so successful IDs are
not reused on reboot or after ACK. Exhaustion refuses new appends, never wraps.
Across factory erasure installations are probabilistically unique, not a physical
anti-cloning guarantee. Randomness follows ESP-IDF's entropy requirements; the ID
is not a credential. Cloning NVS can clone IDs, so server dedup must include the
trusted device identity and manufacturing must not clone a populated namespace.

## Power failure and errors

The commit unit is **one NVS blob**, not separate head/tail/record keys. Each
mutation builds a complete candidate without changing live state, calls
`nvs_set_blob()` then `nvs_commit()`, and publishes the candidate in RAM only after
both succeed. This delegates interrupted single-key replacement recovery to
ESP-IDF NVS's documented power-loss behavior. There is no home-grown claim of
multi-key transaction atomicity. See Espressif's
[NVS robustness and internals](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/storage/nvs_flash.html#security-tampering-and-robustness).

- Crash during append: reboot sees the previous snapshot or the full new one;
  previously committed unACKed events remain. The event being written may be lost.
- Crash during exact ACK removal: reboot sees the old queue (safe duplicate
  upload) or the new queue (only the acknowledged head removed).
- Failure returned by open/set/commit: it is unknown whether the new blob reached
  flash. Latch the error and refuse further peek/append/flush/ACK in this boot.
  This avoids overwriting new flash with stale RAM or reusing a persisted sequence.
  A reboot reloads/validates the authoritative snapshot. Submit remains a bounded
  RAM-only operation; diagnostics expose the error and staging eventually fills.
- Corrupt/unreadable/unsupported blob: fail closed, do not silently create an
  empty queue, roll back to a stale backup, or erase it. Service intervention may
  be needed. CRC detects accidental corruption, not malicious alteration.
- Missing key: treated as a new installation. External erase/format cannot be
  distinguished from first use and is outside the retention guarantee.
- Reset before writer commits: staged records are lost. Only successful
  synchronous append has immediate durable semantics. Even then a successful
  control action and its event are not a cross-device atomic transaction; closing
  that gap requires a separate pre-actuation safety protocol, not a telemetry API.

NVS operations execute only on the low-priority writer or explicitly synchronous
non-control callers. All journal mutex acquisition is zero-wait. The control
producer does not acquire that mutex, including when the writer is inside flash.
This avoids application-level storage/network waits; flash driver/cache stalls,
interrupt latency and power-supply behavior still need measurement on hardware.

## Capacity and flash wear

The dedicated **32-KiB `event_log` partition** is isolated from the legacy
24-KiB default `nvs` and ERP history. Blob updates need space for the old/new
value, metadata and NVS GC reserve. Factory validation must still test repeated
updates/GC on a fully populated event partition; `NOT_ENOUGH_SPACE` is surfaced
and latched without erasing or stopping local control. Partition initialization
errors (including missing partition or `NO_FREE_PAGES`) also fail closed, never
trigger automatic erase and never switch to the default partition. ERP logging
and event telemetry can no longer exhaust each other's NVS free-entry budget.

This deliberately simple low-rate reliability design writes **4480 logical bytes
per append and per ACK**, even for an empty/short payload. A complete event cycle
therefore writes at least 8960 logical bytes before NVS overhead/GC. At one event
per second that is about 774 MB/day of logical write traffic: **not suitable for
continuous samples, polling, or AT byte logging**. Use it for boot, command outcome,
fault and meaningful link-transition events; rate-limit/debounce at producers.
NVS wear-leveling reduces localized erase wear but does not remove write
amplification. Flash endurance, actual erase counts and deployment event rate must
be measured before promising lifetime. Do not repeatedly call append for unchanged
status; peek/stats and rejected/stale ACKs do not write.

The implementation uses roughly 15 KiB static state/scratch, ~2.6 KiB staging heap,
mutex/task overhead and a 3072-byte writer stack (plus NVS's own cache). Scratch is
static and serialized to avoid placing multi-KiB snapshots on task stacks.

## Host fault tests and evidence

From the firmware directory:

```sh
sh tests/test_event_journal.sh
EVENT_TEST_CFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g' \
  sh tests/test_event_journal.sh
```

The script compiles the **actual `main/event_journal.c`** with strict C11 warnings
and API-boundary NVS/FreeRTOS doubles; it does not replace the implementation with
an ERP or scripting-language journal. Only the auto-writer scheduling loop is
excluded by `EVENT_JOURNAL_HOST_TEST`; calls drive the same `flush_one()` used by
the real writer. The script also compiles the production auto-writer branch
without this macro against declared task APIs.

Coverage includes:

- Every partition initialization/open asserts `event_log`. Any default-partition
  `nvs_open()` call aborts the test. Missing partition, full/unrecoverable partition
  and generic init failures make no open/write attempt, do not erase retained
  data, and disable event APIs without default-storage fallback.
- Secure-random service failure/unseeded/timeout errors propagate unchanged on
  first installation with zero snapshot writes, even if the service filled partial
  output; reloading an existing installation never draws a replacement ID.
- Durable reboot round-trip, IDs unchanged across reload and unique after ACKs,
  persistence of sequence when empty, new installation after explicit erase.
- RAM-only power-loss window, complete binary payload and all scalar limits.
- Full durable/staging queues; no overwrite, no flash write on rejection;
  retained staging when full; successful control submit while writer mutex busy.
- Open failure, set failure before/after new-state persistence, commit failure
  before/after persistence, separately for initial creation, sync append, async
  writer flush, and head ACK. Fail-closed operations make no subsequent writes.
- Every one of the 4480 snapshot bytes flipped and reloaded: every corruption
  rejected without erase/reinitialization. Also bad version/length/count/payload,
  invalid sequence with recomputed CRC, and sequence exhaustion.
- Null/invalid input, empty queue, stale/wrong/out-of-order/repeated ACK, and no
  deletion merely because peek/upload retried.

Both normal and ASan+UBSan runs pass on the available WSL C compiler. These are
application fault-boundary tests, **not** hardware power-cut certification or an
emulation of NVS internal page GC. Required board acceptance: repeat power cuts
during blob updates/GC with other NVS users active; verify retained acknowledged
and unacknowledged sets against a server log, NVS init/recovery behavior, watchdog
latency, writer stack high-water mark and actual flash wear. No physical ESP32
power-cut testing is claimed here.
