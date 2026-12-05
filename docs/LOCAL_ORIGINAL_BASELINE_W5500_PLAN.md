# ADH ESP32 — Local Original-Baseline W5500 Successor

## 1. Purpose and isolation

This pull request is a separate development line for the owner's locally maintained ADH ESP32 firmware and the owner's own test hardware. It is **not** a continuation of PR #22 and must not inherit PR #22's implementation by merge, cherry-pick, or branch ancestry.

The intended outcome is a new, reproducible firmware built from the original firmware baseline that was working on the owner's computer before the field visit, with W5500 Ethernet added while preserving the original product behavior and design.

This PR is a Draft engineering workspace. It is not authorized for merge, deployment, release, or automatic promotion into a shared branch. Do not merge this PR into its base branch or any shared/mainline branch.

### Remote branch arrangement

| Item | Value |
|---|---|
| Repository | `HoshiriAki/adh-esp32` |
| PR head branch | `local/original-baseline-w5500` |
| PR base branch | `feature/esp32-softap-provisioning-15` |
| Remote starting commit | `92c77a61d727b55283a004f281535c33978f2deb538eedb9921a20ae392c462a` |
| Base PR | #16 |
| PR #22 | Reference material only; not an ancestor or implementation source |

The remote starting commit is the latest known pre-W5500 branch snapshot (PR #16 head). It is a **provisional remote anchor**, not proof that it is byte-for-byte identical to the owner's local checkout. Before changing firmware source, Codex must obtain and record the actual local baseline identity from the owner's machine.

If the local checkout differs from this remote anchor, do not silently replace the owner's baseline with PR #16, do not reset the local checkout, and do not merge unrelated changes. Compare the histories and working tree, then preserve the exact local source state as the authoritative starting point for this work. If GitHub history must be adjusted to represent that baseline, explain the required safe operation before doing it. Never force-push or rewrite existing shared history.

## 2. Source-of-truth hierarchy

Use the following authority order:

1. **Owner's actual local firmware baseline** — authoritative implementation baseline, after its exact commit/tree and working-tree state have been recorded.
2. **Original product requirements and decisions** — authoritative for intended behavior and product boundaries.
3. **Field measurements and real-device observations** — authoritative evidence about actual hardware behavior, wiring, module responses, and reproducible failures.
4. **PR #22 and the other Codex-generated changes** — research and test reference only. They are not authoritative design decisions and are not to be copied wholesale.

The purpose of studying PR #22 is to learn from the race conditions, failure cases, test schedules, and hardware integration problems it exposed. Reuse a mechanism only after proving that the same problem exists in this baseline and that the mechanism fits the original architecture.

Do not assume that a defect found in PR #22 also exists in the original firmware. Do not add synchronization layers, state machines, defensive branches, configuration gates, or abstractions merely to reproduce PR #22.

## 3. Baseline preservation gate — no firmware edits before this gate

Before modifying source code, record from the owner's machine:

- current branch;
- `git rev-parse HEAD`;
- `git rev-parse HEAD^{tree}`;
- `git status --short`;
- `git log -1 --format="%H%n%T%n%ci%n%s"`;
- relevant build target, ESP-IDF version, compiler/toolchain version;
- active `sdkconfig`, `sdkconfig.defaults`, partition table, and build profile;
- whether the working tree contains uncommitted or untracked files.

Preserve all uncommitted and untracked work. Do not run `git reset`, `git clean`, destructive checkout, or overwrite generated/user configuration. If the working tree is dirty, create a reversible snapshot/patch or a dedicated local preservation branch before any edits.

Then perform a clean baseline build using the existing local instructions and configuration. Record exact commands, build output, produced artifacts, and SHA-256 checksums. The purpose is to prove that the original baseline can be rebuilt before W5500 work begins.

If the exact original source, configuration, or build environment cannot be identified, stop source modifications and report the missing evidence. Do not guess that PR #16 is the owner's local baseline.

## 4. Integration objective

Add W5500 Ethernet support to the original firmware with the owner's specified network priority:

**Ethernet > Wi-Fi > Cellular (ML307R).**

The change should be a minimal extension of the existing implementation, not a replacement of the networking architecture.

Preserve the existing:
- Wi-Fi provisioning and reconnect behavior;
- ML307R UART/AT, SIM, registration, PDP and cellular data behavior;
- server authentication and key-based handshake design;
- session and ERP business protocol;
- event persistence and delivery semantics;
- OTA design, update credentials lifecycle, recovery and rollback behavior;
- existing UI and device-management flow, except where a strictly necessary Ethernet status/control addition is approved by the existing design.

W5500 should provide a new Ethernet transport path and participate in the existing network selection/session lifecycle. It must not force unrelated rewrites of Wi-Fi, Cellular, ERP, authentication, or OTA.

## 5. Hardware and driver requirements

1. Use the latest owner-confirmed W5500 wiring table and the associated board/module documentation as the pin assignment authority.
2. Do not infer, guess, or silently substitute GPIO numbers, SPI host, clock, chip-select, interrupt, reset, power, or PHY-related settings.
3. If any required wiring detail is missing or contradictory, stop that part and identify the exact unresolved pin/signal.
4. Keep hardware-specific settings in the appropriate board/device profile rather than imposing unverified values on every build.
5. Validate power and logic-level assumptions against the actual board documentation; do not infer 3.3 V/5 V tolerance from connector appearance.
6. Keep the W5500 driver lifecycle, SPI ownership, interrupt handling, DHCP and link state aligned with the existing ESP-IDF version used by the baseline.
7. A driver compile success is not evidence of physical link, DHCP, DNS, TLS, or application connectivity.

## 6. Configuration and startup invariants

Configuration defaults are a major acceptance area. The new firmware must not inherit accidental disabled-by-default behavior introduced during the other implementation's experimentation.

### 6.1 Cellular

- Preserve the original intended Cellular startup behavior.
- Do not require the owner to manually edit NVS after every fresh flash or first boot merely to make the already-designed Cellular capability start.
- An empty NVS / factory-reset device must follow the documented production-test defaults.
- Distinguish factory defaults, persisted owner settings, and transient runtime availability.
- A temporary lack of Wi-Fi must not suppress Cellular initialization or prevent a valid Cellular-only operating mode.
- Do not treat SIM registration, PDP activation, IP acquisition, server reachability, and ERP session readiness as the same state.

### 6.2 Ethernet

- Enable Ethernet in the local-device build/profile only when its physical wiring and configuration have been confirmed.
- Do not make an unverified GPIO or hardware assumption a global default.
- The local test profile must not silently ship with Ethernet disabled after the owner has explicitly selected the confirmed W5500 hardware profile.
- A missing cable must not prevent Wi-Fi or Cellular fallback.

### 6.3 Wi-Fi and provisioning

- Preserve the original provisioning flow and user-controlled hotspot lifecycle.
- Server validation or authentication must not unexpectedly turn off the Wi-Fi hotspot.
- Reconnecting to the hotspot must not restart the entire provisioning process or erase its progress.
- A network transition must not reset unrelated business workflow state.

### 6.4 Identity, authentication and OTA

- Do not pre-write a server identity as a new prerequisite if the original design uses key-based handshake and encrypted communication to establish trust.
- Do not require OTA secrets to be manually injected during firmware flashing if the original OTA design does not require that.
- Do not introduce a new device-claim/lease enrollment model or additional handshake round solely because another implementation did so.
- Preserve the existing OTA authorization, image verification, slot selection, boot confirmation, recovery and rollback model.

## 7. Field evidence to reuse

The field work is valuable evidence, but each item must be mapped to the original implementation before a change is made.

Review the relevant ADH repository records, especially Issue #13 and Issue #20, and the PR #14 / #22 records. Extract and classify:

- ML307R AT synchronization and UART RX behavior;
- SIM registration, PDP activation, assigned IP and real data connectivity;
- Ethernet link, DHCP and network handover observations;
- Ethernet/Cellular/Wi-Fi race schedules and reproducible event orderings;
- ML307R CCLK UTC parsing and SNTP observations;
- ADH identity-query task stack usage and any demonstrated stack overflow;
- ERP session establishment and actual remote operation;
- W5500 wiring and board-specific electrical constraints;
- partition, factory/recovery image and OTA slot constraints.

For each candidate fix, record:
- the exact field observation or failure;
- whether it reproduces on the owner's original baseline;
- the minimal change required;
- a regression test that fails before and passes after the change;
- whether the result is Host-only, SDK-tested, or physically verified.

Do not copy a PR #22 fix simply because its author marked it PASS. Do not discard a valid field discovery merely because it originated from the other Codex.

## 8. Network behavior and race validation

Test the required priority and fallback behavior against the original architecture:

1. Ethernet available: use Ethernet.
2. Ethernet unavailable, Wi-Fi available: use Wi-Fi.
3. Ethernet and Wi-Fi unavailable, Cellular available: use Cellular.
4. Ethernet becomes available while Wi-Fi or Cellular is active: promote to Ethernet without restarting unrelated business flows.
5. Ethernet is disconnected: fall back to the next actually available transport.
6. Wi-Fi disconnect/reconnect and Cellular PDP loss/recovery: preserve the existing intended recovery semantics.
7. Repeated link flaps and overlapping events: no stale route, stale session, duplicate command execution, or lost durable event.
8. A failed candidate handshake or transport change must not acquire server authorization.
9. A late event from an old transport must not invalidate a newer, independently established session.
10. Empty-NVS first boot, factory reset, and upgrade from the prior local baseline must all use the intended defaults and preserve owner settings according to the original contract.

Use deterministic barriers/hooks for race tests where possible. Avoid sleep-based tests and random repetition as the only evidence. Use the PR #22 race cases as a test-design catalogue, not as proof that its implementation should be copied.

## 9. Build, flash, recovery and artifact requirements

Produce a reproducible local-device firmware profile with:
- exact board and W5500 hardware profile;
- exact ESP-IDF and toolchain versions;
- exact `sdkconfig` inputs and build command;
- partition table and artifact-to-partition mapping;
- application image and required bootloader/partition artifacts;
- independent Recovery image where required by the existing design;
- SHA-256 for every delivered binary;
- explicit, safe flash and recovery commands;
- OTA upgrade, interrupted update, boot confirmation and rollback evidence.

Respect the existing Factory Slot and OTA slot boundaries. Do not use a generic/default `idf.py flash` command if it writes an image to the wrong slot or violates the existing recovery layout. Do not flash a physical device, change eFuse, deploy, or perform destructive hardware operations without the owner's explicit instruction.

## 10. Review and implementation workflow

Use focused, incremental review. Parallel read-only review is allowed, but multiple agents must not concurrently edit the same working tree.

Suggested review slices:

- S1 — Baseline, configuration defaults and startup lifecycle.
- S2 — W5500 hardware, SPI driver, link and DHCP lifecycle.
- S3 — Network selection, priority, failover and race behavior.
- S4 — Server Session, ERP, identity, OTA and business-flow preservation.
- S5 — Tests, build reproducibility, partitioning and qualification evidence.

After the slices, perform a cross-boundary review of the complete final commit. A PASS in one slice does not imply another slice or the whole firmware passes.

For each confirmed issue:
1. establish a reproducible failing case;
2. make the smallest correct change;
3. add a regression test;
4. run focused tests;
5. run the original baseline regression suite;
6. run available sanitizer and ESP-IDF build matrices;
7. review the changed slice and all affected cross-slice boundaries again.

Do not weaken or delete existing tests to obtain a green result. Keep confirmed defects separate from unverified risks and environment limitations.

## 11. Scope and merge restrictions

- This PR is for the owner's local-device firmware development line.
- Keep it OPEN / Draft.
- Do not merge it into `feature/esp32-softap-provisioning-15`, PR #16, `main`, or any shared branch.
- Do not merge PR #22 or cherry-pick its implementation.
- Do not alter PR #12, #14, #16 or #22.
- Do not deploy, release, flash hardware, or change eFuse without explicit authorization.
- Do not publish private credentials, keys, Wi-Fi passwords, device identifiers, local paths containing personal data, or unredacted field logs.
- The fact that this is a local-device target does not make secrets safe to commit to this public repository.

## 12. Completion criteria

The work is complete only when all of the following are evidenced:

1. The actual local original baseline and its configuration are identified and preserved.
2. The baseline can be rebuilt reproducibly before and after the W5500 integration.
3. Original Wi-Fi, Cellular, provisioning, authentication, ERP, persistence and OTA behavior is preserved.
4. W5500 works with the owner-confirmed hardware profile.
5. Ethernet > Wi-Fi > Cellular priority and all required fallback paths work.
6. First boot / empty NVS / factory reset defaults behave as specified without undocumented manual configuration.
7. No unresolved confirmed race, stale session, authorization or rollback defect remains in the reviewed scope.
8. Required Host, sanitizer, SDK, build and physical test results are separately reported.
9. Final source Commit, Tree, Parent, configuration identity, artifact hashes and flash/recovery instructions are recorded.
10. All unexecuted physical qualification items remain explicitly NOT_RUN; they are not promoted to PASS based on simulation or compilation.

Final status must distinguish:
- code review;
- Host test qualification;
- ESP-IDF build qualification;
- physical W5500 qualification;
- complete local-device production-test readiness.

**Do not claim a complete production-test firmware merely because the code compiles or Host tests pass.**
