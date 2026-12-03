# Real ADH runtime guard host tests

Run from the firmware directory:

```sh
sh tests/test_adh_runtime.sh
ADH_RUNTIME_CFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g' \
  sh tests/test_adh_runtime.sh
```

The script compiles **real `main/adh_local.c` and `main/modbus_rtu.c`** as separate
translation units, with strict C11 warnings. No production source is modified and
no copy of the ADH open/identity state machine is used. API boundary doubles cover
FreeRTOS, ESP timer/log, HX118 transport, LED, event submission and Wi-Fi. The bus
and status critical-section locks are real pthread mutexes. All production bus
acquisitions are asserted to use a zero timeout. Synthetic time makes the exact
400-ms pulse-plus-cooldown boundary deterministic, without sleeping.

Wi-Fi always has no IP/session, and its APIs count calls. A local operation must
still succeed; the final assertion requires **zero Wi-Fi calls**. A supplied
ERP-style lease/session callback is checked after a fresh identity read, again
under the USB transport's session-lock boundary immediately before submit.
Authorization is not rechecked after RX: a later lease/network change cannot
invalidate evidence of a valid FC10 ACK. The HX boundary stub implements the new
`hx118_exchange_at_generation_guarded(..., required_generation, may_send, context)`
contract; the old generation API wraps it with a NULL guard. `I` means identity,
`G` a guard call, `L` USB-session lock acquired and `W` physical submission. The
assertions fail if this ordering or guard forwarding changes:

- Allowed callback: trace `I G L G W`, exactly one physical write and two guards.
- Denied/expired first callback: trace `I G`, no transport write attempt.
- Precheck valid, authorization expires after taking USB lock: trace `I G L G`,
  final callback refuses, zero physical writes and no false cooldown.
- Authorization expires after submission: trace `I G L G W`; an intact valid ACK
  still returns ACCEPTED, exactly one physical write and no automatic retry.
  With the same expiry but a lost ACK, result is UNKNOWN, still one write and no
  retry. No third authorization callback is allowed after physical submission.
- Local/null callback: trace `I L W`, no network precondition.
- Invalid identity: callback is not invoked and no FC10 attempted.

Additional cases:

1. Startup mutex/task allocation failure, cleanup/retry and duplicate start.
2. Previously cached good identity never authorizes another operation: each new
   call rereads identity, then independently rejects wrong FW/model/capabilities,
   malformed CRC/length, or identity timeout. A later fresh good reply recovers.
3. Lost ACK after possible transmit, bad ACK CRC/fields/length and an ambiguous
   controller exception all return UNKNOWN with exactly one FC10 attempt, never
   an internal resend. Immediate calls and calls at 399999 microseconds are BUSY;
   after 400000 microseconds the cooldown clears. Known exceptions 1/2/3/6 reject.
4. Transport failure known not sent returns NOT_SENT rather than UNKNOWN.
5. USB offline before operation performs no exchange; disconnect/reconnect after
   identity or inside the final guard rejects physical transmission by requiring
   the originally captured USB generation. Status invalidates cached identity
   after generation changes while retaining an existing cooldown.
6. A pthread blocks inside the identity exchange, then inside the FC10 exchange.
   While it owns the bus, simultaneous local and guarded/ERP-style open attempts
   return BUSY without reaching transport or callback; maintenance acquire fails.
7. Maintenance ownership blocks a separate pthread's local call and a guarded
   call with no identity/read/write exchange. Release invalidates identity; the
   next operation must freshly qualify the controller.
8. Event queue saturation/failure does not prevent an otherwise authorized local
   operation. Accepted event JSON explicitly reports no mechanical confirmation.
9. Invalid row/column and disconnected USB never reach identity or actuation.
10. Shared RAM operation telemetry starts unavailable and is updated by both local
    `adh_open_e100()` and guarded `adh_open_e100_if()` calls. Row, column, result
    and capture uptime reflect the last completed attempt, including startup
    refusal, invalid coordinates, offline USB, owned bus, cooldown, failed
    identity, denied guard and controller rejection. Every attempt emits exactly
    one operation event, even when event enqueue fails. UNKNOWN accumulates
    across local and guarded callers, and other outcomes do not reset it.
11. Reading operation telemetry repeatedly performs no identity, guard, transport
    or event action and leaves the control trace unchanged.

The script additionally builds an **actual-source white-box saturation binary**:
only this extra test includes `main/adh_local.c` directly in the test translation
unit, seeds private `s_operation.unknown_count` to `UINT32_MAX - 1`, then executes
real local and guarded UNKNOWN operations. It verifies `MAX-1 -> MAX -> MAX` and
that a later ACCEPTED result does not reset the count. This avoids four billion
operations without adding a test hook or changing production code. The primary
binary continues to compile production ADH code as a separate translation unit.

Normal and ASan+UBSan runs pass with the available WSL host C compiler. An alarm
aborts hung synchronization tests rather than waiting indefinitely.

## Boundaries of this evidence

- The actual HX118 transport is stubbed at its public guarded-generation API.
  Its fixture owns a real pthread USB mutex and injects expiry immediately after
  acquisition; these tests verify runtime callback forwarding, final guard denial,
  and that in-flight lease expiry preserves valid-ACK evidence while a lost ACK
  remains UNKNOWN. They do not compile/certify the USB
  driver's internal lock placement, generation enforcement or electrical IO.
  Source review of the production transport must independently confirm that the
  final guard is under its session lock immediately next to the single USB TX.
- The background identity task is compiled and its creation checked, but not
  scheduled by this host test. Concurrent operation and maintenance callers are
  real pthreads; this is not a full FreeRTOS scheduler emulation.
- The ERP guard is a callback-contract fixture, not a replacement claim for real
  `erp_worker` / `server_session` integration tests. In particular the runtime
  does not remember remote command IDs. UNKNOWN is not automatically resent by
  this runtime, but preventing a later separate retry of the same remote command
  still belongs to the persistent ERP operation journal/session layer.
- No hardware, ESP-IDF target build, mechanical open confirmation or board-level
  power-cut behavior is claimed by these host tests.
