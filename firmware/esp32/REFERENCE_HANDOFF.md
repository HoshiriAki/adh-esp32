# ESP32-S3 Gateway — Reference Handoff

Updated: 2026-12-01

## Scope

A lightweight ESP32-S3 gateway prototype for status communication with an ADH814E controller and later authenticated remote connectivity. The uploaded source is a bring-up skeleton, not a production firmware release.

## Hardware references

- Main development board: YN038 ESP32-S3 development board.
- Main module candidate: ESP32-S3-WROOM-1.
- Optional cellular hardware: YN028 carrier board with ML307R CAT1 module.
- ESP32-S3 chip datasheet: version 1.9. The SoC family supports 2.4 GHz Wi-Fi and Bluetooth LE; exact board memory population must be checked against the actual module variant.
- ESP32-S3-WROOM-1/WROOM-1U module datasheet: version 1.4. The family document lists up to 16 MB flash and up to 16 MB PSRAM as options; the actual fitted configuration is not yet verified.
- ML307R source documents include a 4G-series AT reference, ML307R dial-up manual, hardware compatibility guide, carrier reference design, and YN028 board drawings.

## Candidate interfaces

| Function | Candidate | Status |
|---|---|---|
| ADH RS-485 | UART1 TX17 / RX18 / RTS16, external 3.3 V-compatible RS-485 transceiver | Candidate only; board routing and electrical levels not verified |
| ML307R diagnostics | UART2 TX12 / RX11 | Candidate only; carrier pinout, voltage, and supply not verified |
| Logging | ESP32-S3 native USB Serial/JTAG | Candidate; board connector/configuration verification pending |
| ADH ISP | Not assigned | Not implemented |

Do not connect RS-485 A/B directly to ESP32 GPIO. Do not connect 5 V TTL signals directly to ESP32 GPIO. Verify the actual schematic, pin numbering, voltage levels, and power requirements before wiring.

## Software included

- Native ESP-IDF C project with FreeRTOS.
- Modbus RTU FC03 request/response handling, CRC16, address/length checks, and exception handling.
- Single-owner ADH UART polling at 9600 8N1, slave address 1, read-only registers 0x0000–0x0002.
- Wi-Fi station mode using NVS-provisioned credentials; no embedded SSID/password and no inbound service.
- HTTPS POST transport with certificate-bundle verification and redirects disabled. No application-level server handshake or message contract is implemented.
- ML307R diagnostic probe sends AT, AT+CSQ, and AT+CEREG? only. No cellular data session is implemented or validated.
- A bounded 32-entry NVS diagnostic ring for connection-state changes; it is not a durable business-event outbox.

## Validation

| Item | Result |
|---|---|
| Host-side Modbus tests | PASS — 14 checks |
| ESP-IDF target build | NOT RUN |
| ESP32 flashing/boot | NOT RUN |
| Wi-Fi hardware test | NOT RUN |
| ML307R hardware/data session | NOT RUN |
| ADH physical UART test | NOT RUN |
| HTTPS server handshake | NOT RUN |
| ESP32 OTA / ADH ISP / rollback | NOT IMPLEMENTED |

## Original reference inventory

The following owner-provided reference files were inventoried locally. Original vendor documents are not redistributed in this repository because their redistribution rights have not been established. SHA-256 values identify the reviewed local copies.

| File | Version / description | Bytes | SHA-256 |
|---|---|---:|---|
| 01-YN038-esp32S3Dev-原理图.pdf | YN038 board schematic | 148,476 | 521291acc5742a1796834e033aa50f024a3201314c9cf5fff495f84aed4aba28 |
| 02-YN038-esp32S3Dev-尺寸图.pdf | YN038 board dimensions | 120,215 | 9f76af897d40750b76873abf48e536c6b3e2f9dee23b6aae824172a9527d95b0 |
| esp32-s3_datasheet_cn.pdf | ESP32-S3 datasheet v1.9 | 1,718,310 | 97b4b3199f87c43fb060e7f0289b49ab4ecd6058985bc76c340e95a299d4e6eb |
| esp32-s3-wroom-1_wroom-1u_datasheet_cn.pdf | WROOM-1/WROOM-1U datasheet v1.4 | 1,683,468 | 123aaecc0ff87d4ee1715206488614424773707527d3291f702165316135f847 |
| AT_Commands_Reference_Guide_4G_Series_V1.7.0.pdf | 4G-series AT reference v1.7.0 | 4,447,739 | 1b495204a78d4638b461c1f9ea301b235541521d06cc7711beae175a350edadb |
| ML307R_参考设计_V001_20231012.pdf | ML307R reference design | 453,571 | 72d1cdbbabe3b1b711b1cb6e600f0f39cf277dd782fb70745f273ea0c05b0b79 |
| ML307R_拨号上网用户手册_V1.0.0.pdf | ML307R dial-up manual v1.0.0 | 1,118,883 | 04b461f4078ad4e593d2f4125dd8cda8aa61a29aebc7c520f9dcc96eb46ba9bd |
| 硬件兼容性手册_ML307系列适用_V3.1.0.pdf | ML307-series hardware compatibility v3.1.0 | 2,669,817 | be162546703ade935d53ccd7edf2444605662f0b6d140a31519403b5accd77fa |
| YN028-307RM.pdf | YN028 carrier-board drawing | 143,017 | a2bfdd77198ccd9b5106185bc1b9362f17eac2c7c3d1eac004e95570ffe281a2 |
| 野牛-YN028-ML307R-AT指令示例.pdf | Vendor AT examples, 2025-01-18 | 534,916 | a961982d23cfff4d3c6f9673563f43c1571a508de0ee18b120006da6eadd99d1 |
| 野牛-YN028-ML307R产品说明文档.pdf | YN028-ML307R product guide v1.00 | 1,367,407 | dd0d84eb3e0def955fd77fc5810f410b0155716eec687b6a198ade8b3de4808b |
| 野牛-YN028-ML307R-AT.zip | Original vendor bundle | 93,943,786 | 7f41601795f59182e399a923a72ea10af58d927b6007ce12104f33f77f5be4b6 |

The vendor AT example PDF contains sample cloud credentials and service endpoints. It and the bundled vendor ZIP are intentionally excluded from this public repository; no credential values or sample endpoints are reproduced here. Use synthetic placeholders in any future public examples.

The original bring-up ZIP had SHA-256 e2e5efcadccb99829bc2588244d18bec958fe76c18156f7a6b4df15c56753a9c (19,467 bytes). [Bring-up 0.1 source archive](bringup-0.1-source.tar.xz) — SHA-256 3172cab38927107758d17ec8a850490f2b572dcf71e1cdd85646c484265eadfd (6,560 bytes).

## Remaining work

1. Verify the exact YN038 board revision, fitted module variant, flash/PSRAM capacity, and actual UART routing.
2. Verify RS-485 transceiver electrical levels, direction control, and ADH physical UART connection.
3. Define a real server endpoint, authentication method, application handshake, and message contract before treating HTTPS transport as a connected service.
4. Review ML307R AT documentation with all sample credentials and endpoint values excluded; decide and validate the cellular data-session mode on the actual carrier board.
5. Run ESP-IDF build and bare-board bring-up tests.
6. Design and validate ESP32 OTA and ADH ISP only after the electrical reset, power, serial, and recovery paths are established.

No hardware-control write operation, OTA path, cellular data session, or production deployment is claimed by this handoff.
