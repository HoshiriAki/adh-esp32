# Issue 17 §§4/6/7 — validated configuration authority

Baseline: `5875f8902419278040ea678d636b2a62e415ca81b40987992e4de0278d4418b6`.
This is a bounded cleanup; schema 2, field IDs, snapshot/NVS layout, protocol and
public APIs are unchanged. No commit/push was made by this task.

## Before / after / unique authority

| Removal | Before at baseline | After and remaining authority |
|---|---|---|
| Maintenance token loose character pass | [Config Store](../main/config_store.c) `valid()` checked `chars(data,64,"abcdef")`, then ran the stricter lowercase-hex loop. `chars` accepts all ASCII letters/digits and thus adds no constraint to the strict loop. | Retain exact size 65 including NUL and the dedicated 64-byte `0..9/a..f` loop. Generic string termination/embedded-NUL/control/maximum-size validation remains before it. Uppercase hex remains invalid. |
| Persisted identity revalidation | `identity_ready()` rechecked nonempty size and `_.-` character set already checked by `valid()`. Its only callers use `current`, under the store lock. | `identity_ready()` checks presence of device/model/hardware identity and present protocol==1. `config_store_init()` validates before setting ready (both snapshot and legacy migration); `commit_locked()` validates before replacing `current`. Those are the authority establishing the current-snapshot invariant. |
| Setup outer CAS/uncertainty/max checks | `config_store_setup_commit()` checked uncertain, matching revision and not-`UINT32_MAX`, then `commit_locked()` repeated them without releasing the same lock. | Outer condition retains setup lease and identity readiness. `setup_fill()` still performs bounded candidate copying; the unchanged `commit_locked()` checks uncertain/CAS/max, final `valid()`, persist, revision increment and uncertain latch under that same lock. Preflight is not removed. |
| Session persisted identity checks | [Session](../main/server_session.c) init called `identifier()` on three strings from Config Store; provision probe called it on identity fields already covered by the validated snapshot's identity-ready result. | Init still reads protocol, propagates non-NOT_FOUND errors, rejects protocol>1, retains missing-protocol default 1 and explicit protocol0 migration, and propagates all three required identity getter errors. Probe still requires snapshot success, identity_ready and protocol==1. Config Store `valid()` is authority for persisted string content. |
| Gateway persisted origin/site/key checks | [ERP Gateway](../main/erp_gateway.c) init repeated `valid_host_url`, `valid_site`, empty-key and visible-ASCII checks after successful getters. The old URL helper even contained trailing-slash mutation, unreachable for real validated snapshots. | Delete those validators/calls. Required getters and their capacity/error handling remain; configured stays false on failure; exact `Bearer ` construction remains. Config Store `dns_origin()` and `valid()` own strict origin/site/token validation; no normalization, fallback or repair is added. |

**Not removed:** Session `identifier()` itself: its remaining use validates a
server-supplied session ID in ACKs, an independent untrusted response boundary.
`probe_input()` remains unchanged for the public candidate-probe API. ACK
identity/boot/request/nonce/generation/session/lease matching, strict JSON codec,
transport diagnostics, UTC and Wi-Fi epoch guards remain unchanged. ERP command
UUID/site/mapping/expiry/coordinates/hold and result ACK/HTTP checks remain
unchanged, as does the operation-name boundary using `ascii_alphanumeric()`.

`commit_locked()` remains the sole common final durability/CAS/validity authority
for successful patch/setup transactions. Entry-specific maintenance auth/parser
checks and setup lease/readiness guards still exist independently. Uncertain
store state never becomes readable or committable until reboot. A failure does
not update the RAM snapshot, and reboot recovers only a complete old/new blob.

## Focused test evidence

[Config Store real-C tests](../tests/test_config_store.c) retain every previous
case and add `authority_tests()`:

- All lowercase hex digits accepted; uppercase, nonhex, short and overlength
  maintenance tokens rejected.
- Invalid identity/origin/site/token values rejected on **actual** legacy load,
  authenticated CFG2 commit, and CRC-correct schema2 snapshot load. No initializer
  mock is asked to represent an impossible validated value.
- Generic identity bounds/termination/embedded-NUL checks and illegal protocol
  covered by actual `valid()`/initialization.
- Valid loaded revision=`UINT32_MAX` can obtain a lease but cannot commit/wrap;
  output revision/current snapshot/NVS write count stay unchanged.
- Setup commit rejects an invalid candidate even without preflight. Existing
  tests retain stale CAS, absent lease, identity absence, uncertain write/commit/
  lost-ACK latch, reboot recovery, final validation and identity preservation.

[New integration harness](../tests/test_server_config_contract.c), run by the
[focused runner](../tests/test_server_config_contract.py), compiles real Config
Store, Session, Gateway and existing network/telemetry code. It reuses existing
NVS and radio/time mocks without using the historical short-key Config Store
mock. Every consumed config value actually crosses Config Store initialization
and its real getters/snapshot API. It proves:

- Normal and maximum identity/origin/site/token values, exact unmodified origin
  and Bearer credential construction, active Bootstrap/Ready, ERP command
  decoding and independent provisioning Bootstrap/Ready.
- Every required identity/ERP getter's missing-field rejection; protocol0 legacy
  init without identity and no provisioning; missing protocol in an otherwise
  valid schema2 snapshot defaults to active protocol1 but not provisioning-ready.
- Wrong device/boot/nonce/request and malformed session ID ACK rejection.
- ERP malformed UUID/site/mapping/hold/coordinates/UTC/JSON/HTTP rejection,
  command-null success, exact terminal result ACK binding and operation-path
  rejection. Between deliberately invalid responses the harness advances the
  real route/backoff clock, rather than mistaking route rejection for parser
  rejection.

Existing [session runner](../tests/test_provision_session.sh) was run unchanged,
including original active/cellular/legacy regression, 10,000 epoch cycles,
provision ACK/replay/epoch/diagnostic checks, separate-process boot identity,
HTTPS/DNS ASan+UBSan checks and worker activation/quiesce guards.
[ERP journal runner](../tests/test_erp_journal.py) and
[E100 runner](../tests/test_adh.sh) retain spent-claim/unknown/no-repeat-FC10,
final session guard, all 40 recorded E100 frames and ACK/identity rejection.

### Actual commands and results

Linux host execution: WSL `Ubuntu-24.04`, from the current worktree's
`firmware/esp32/esp32_002_local` directory; external IDF sources only for cJSON:

```sh
export IDF_PATH=/home/hoshi/esp/esp-idf-v5.5.6
python3 tests/test_config_store.py ToolTests.test_real_c_store
CONFIG_STORE_SANITIZERS=1 python3 tests/test_config_store.py ToolTests.test_real_c_store
python3 tests/test_server_config_contract.py
CFLAGS="-g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie" python3 tests/test_server_config_contract.py
sh tests/test_provision_session.sh
CFLAGS="-g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie" sh tests/test_provision_session.sh
python3 tests/test_erp_journal.py
sh tests/test_adh.sh
```

Results: each command PASS / exit 0; ASan+UBSan runs emitted no sanitizer
findings. Compiler uses `-std=c11 -Wall -Wextra -Werror`; the original ERP/E100
runners additionally use `-pedantic`. `git diff --check` PASS.

During harness development an indentation `-Werror` and a test assumption that
ignored real route backoff were corrected; the final commands above were rerun.
No production workaround or validator was added for either harness issue.

NOT_RUN in this delegated task: full host matrix, five IDF profile builds,
SDK tests, hardware, serial, flash, deployment, Actions. These were intentionally
outside the requested focused scope; no full qualification claim is made here.
