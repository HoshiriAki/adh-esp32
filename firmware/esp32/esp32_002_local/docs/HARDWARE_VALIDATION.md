# Hardware validation — release gate

This document is a test procedure, **not HARDWARE_PASS evidence**. No device was flashed, wired or operated during this refactor. Historical baseline observations remain historical and do not validate the changed firmware.

## Wiring and facts

Board: YN038, ESP32-S3-WROOM-1. The module suffix, installed flash capacity and PSRAM capacity require the actual module marking and read-only `esptool flash-id` output. Existing 16 MB build settings are not measurement evidence; do not infer N16R8.

The vendor YN038 schematic (revision 1.0, single page) was visually inspected: GPIO11/12 run from the module to B2 header positions 17/18 without another on-board peripheral; GPIO19/20 connect USB2; GPIO48 drives the RGB LED. This verifies the proposed board-level allocation, not the user's installed harness. Confirm continuity and absence of external loads before enabling UART2.

| Signal | Proposed connection | Required evidence |
|---|---|---|
| USB D-/D+ | GPIO19/GPIO20 to dedicated HX118 host connector | Scope/continuity; no concurrent USB2 device cable |
| HX118 VBUS | Independent regulated, current-limited 5 V | Voltage under load, overcurrent protection, no backfeed |
| ML307R TX | ESP GPIO11 RX | Continuity; 3.3 V UART level; actual baud |
| ML307R RX | ESP GPIO12 TX | Continuity; no GPIO conflict |
| ML307R power | Independent 5 V/2 A suggested supply, common ground | Burst voltage/current and brownout capture |
| ML307R EN/PWRKEY | Not controlled by this firmware | No verified ESP connection; manual power recovery may be required |
| LED | GPIO48 | Observe existing event sequence |

UART allocation is fixed: **UART2 (`UART_NUM_2`), GPIO11 RX / GPIO12 TX, 115200 8N1 default**, with existing supported baud range 9600–921600. UART0 remains debug/flashing; UART1 is reserved for future ADH ISP, not cellular. Configuration cannot change this RX/TX pair. `tests/test_ml307_resources.py` checks source/header/document agreement; it is not continuity or electrical evidence.

Never connect 5 V to an ESP GPIO. Do not assume the module's USB DM/DP is a second ESP host port. Do not use the ADH runtime RS-485 interface as an invented ISP interface.

## Execution record template

For each case capture firmware commit/tree, image SHA-256, toolchain, board marking, configuration schema/revision (no secrets), input, expected output, actual output, timestamps and result: PASS / FAIL / BLOCKED / UNVERIFIED / NOT_RUN. Store private UART logs and packet captures outside the public repository; publish only reviewed hashes and redacted evidence. A controller ACK never proves a mechanical door opened.

## Acceptance sequence

1. Read-only flash identification, partition backup and configuration backup. Check OTA layout minimum capacity and actual application size. Do not change eFuses. Follow the OTA migration procedure before any changed partition table is installed.
2. Start without locks attached. Observe one ASCII startup banner, `about`, no automatic FC10. Reconnect Wi-Fi and USB and confirm the banner is not repeated.
3. Enumerate the configured VID/PID/interface and descriptor-only mode. Hot-unplug during identity RX, USB OUT, ACK wait and idle. Verify handle lifetime, no crash, bounded timeout and a new identity check on reconnect.
4. Read FC03 0x0004–0x0010 at 9600 8N1, slave 1. Verify FW 0x0105, MODEL 0x0814, CAPABILITY 0x079F. Wrong identity must never permit FC10.
5. With authorized personnel and one safe test cell, issue one 200 ms FC10. Record raw TX/RX and separately observe mechanics. Drop/corrupt the ACK: result must be unknown and no automatic second FC10, including after reboot.
6. Read-only ML307R `AT+CGACT?` and parameterless `AT+CGPADDR`: retain actual CID0/multi-CID/IPv4/IPv6 transcripts; verify inactive, active_without_address, ready and unknown/error diagnostics and zero candidate for every non-ready PDP. Never write activation/deactivation/APN/CID configuration during this procedure. Operator/modem preconfiguration is external to this firmware. Then Wi-Fi reachable server; Wi-Fi IP with server blackholed; absent Wi-Fi; SIM absent; registration denied; DNS failure; TLS untrusted/wrong-host/expired certificate; URC inserted into fragmented AT responses. Exercise both-link failure and bounded automatic recovery. Cellular TLS and hardware data transfer remain release gates until recorded on the actual modem firmware.
7. Two-phase server handshake with valid and invalid request correlation/session IDs. Claim an ERP lease, change network generation before FC10: no frame. Interrupt after possible FC10: retry only result, never physical operation. Test completed UUID replay and expired authorization.
8. Generate offline events, restart at append/ACK boundaries, reconnect and deduplicate by event ID. Fill the bounded queue: retained unacknowledged records must not be overwritten; controls continue even when event submission fails.
9. Signed OTA using a test release key: valid image, wrong target/hash/signature/size, truncated stream, changed link, power loss during download/write, unhealthy new application. Confirm rollback and preserved configuration. Do not deploy production keys in tests.
10. ADH ISP production call must refuse unsupported hardware protocol without reset/erase/write. Simulation success is not an ISP hardware pass. Obtain exact STC ISP entry, UART wiring, framing, checksums, timing and safe recovery before enabling a real transport.
11. Production exposes no HTTP. Lab requires explicit private-network provisioning and separate maintenance token; cellular provisioning disables local HTTP. Test unauthorized, cross-origin, invalid coordinate and expired local session rejection.

## LAN non-interference / capture

Use an isolated AP shared with a test computer and phone, authorized capture on its bridge, and a controlled HTTPS server. Record at least startup, steady state, server outage, reconnection and local maintenance. Filter the device MAC/IP. Allow only DHCP, necessary ARP/IPv6 control traffic, DNS/time bootstrap where configured, and outbound authenticated server traffic. Confirm absence of mDNS (5353), SSDP (1900), printer discovery, address sweeps, AP beacons, routing/bridging/DHCP-server activity and unexpected destinations. Test the other devices' services concurrently. Firmware source review is not a substitute for this packet capture.

## Outstanding Owner work

Actual wiring/power/SIM, read-only flash identification, real server deployment and credential provisioning, modem TLS behavior, signed OTA power-cut trials, ISP documentation/access wiring, and LAN packet capture require physical/external access. All are NOT_RUN or BLOCKED until evidence is attached; none is HARDWARE_PASS.
