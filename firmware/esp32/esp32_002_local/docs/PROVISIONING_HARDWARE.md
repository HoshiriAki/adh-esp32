# YN038 provisioning button and indicator

## Evidence and limits

This mapping is specific to the **YN038 ESP32-S3Dev** schematic, not a generic
ESP32-S3 GPIO guess. The following is the supplied read-only hardware review
record; no serial port or device was opened during this implementation.

- [YN038 schematic](../../../../hardware/yn038-esp32s3dev/01-YN038-esp32S3Dev-原理图.pdf),
  only page (p1), Rev1.0, dated **2025/2/25**: SW2 **BOOT** connects GND to GPIO0;
  that net connects module pin 27 and header pin 31. C9 is 100 nF to GND.
  The schematic shows no independent external GPIO0 pull-up. GPIO0 also joins
  Q2 in the automatic-download circuit, influenced by CH340 DTR/RTS.
- The **RESET** button is on **CHIP_PU**, not an application GPIO input. It is
  not the provisioning button.
- [ESP32-S3-WROOM-1/-1U datasheet](../../../../hardware/yn038-esp32s3dev/esp32-s3-wroom-1_wroom-1u_datasheet_cn.pdf),
  v1.4 p13: GPIO0 has a reset weak pull-up. p14: strapping hold time is 3 ms;
  GPIO0 low with GPIO46 low selects download boot.

**Hardware effects: NOT_RUN.** These documents support an explicit YN038
software target, not a claim of measured pull-up strength, RC timing, button
bounce, visible LED timing/colour, or successful real-board operation.
Pressing BOOT during reset may enter ROM download mode before this application
can run. Application filtering cannot prevent that. Host-side DTR/RTS can also
influence this input; avoid serial-terminal auto-reset toggles when validating
physical provisioning. Firmware cannot distinguish a genuine SW2 press from an
electrically identical sustained GPIO0 low caused by that circuit.

## Build and integration contract

Kconfig and the component build now integrate this module with the single
provisioning owner. The explicit board option defaults **off** until the actual
unit's revision/wiring is confirmed; valid first-use AP admission does not depend
on enabling a button. No physical board confirmation is implied by compilation.

- `CONFIG_CAB_SETUP_BUTTON_YN038=1` explicitly selects the documented board
  mapping. It requires `CONFIG_IDF_TARGET_ESP32S3=1`, with a compile-time error
  otherwise. This release deliberately does not enable an unconfirmed board.
- An absent/zero button option returns `ESP_ERR_NOT_SUPPORTED` and neither
  references nor configures GPIO drivers. There is no guessed fallback GPIO.
- [Button API](../main/provision_button.h): call `provision_button_start()` only
  from normal application startup, after ROM boot/strap sampling, once.
  It sets **GPIO0 INPUT, pull-up enabled, pull-down disabled, interrupt disabled**.
  It does not drive GPIO0, change reset straps, use an ISR, or modify CHIP_PU.
- The callback runs in the sampler task. It must make a bounded, nonblocking
  controller notification only. This module never opens an AP, tests a server,
  writes configuration, or claims provisioning success.
- The sampler polls every 10 ms (minimum one RTOS tick). For the documented
  latency budget use an RTOS tick of at most 10 ms. Actual sampling may be later
  under scheduler load; no timer/ISR bypasses the application controller.

## Button safety semantics

The portable FSM in [the real implementation](../main/provision_button.c) uses
explicit `uint64_t` millisecond timestamps; the ESP adapter obtains these from
`esp_timer_get_time()` rather than wrapping RTOS ticks.

1. Start disarmed regardless of the initial input. The raw released/high input
   must remain uninterrupted for **100 ms** before arming.
2. Accept either changed input after **30 ms** stable debounce. Press chatter
   restarts this debounce interval. The **5,000 ms** hold starts when the low
   input is accepted, not at the first unfiltered edge.
3. Trigger once only while the accepted input is still low and the raw input
   is low. A raw release at the exact threshold does not trigger on that edge.
4. A held/stuck-low button cannot repeat. A debounced release cancels the old
   hold. Require another uninterrupted **100 ms** release before rearming
   (also deliberately stricter than debounce for subsequent presses).
5. Boot-held/stuck-low never triggers until it has first been stably released
   and then pressed again. Backwards timestamps, including integer rollover,
   disarm and require a fresh stable release. Ordered subtraction prevents an
   unsigned-underflow false long press. Duplicate timestamps do not accumulate
   extra duration.

## Indicator ownership and timing

[LED implementation](../main/led_status.c) retains the **only RMT channel and
worker**, GPIO48, existing 10 MHz WS2812 timing, GRB order, and normal event queue
capacity of 16. Ordinary patterns and their event ordering are unchanged outside
a provisioning override. No animation framework or second pixel writer is added.

`led_status_set_provisioning_state()` is a latest-value atomic mailbox with a
transition generation. It is task-context only, does not block, and may be used
before `led_status_start()`. Repeating the same state is idempotent, not a restart.

| State | Pattern |
| --- | --- |
| `LED_PROVISION_OFF` | End override, discard stale backlog, resume ordinary events |
| `LED_PROVISION_WAIT` | Amber, 800 ms on / 800 ms off |
| `LED_PROVISION_TEST` | Amber, 150 ms on / 150 ms off |
| `LED_PROVISION_SUCCESS` | Green for 2 s, then dark while retaining override |
| `LED_PROVISION_FAIL` | Red three times, each 200 ms on / 300 ms off, then dark while retaining override |

The controller must explicitly choose the next state or OFF after either
terminal pattern. **GOT_IP is not server-ready** and never selects green itself.
During an override **all ordinary events**, including Wi-Fi IP, HTTP and Modbus,
are ignored. Entry, state changes, and exit discard queued ordinary events;
epoch tags reject any producer racing those transitions, including a fast
OFF→WAIT→OFF between worker polls. A fresh event after normal operation resumes
uses the original semantics. Dropping an indication never drops the source
operation or its logs.

Long ordinary pulses are checked for mailbox changes at most every 10 ms rather
than blocking for their whole animation. Each of the two RMT waits is capped at
10 ms. With a tick ≤10 ms and a schedulable worker, a transition is consumed and
the replacement colour is submitted within **100 ms**, including interruption of
the former ~1.4 s Wi-Fi sequence. RMT errors remain logged; physical LED effect
cannot be guaranteed if the peripheral is failing or the task is starved. This
is a bounded software path, not a real-board timing measurement.

## Reproducible host evidence

Run from the firmware project directory:

```sh
python3 tests/test_provision_button.py
```

This builds the actual C FSM, actual GPIO startup adapter and actual LED worker
against temporary host SDK stubs using `-std=c11 -Wall -Wextra -Werror`. The
LED harness decodes generated GRB symbols and simulates the full budget of both
10 ms RMT waits. It does not substitute a Python version of the FSM.

Covered: startup high/held/stuck-low, 99/100 ms arming, 29/30 ms debounce,
4,999/5,000 ms hold, duplicate timestamps, press/release bounce, early and
threshold release, exactly-once/rearm, rollback and `UINT64_MAX` rollover,
fixed GPIO/pull flags, disabled/no-driver linkage, wrong-target compile rejection,
startup resource errors, controller notification, sole LED channel/worker,
latest-wins/idempotent state, ≤100 ms ordinary-pulse preemption, suppression and
stale-epoch/backlog removal, normal HTTP indication recovery, exact pattern
boundaries and GRB encoding.

Host result: **PASS**, both the default build and the same suite with
`CFLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g"` under WSL GCC.
No sanitizer errors were reported. Schematic correctness on a populated board, real button
waveform/RC behaviour, reset/bootstrap interactions and visible LED patterns:
**NOT_RUN**. No merge, deployment, flashing, serial connection or hardware test
is part of this work.
