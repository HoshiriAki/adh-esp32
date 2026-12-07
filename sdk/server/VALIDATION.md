# SDK development host validation (pre-commit)

## R1 WSS v2

Copy the SDK sources/tests and manifests to a **new** run directory outside
this checkout. Run the pinned install and full Node suite there. The R1 TLS
fixture generates ephemeral localhost certs and tests TLS trust/hostname,
plaintext rejection, `adh.v2`, masked and fragmented frames, READY gating,
bidirectional messages and backpressure. The same TLS fixture checks a current
READY `OTA_AVAILABLE` announcement and exact HTTPS artifact download with the
shared explicit principal catalog; denied Bearers, alternate paths and HTTP
manifest polling are also tested. Catalog unit tests cover immutable local
snapshots, binding mismatches and independent length/SHA-256 failure handling.
Controlled transactions test ACK ordering, failing commits, session fencing,
expired commands, cancellation, push retry, and replay/deduplication. The restart test recreates the SDK over
one retained test store; it is not proof of actual machine/DB durability.

To test actual C parity after `pnpm build`, set `MAIN` to the ESP32 `main/`
sources, `CJSON_DIR` to `components/json/cJSON` of the pinned ESP-IDF v5.5.6
checkout, and `RUN` to a fresh run directory. From the isolated SDK directory:

```sh
gcc -std=c11 -Wall -Wextra -Werror -I "$MAIN" -I "$CJSON_DIR" \
  test/r1-wire-cross.c "$MAIN/r1_wire.c" "$CJSON_DIR/cJSON.c" -lm \
  -o "$RUN/r1-wire-oracle"
node test/r1-wire-cross.mjs "$RUN/r1-wire-oracle"
```

The bridge exercises the actual device decoder and command validator against
an SDK-issued WSS payload, feeds its C-encoded durable receipt back through the
SDK transaction, and compares the HMAC transcript bytes. It also verifies six
negative fixtures. Capture command output, exit codes, compiler versions, input
hashes and binary hashes in a new evidence run. No real device, deployed server,
full network transport, or production storage adapter is covered by this check.

For the unsigned OTA contract, set `SDK_OTA_DIST` to that isolated SDK's `dist/`
path, `CJSON_DIR` as above, and `MBEDTLS_SOURCE` to an existing mbedTLS 2.28 source
tree. Run `python3 firmware/esp32/esp32_002_local/tests/test_sdk_ota_contract.py`
from the repository root. It generates key-free unsigned fixtures with the SDK,
feeds them into the actual firmware parser and compares the 392-byte encoder
output; it also exercises independent C SHA-256 and malformed JSON rejection.

## Historical v1 validation (not the R1 contract)

This is the initial development check, not the final delivery commit evidence.
The integration lead's final clean-commit records additionally cover subsequent
wire-boundary tests, actual C/Node verification and all five firmware builds.
See [Issue #13 integration](../../firmware/esp32/esp32_002_local/docs/ISSUE13_STABILIZATION.md).

2026-12-03; Windows host; bundled Node v24.21.0 (satisfies Node >=22),
TypeScript 5.9.3, @types/node 22.20.7. Runtime packages: none.

Baseline HEAD: `f622fac76268256301f70066c46013c3186c5205f37276fe74433f207debbf36`.
Baseline Git tree: `03f7266125b8481c81ee53cd903852700a2da4f48e6ba73f5c8d4c7014b71cb3`.
Validation is of **working-tree changes**, not a new commit; no commit/push,
deployment or Actions was performed. Other firmware work may run concurrently.

With `NODE_EXE` pointing to the explicitly selected Node executable and
`PNPM_CLI` to the explicitly selected bundled pnpm JavaScript entry, from this
directory the exact standalone invocations are:

```powershell
& $env:NODE_EXE $env:PNPM_CLI install --frozen-lockfile --ignore-scripts
& $env:NODE_EXE node_modules/typescript/bin/tsc -p tsconfig.json --noEmit
& $env:NODE_EXE node_modules/typescript/bin/tsc -p tsconfig.json
& $env:NODE_EXE --test 'dist/test/*.test.js'
```

The initial install used `install --ignore-scripts` to create the checked-in
lockfile (exit 0); subsequent reproducibility uses `--frozen-lockfile`.
All four validation commands above returned **exit 0**. Test result: **18 passed,
0 failed, 0 skipped** (unit + temporary localhost HTTPS fixture + OTA canonical
and real RSA signing tests). Typecheck/build include the minimal HTTPS example.
That historical run generated disposable TLS and OTA release keys; those OTA signing fixtures are not part of the R1 SDK. TLS fixture keys remain in temporary test directories only.

Captured local log: `sdk-validation.log` (ignored build/test artifact).
SHA-256:
`6b4fd4cab0053766e8337653f8cd20f401046d1f0a1973a588db66da618052d5`.
The log records Node version, baseline HEAD/tree, each exit code and test names.
The integration lead separately owns actual C/Node canonical/signature
cross-language verification and firmware matrix evidence; these 18 host tests
alone must not be represented as C verification or hardware acceptance.

Coverage includes strict JSON/UTF-8/duplicate/NUL/depth rejection, exact two-phase
session echoes/replay/lease, full telemetry/PDP DTOs, durable commit deferral,
commit rollback in HELLO/REPORT/event/command issuance/claim/receipt, concurrent
event/command uniqueness, cross-session event retries, immutable commands and
17-second TTL boundary, unknown manual-review/no replay, explicit legacy gate,
snake_case OTA, HTTPS certificate rejection, same Bearer for image GET, no
redirect, and image length/hash checks against the published manifest.

No production database adapter is claimed. The store acceptance requirements
must be rerun against the business server's real durable DB. No host simulation
proves PDP hardware qualification, modem TLS, physical lock state, network switch
reliability, OTA partition migration or rollback behavior on the actual device.
