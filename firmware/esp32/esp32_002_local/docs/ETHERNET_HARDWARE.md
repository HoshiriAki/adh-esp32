# W5500 Lite Ethernet — schematic reviewed; installed hardware UNKNOWN / NOT_RUN

No serial/COM, flash, eFuse, device, production server or Actions operation was performed. **Every physical/electrical/network acceptance item is NOT_RUN.** A host test or native compilation is not W5500 hardware evidence. The reviewed schematic below is not proof of actual assembly, harness continuity, applied voltage or safe SPI operation.

## PR #22 review — original Lite schematic visually verified (2026-12-04)

The Owner-provided original **W5500 Lite 网络模块原理图.pdf** is an external project source, **not a repository asset**. After loading the Office skill, the actual PDF was rendered with `office_render` at 220 DPI and its sole page visually reviewed; this was repeated during this follow-up. The PDF and its rendered page are not committed here and are not offered as repository-accessible links. This supersedes the initial checkout-only missing-source report; **source verification is complete for the facts below**, not physical hardware qualification. No WIZ820io manual or different module drawing was substituted.

| Source identity | Recorded value |
|---|---|
| Original PDF | **W5500 Lite 网络模块原理图.pdf**; 110,895 bytes; **1 page**; unchanged Owner-supplied project source outside repository |
| Original PDF SHA-256 | `F25C8A962CBD6262317ED2B9C8F417E5399D09C22FF982C420E02E11811961FE` |
| Rendered page 1 (external visual-check output, not committed) | 220 DPI, 2434 × 1721 px, WebP; the hash below identifies that rendering, not a repository asset |
| Rendered page SHA-256 | `4DD9EF95B78E3E70A6C08AEE29ED9F327F7DA636557AD510CF256A9DD2F5C56F` |
| Drawing identity | Page 1 lower-right title: **W5500 Lite 网络模块**, `popctrl.taobao.com`; no explicit revision/date shown in the visible title block; installed PCB revision remains UNKNOWN |

| Directly verified schematic fact | Page / component / connection locator | Still not established |
|---|---|---|
| Module requires **+3.3 V input**, supplied through **J2-2 and J2-3** | p.1 upper-left Chinese note: “该模块的供电为 +3.3V，通过 J2 的第 2、3 引脚接入。”; J2-2/3 joined to `3V3D` | Applied voltage, current/burst budget, ripple, brownout/backfeed and power-integrity measurements NOT_RUN; no claim of 5 V input compatibility |
| **J2-1 GND**; J1-1/2 also GND | p.1 upper-left J1/J2 symbols and GND nets | Installed header orientation, common-ground continuity and harness UNKNOWN / NOT_RUN |
| **MOSI: J1-3 → U1-35 (MOSI)** | p.1 J1 and left edge of U1 W5500 | Actual ESP32 MOSI GPIO and harness UNKNOWN |
| **SCK: J1-4 → U1-33 (SCLK)** | p.1 J1 and U1 | Actual ESP32 SCK GPIO and operating rate UNKNOWN |
| **nSCS: J1-5 → U1-32 (SCSn)** | p.1 J1 and U1; R14 10 kΩ to `3V3D` | Actual ESP32 CS GPIO and installed loading UNKNOWN |
| **MISO: J2-6 → U1-34 (MISO)** | p.1 J2 and U1 | Actual ESP32 MISO GPIO and harness UNKNOWN |
| **nINT: J1-6 → U1-36 (INTn)** | p.1 J1 and U1; R13 10 kΩ to `3V3D` | Actual ESP32 INT GPIO or explicit unconnected confirmation UNKNOWN |
| **nRST: J2-5 → U1-37 (RSTn)** | p.1 J2 and U1; R12 10 kΩ to `3V3D` | Actual ESP32 reset GPIO / installed reset or power-on behavior UNKNOWN / NOT_RUN |
| **Y1: 25.000 MHz oscillator (晶振)** | p.1 left of U1: Y1 four-pin VCC/OUT/NC/GND symbol; pin 4 `3V3D`, pin 2 GND, pin 3 OUT on `CLKIN` → U1-30 XI/CLKIN | This is **not SPI SCK** and establishes no maximum safe SPI rate; installed oscillator operation NOT_RUN |

The connector numbers above are schematic symbol pin numbers, **not ESP32 GPIO assignments or a physical header orientation guide**. J2-4 is annotated `J2 4 NC` in the schematic and is **N.C., not a usable PWDN or other signal**; the nearby `PWDN` text is not evidence of an exported PWDN control. The external source/visual review records supersede the historical checkout-only missing-source report but are not committed or linked as repository assets. No Downloads or whole-drive search was needed; private-directory file contents were not opened. The schematic review alone does not authorize enabling the hardware-confirmed gate.

## Owner-supplied product reference images — authorized original JPEGs

[Owner's initial follow-up requirements](https://github.com/HoshiriAki/adh-esp32/pull/22#issuecomment-7410452786) specified three **480 × 480 WebP** byte streams. Those exact WebP originals were unavailable in the known project materials. **During this execution conversation, the Owner explicitly authorized use of the existing JPEGs instead**: “一样的，授权放宽权限可以使用jpg”. The three original JPEGs below are therefore included with their actual `.jpg` filenames, byte counts and SHA-256 values; they are **not WebP files and do not match the previously specified WebP hashes**. The image-delivery requirement is fulfilled under that revised authorization, not by claiming the original WebP requirement was met.

The JPEGs were each opened and visually inspected. Raw magic bytes are `FF D8 FF E0` (JPEG), not `RIFF....WEBP`. They were copied **byte-for-byte**, without renaming, re-encoding, cropping, redrawing or watermark removal. The module-data archive inside the Owner-provided `W5500LITE.zip` also lists these JPEG filenames/sizes. Only the known project-material scope and archive directories were searched; no archive code, scripts, installers or executables were run.

| Included original filename | Bytes / actual format / dimensions | Actual SHA-256 |
|---|---|---|
| [W5500 Lite 模块 1.jpg](<assets/w5500-lite/W5500 Lite 模块 1.jpg>) | 59,420 / JPEG / 480 × 480 | `365f4b016d79609b4b9d0e6f89efe19117b5a40afceb13bbfd30b5d0df708019` |
| [W5500 Lite 模块 2.jpg](<assets/w5500-lite/W5500 Lite 模块 2.jpg>) | 67,727 / JPEG / 480 × 480 | `560fbe8ebf4a1c5ef40654d4edab0fe645294cd882506ab81edee84f9d2c5c97` |
| [W5500 Lite 模块 3.jpg](<assets/w5500-lite/W5500 Lite 模块 3.jpg>) | 85,193 / JPEG / 480 × 480 | `f85b28f8f27b0e9f823121a4b90541d4a643f308b6c8ea29ef2a6de189bb0b9a` |

These are **product/seller reference views**, not photographs of the installed module, actual harness, ESP32 GPIO connections, powered state or measurements.

**Reference 1 — RJ45/module angle.** Supplier text identifies “Lite版”, “引脚定义兼容 WIZ820io 模块” and “无 PWDN 控制引脚”.

![Owner-supplied W5500 Lite product reference 1, RJ45/module angle; not installed hardware](<assets/w5500-lite/W5500 Lite 模块 1.jpg>)

**Reference 2 — alternate PCB/shield angle.** This view does not establish installed PCB revision or batch identity.

![Owner-supplied W5500 Lite product reference 2, alternate PCB/shield angle; not installed hardware](<assets/w5500-lite/W5500 Lite 模块 2.jpg>)

**Reference 3 — labeled product top view and dual-column interface.** Supplier text includes “使用25MHz 有源晶振”; the connector cross-check and limitations follow below.

![Owner-supplied W5500 Lite product reference 3, labeled top view; not actual wiring or measurement evidence](<assets/w5500-lite/W5500 Lite 模块 3.jpg>)

### Product-label / original-PDF connector cross-check

The following was cross-checked against the actual Owner PDF page 1, not a WIZ820io manual. In the inspected labeled top-view reference, RJ45 is toward the top, the left column reads GND/GND/MOSI/SCLK/nSS/nINT from top to bottom, and the right column reads GND/VIN3.3/VIN3.3/N.C./nRESET/MISO. J1/J2 and pin numbers here are the **schematic correspondence**, not a physical pin-1 orientation confirmation for the installed board.

| Header / pin | Product top-view label | Owner PDF p.1 net / cross-check |
|---|---|---|
| J1-1 | GND | GND |
| J1-2 | GND | GND |
| J1-3 | MOSI | MOSI → U1-35 |
| J1-4 | SCLK | SCK → U1-33 |
| J1-5 | nSS | nSCS → U1-32 |
| J1-6 | nINT | nINT → U1-36 |
| J2-1 | GND | GND |
| J2-2 | VIN3.3 | `3V3D`; +3.3 V input per PDF note |
| J2-3 | VIN3.3 | `3V3D`; +3.3 V input per PDF note |
| J2-4 | N.C. | `J2 4 NC`; **no PWDN control pin; do not connect as a signal** |
| J2-5 | nRESET | nRST → U1-37 |
| J2-6 | MISO | MISO → U1-34 |

“引脚定义兼容 WIZ820io 模块” is **only a supplier/image claim about pin definitions**, not certification of full electrical, mechanical, timing or driver compatibility. The product-label claim “使用25MHz有源晶振” and the PDF's Y1 **25.000 MHz**, VCC/OUT/NC/GND oscillator symbol are separate source observations; neither is SPI SCK nor establishes the maximum safe SPI clock. Image orientation cannot establish actual PCB pin-1, plug orientation or wire colors. Actual module SKU/PCB revision, photo-to-installed-module batch match, ESP32 GPIOs, harness continuity, current/burst budget, ripple, backfeed and powered operation remain **UNKNOWN / NOT_RUN**.

## Archived implementation evidence (separate from the PR #22 Lite PDF review)

- [Issue #20](https://github.com/HoshiriAki/adh-esp32/issues/20), full Owner-approved local issue snapshot (2026-12-04); [PR #12](https://github.com/HoshiriAki/adh-esp32/pull/12) and [PR #14](https://github.com/HoshiriAki/adh-esp32/pull/14) descriptions. Preserve UART2 GPIO11/12, native TLS, one runtime and the existing two-phase application session. The initial implicit-repository PR lookup failed; explicit `-R HoshiriAki/adh-esp32` succeeded.
- [YN038 source README](../../../../hardware/yn038-esp32s3dev/README.md) and [YN038 revision 1.0 schematic, page 1](../../../../hardware/yn038-esp32s3dev/01-YN038-esp32S3Dev-原理图.pdf), visually rendered after loading the Office skill. Schematic SHA-256 recorded by the archive: `521291ACC5742A1796834E033AA50F024A3201314C9CF5FFF495F84AED4ABA28`. Title block revision 1.0/date 2025-02-25, WROOM-1 symbol, USB2 GPIO19/20, RGB GPIO48, UART0 TX/RX, SW2 GPIO0 and CH340 auto-download. This is board evidence, **not installed harness/module-suffix evidence**. Dimensions/datasheets are present in the archive; they cannot identify an absent W5500 module.
- [Existing resource/acceptance record](HARDWARE_VALIDATION.md). No existing source uses an SPI master bus; the new driver exclusively claims SPI2 or SPI3 and refuses `spi_bus_initialize` failure rather than adopting/freeing an existing bus.
- ESP-IDF **v5.5.6**, inspected in WSL `Ubuntu-24.04`; SDK-root-relative source locators: `components/esp_eth/include/esp_eth_mac_spi.h:156-192`, `src/spi/w5500/esp_eth_mac_w5500.c:887-1038`, `src/esp_eth.c:259-344`, `src/esp_eth_netif_glue.c`, `components/esp_netif/include/esp_netif_types.h:98-136`, `include/esp_netif_defaults.h:85-96`, `lwip/esp_netif_lwip.c:1519-1536`.

No WIZnet module website was substituted for the unidentified **Lite** product. W5500 silicon naming alone does not establish a module's regulator, level shifting, reset wiring, crystal, pin order or maximum reliable harness SPI rate.

## Owner confirmation required — source facts are not installed-hardware confirmation

| Required item | Current evidence / Owner action |
|---|---|
| Exact manufacturer/product URL, front/back photographs, installed PCB revision | Schematic title identifies W5500 Lite and `popctrl.taobao.com`; three Owner-authorized original JPEG product references were visually inspected and included above; actual installed SKU/PCB revision, photo-to-installed-module batch match and installed front/back photographs remain UNKNOWN / NOT_RUN |
| Original module schematic and header orientation | **Source reviewed**, page/hash/pin table above; installed physical pin-1 orientation and wire-to-header continuity UNKNOWN / NOT_RUN |
| Input supply / current / ground | Schematic explicitly requires **3.3 V input** through J2-2/3, J2-1 GND, not 5 V; allowable current/burst, installed backfeed/common-ground conditions UNKNOWN; applied supply/power measurements NOT_RUN |
| SPI/GPIO voltage and any level conversion | Reviewed schematic connects the named header nets directly to U1 W5500; nSCS/nINT/nRST have 10 kΩ pull-ups to `3V3D`; this is no claim of 5 V compatibility or measured voltage tolerance, and ESP GPIO must never receive 5 V |
| Crystal / SPI operating rate | Schematic Y1 is **25.000 MHz**, not SPI SCK; maximum safe SPI rate, harness length and verified operating SCLK UNKNOWN; configurable 1 MHz starting **software** default is not module validation |
| SCK / MOSI / MISO / nSCS actual ESP32 GPIOs and harness | UNKNOWN; all configuration defaults `-1`; schematic header pin numbers do not supply ESP32 pin assignments |
| nINT actual GPIO or explicit unconnected confirmation | UNKNOWN; `-1` supports genuine SDK polling, not an invented interrupt |
| nRST GPIO or explicit board reset/power-on arrangement | UNKNOWN; `-1` is permitted only after confirming module reset behavior |
| Actual ESP module suffix and memory-bonded pins | UNKNOWN; do not infer N16R8 |
| SPI host and exclusive use, other external loads | UNKNOWN installed hardware; software does not take over a shared bus |
| Continuity, power integrity, brownout/current-limiting, chip version/PHY | NOT_RUN |

Enable `CONFIG_CAB_ETHERNET_W5500` **and** `CONFIG_CAB_ETHERNET_HARDWARE_CONFIRMED` only after Owner closes the applicable installed-hardware confirmation items in this table; the verified schematic facts alone do not close them. Both default `n`; disabled or unconfirmed start returns `ESP_ERR_NOT_SUPPORTED` without allocating resources/calling SDK. GPIO defaults remain `-1`; no production/ERP/lab/combined/recovery sdkconfig was changed by this driver task.

## Resource and API contract

[Driver](../main/ethernet_link.c) and [header](../main/ethernet_link.h) are one native `esp_netif`, MAC, PHY and driver. [Kconfig](../main/Kconfig.ethernet) selects native W5500 support and per-netif DNS caching. Logical SPI host 2/3 is translated to **SPI2_HOST/SPI3_HOST** (SDK enum values are not literal peripheral numbers).

Runtime checks reject duplicate signal pins; unconfigured mandatory pins; SDK-invalid/output-incapable pins; USB19/20; fixed modem RX11/TX12; UART0 43/44; RGB48; straps0/3/45/46; and conservatively 26..37 until exact module memory bonding is known. GPIO35..37 are not asserted universally unavailable: this software conservatively excludes them while module suffix is unknown. External unrecorded loads still require Owner continuity review. UART1 has no fabricated GPIO allocation. Bus initialization failure never frees another owner's bus.

MAC is read via `esp_read_mac(..., ESP_MAC_ETH)`, compared to `ESP_MAC_WIFI_STA`, rejected if equal/multicast, and set by `ETH_CMD_S_MAC_ADDR` before netif attachment; no fixed fleet-wide MAC. Root initializes netif and the default event loop first. Root owns CMake/Kconfig source inclusion and application/network integration.

The actual IDF5.5.6 `eth_w5500_config_t` contains `int_gpio_num` and `poll_period_ms`. Constructor requires XOR: IRQ `>=0` with poll `0`, **or** INT `-1` and positive poll period. The driver uses configurable 10..1000 ms RX polling (default 20 ms) when INT is absent. GPIO ISR service is installed only for IRQ mode; an existing service is borrowed and never uninstalled. PHY link polling uses the SDK driver's bounded default. No custom W5500 runtime is introduced.

`ethernet_link_start/stop` and netif/default/ifname access are serialized by the existing network owner, not event-loop calls. Event callbacks only take a bounded critical section and update RAM; no TLS, session, route selection or logging there. `session()` is nonzero **only** when physical link and valid DHCP IPv4 coexist, not server authorization. Duplicate same-address renewals retain epoch; IP/netmask/gateway replacement, lost-IP, link-down and restart invalidate old sessions. Every later ready obtains a strictly newer epoch. `UINT32_MAX` never wraps: the next replacement exhausts eligibility until reboot. `has_ip()` reads the same locked state.

The ETH inherent netif uses DHCP-client flags and ETH got/lost-IP IDs. IDF glue handles DHCP start/stop. `IP_EVENT_ETH_LOST_IP` really carries `ip_event_got_ip_t` in this SDK, not an invented structure. `route_prio=5` is below STA100/AP10 to avoid DHCP-triggered preemption of Wi-Fi. Only Root's network manager may call `make_default()` after authenticated promotion. `get_ifname` returns `esp_err_t`, requires >=6 bytes, uses `esp_netif_get_netif_impl_name`; `netif()` is borrowed and may not outlive serialized stop.

Stop invalidates first, synchronously removes the extended lwIP callback in TCPIP context (a core/callback barrier; failure retains resources), stops the driver, synchronously stops netif/DHCP, drains the event loop with a token-specific bounded fence, unregisters handlers, releases glue/driver/MAC/PHY/netif/SPI/owned ISR. A fence/uninstall failure retains potentially referenced resources, disallows a second start and allows `stop()` retry. The first initialization error is returned unchanged rather than disguised by cleanup. IDF5.5.6 install failure frees its mediator without invoking deinit: this driver deliberately avoids calling MAC/PHY deinit through a dangling mediator; it removes a possible IRQ/reset-pin setup and invokes object destructors (which release SPI/task/timer resources). Native install/start failure behavior was checked in actual SDK source.

## Immediate IPv4 invalidation correction (review v2)

The first implementation incorrectly treated `IP_EVENT_ETH_LOST_IP` as immediate. Actual IDF5.5.6 `components/esp_netif/Kconfig:3-8` defaults `CONFIG_ESP_NETIF_IP_LOST_TIMER_INTERVAL` to **120 seconds**; setting it to zero disables that event, not its delay. `esp_netif_lwip.c:1491-1536` starts the delayed timer and later posts the lost-IP event. A DHCP address can become zero and return to the same address before that event; a cached session or getter-only polling would miss an unobserved gap and could resurrect an old epoch. Initial v1 host evidence did not model this SDK delay and is superseded for this boundary.

IDF 5.5.6 posts GOT_IP with zero wait after updating its cached address. A full event queue can drop that post and an unchanged DHCP renewal may not post it again. In TCPIP context the IPv4-valid callback checks `dhcp_supplied_address()` before publishing a new lease. A raw IPv4 address still requires a matching GOT_IP event. An older queued GOT_IP for a different address or delayed LOST_IP cannot revoke a current DHCP lease confirmed by the callback. Host tests exercise this schedule at the SDK boundary. Physical queue saturation and DHCP on the board remain untested.

The correction uses real `LWIP_NETIF_EXT_STATUS_CALLBACK`: IDF5.5.6 `components/lwip/port/include/lwipopts.h:729-735` **unconditionally defines it to 1**. There is no such Kconfig option to select; `CONFIG_LWIP_NETIF_STATUS_CALLBACK` is a different, single-subscriber facility and is not needed. An enabled-driver-only compile-time error prevents silently losing the extended facility if a future SDK changes it.

The public `esp_netif_tcpip_exec(esp_err_t (*)(void *), void *)` (`esp_netif.h:1067-1078`, synchronous IPC in `esp_netif_lwip.c:765-773`) registers and unregisters the callback in TCPIP context. Only there is the public stack-integration getter `esp_netif_get_netif_impl()` (`esp_netif_net_stack.h:14-38`, documented TCPIP-context-only) used. Native `netif_add_ext_callback` and `netif_remove_ext_callback` assert the core lock (`lwip/src/core/netif.c:1800-1828`). No private esp-netif structure is accessed.

The sole matching lwIP netif callback reacts to IPv4 address, gateway and netmask change bits, which fire after application of their respective changes. It immediately invalidates and mirrors current `netif_ip4_addr/netif_ip4_netmask/netif_ip4_gw` under the existing short state lock; the mirror is solely an event admission gate, not another IP manager. It never creates a session or invokes IPC/TLS/routes. Both combined `netif_set_addr()` and independent setters are covered; `IPV4_ADDR_VALID` alone on unchanged DHCP renewal does not invalidate. A queued old GOT-IP event cannot restore eligibility while the live mirror is zero or different; only a subsequent matching valid GOT-IP can create a strictly newer epoch. Stop first disables admission and synchronously removes the callback before freeing any netif. Remove/barrier errors retain resources for retry.

## Reproducible software tests

[Test runner](../tests/test_ethernet_link.py) builds [actual production C](../tests/test_ethernet_link.c) with SDK boundary fakes, `gcc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie`. The host GPIO values, including **GPIO4..9**, are explicitly **artificial fixtures**, never wiring instructions or evidence of actual connections. They do not populate any UNKNOWN ESP32 GPIO/harness entry above.

```sh
# From the firmware project directory:
PYTHONDONTWRITEBYTECODE=1 python3 tests/test_ethernet_link.py --sanitize --output-dir artifacts/ethernet-driver/ext-v2-host
```

2026-12-04: four modes **PASS / exit 0**: disabled, enabled-but-unconfirmed (zero SDK calls/resources), confirmed polling (17 init failure boundaries), confirmed IRQ (18 boundaries), now including TCPIP registration failure and missing implementation handle. Tests cover link-up-not-ready, got-IP-before-link rejected, zero/multicast IP rejected, DHCP ready, no callback route promotion, default/ifname API, duplicate DHCP stable, address replacement invalidation, lost-IP, link-down/replug, restart monotonic epoch, all fallible init steps/cleanup resource counts, same-MAC refusal, foreign driver/netif events ignored, borrowed ISR service not uninstalled, configured reset GPIO released, uninstall failure/retry, event-fence timeout/retry, stop failure and epoch exhaustion without wrap. V2 additionally models actual delayed LOST-IP semantics: zero-address through 119/120 seconds without an event remains invalid; a zero -> same-IP gap with no intervening getter never revives the old epoch; a queued old GOT-IP after address removal is rejected; same-IP recovery awaits a matching GOT-IP and creates a newer epoch; independent gateway/netmask changes invalidate; foreign lwIP netifs are ignored; callback registration/removal runs in the fake TCPIP context; and failed removal barriers retain resources until retry. Host log is `host-ext-v2.log`, binaries `ext-v2-host/`; original `host.log` is retained as historical v1 evidence. ASan/UBSan report no findings. They simulate SDK boundaries; neither event-fence scheduling nor actual SPI/link operation is hardware certified.

The command above gives a portable **reproduction output location**, not a claim that historical logs/binaries/builds are committed there. Historical outputs and `native-compile.sh` are external qualification evidence, not repository assets. A separate synthetic enabled-driver project uses actual IDF5.5.6/Xtensa GCC14.2.0 headers, constructors, config and libraries, with a volatile-false branch retaining all public driver entrypoints at link time (not merely dead-stripped compilation). Its external `native-compile.sh` sets up ESP-IDF v5.5.6, then runs `idf.py -B build -D IDF_TARGET=esp32s3 build` entirely in that external fixture. Enabled poll compile/link **PASS / exit 0**; current ext-callback v2 log `native-build-ext-v2.log` (prior `native-build-final.log` retained). The current synthetic linked image is `0x57060` bytes, not an integrated runtime size or hardware test. The first external fixture attempt lacked explicit `esp_timer` dependency and failed; adding it to the external CMake dependency list fixed the compile. Synthetic GPIOs and the external confirmed-gate setting are **compile fixtures only, not hardware confirmation**. Firmware driver also explicitly releases configured reset GPIO after uninstall because native W5500 PHY deinit does not reset that pin. Final integrated five-profile builds and sizes belong to Root's evidence. No firmware artifact is authorization to flash. Never run default runtime `idf.py flash` into the retained 1 MiB factory slot.

## Physical acceptance — NOT_RUN

Exact module/power/reset/INT confirmation; SPI chip-version probe; PHY/cable/link; DHCP renew/loss and actual DNS servers; native CA/hostname/time checked HTTPS; two-phase session; priority/fallback/recovery; packet capture proving candidate traffic is bound to its interface; sustained reconnect, duplicate-command protection, OTA abort on generation change, power/stack measurements: **all NOT_RUN** until separately authorized and recorded.
