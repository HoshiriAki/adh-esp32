# ML307R: AT TCP + ESP-side TLS (not PPP)

## Implementation and integration

`ml307_at.c` alone installs/owns **UART2 (`UART_NUM_2`), GPIO11 RX / GPIO12 TX, 115200 8N1 default** (existing supported baud range 9600–921600). UART0 is reserved for debug/flashing and UART1 for future ADH ISP; neither is claimed by the modem. Registration worker and TLS caller share one exclusive lease. A TLS connection holds it from fresh SIM/registration/attachment and read-only PDP queries through DNS, TCP, handshake, HTTP, OTA reads and close. There is no second reader, UART driver, PPP, EN or PWRKEY assumption. GPIO/baud remain provisioned by `cell_cfg`; disabled/missing configuration does not claim cellular availability.

`ml307_at_start()` binds `ml307_tls_post` and the nonblocking atomic candidate snapshot to `network_manager_set_cell_transport()`. Candidate means fresh SIM/registration/attachment **and at least one actual active PDP context with a usable assigned IPv4/IPv6 address**, NOT successful TLS or server reachability. Final readiness remains the unified application two-stage ACK/session generation. Registration loss and poisoned UART invalidate only an active cellular route. Every TLS BIO operation checks immutable network generation and cellular route; OTA additionally uses ERP's same-origin credentials and application-session epoch in the shared `erp_https.c` outer adapter. Changing route never replays a POST.

Build integration requires `ml307_at.c`, `ml307_socket.c`, `ml307_tls.c`, existing `network_manager`, `runtime_random`, IDF `driver`, `mbedtls`/certificate bundle, `esp_timer`, FreeRTOS. The lead owns CMake/main integration; no separate modem TLS certificate store is used.

Public stream: `ml307_tls_open(url, authorization, json_or_NULL, &stream, &status)` (NULL body means GET), `ml307_tls_read`, `ml307_tls_valid`, `ml307_tls_close`. One task must open/read/close a stream because FreeRTOS mutex ownership is not transferable. URLs are HTTPS DNS authorities on port 443, no userinfo/custom ports/IPv6 literal/fragment/backslash/control bytes. POST adapter has the same signature as `https_post`. No plaintext fallback or redirect following.

## Verified command source

Source is repository `hardware/yn028-ml307r/vendor/野牛-YN028-ML307R-AT.zip`, member `2.模块数据手册及资料/TCP_IP用户手册_V4.8.0.pdf`:

* §3.2 pp12–18: `AT+MIPCFG="encoding",0,1,1` (HEX send and receive), `"ssl",0,0,0` (disable modem TLS), `"autofree",0,1` (retain resources after peer close so the owner drains/closes explicitly). No unsupported ML307R rcvbuf size/mode parameters are sent.
* §3.3 pp21–22: `AT+MIPOPEN=0,"TCP","<resolved-IP>",443,25,2`; mode 2 is TCP stream cache. Both terminal OK and `+MIPOPEN: 0,0` are required, in either order. An early OK alone is never a connected socket.
* §3.4 pp24–25: `AT+MIPCLOSE=0`, confirmed by `+MIPCLOSE: 0` and OK. ML307R explicitly does NOT support a close mode parameter, so none is invented.
* §3.5 pp26–28: `AT+MIPSEND=0,<raw-length>,"<HEX>"`; HEX string is twice the raw length. At most 512 raw bytes per command; confirmed exact `+MIPSEND: 0,<raw-length>` and OK. This acknowledges modem stack acceptance, NOT application delivery.
* §3.6 pp29–30: `AT+MIPRD=0,<1..512>`; `+MIPRD: 0,<unread>,<count>,<HEX>` then OK. An empty cache may return only OK. HEX length/digits/count are validated before exposing bytes.
* §3.11 pp41–42: `AT+MDNSGIP="<hostname>"` then matching quoted hostname/IP URC and OK. Only validated literal address characters reach MIPOPEN; original DNS name is independently used for TLS SNI/hostname validation.
* §3.14 pp47–48: cached `rtcp` hints, `disconn` states and `drop`. Orderly FIN state1 permits cached bytes to drain; PDP deactivation/state2/3 and drop poison the socket. Cached data is never interpreted as AT terminal lines.
* §3.15 pp49–50: `AT+MNTP="ntp1.aliyun.com",123,1,10`, bounded wait for successful asynchronous `+MNTP: 0,"..."` plus OK, then fresh CCLK query. It is used only when system time and initial CCLK are not reasonable.

General `AT_Commands_Reference_Guide_4G_Series_V1.7.0.pdf` §6.5 p78 defines `CCLK?`, two-digit year, local calendar and signed **quarter-hour** timezone. ML307R range is 1970–2037. Parser accepts only 2025–2037, strict calendar/leap day/hour/minute/second/zone, explicit timezone and exact framing; converts UTC without depending on process TZ. §6.7 p80 explicitly excludes ML307R from CTZU, so CTZU is not used. Basic CPIN/CEREG/CGATT/CSQ probes remain real AT commands, not connectivity claims.

### Read-only PDP qualification (Issue #13 A1)

The official [OneMO 4G AT Commands Reference Guide V1.8.1](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1189/AT_Commands_Reference_Guide_4G_Series_V1.8.1.pdf), §7.3 p93, §7.4 pp94–95 and §7.5 pp96–97 distinguishes PS attachment, activation and address assignment. The ML307R note requires at least one active context. The reference was downloaded/extracted **outside this checkout**, not vendored or committed.

Each probe sends `AT+CGACT?` followed by parameterless `AT+CGPADDR` (all defined contexts). It never writes CGACT/CGATT/CGDCONT/APN or selects/reconfigures a CID. CID0 (initial context; manual p94 and p97 example) and actual readback CID1–15 are bounded in status storage, without assuming CID1 or using the readback range as provisioning permission. IPv4, compressed/full IPv6, IPv6-only and dual-stack quoted address forms are accepted. Private IPv4 and IPv6 ULA are permitted. Unspecified, loopback, multicast/broadcast and link-local addresses do not qualify as an assigned routed PDP address.

`ml307_at_status()` exposes `pdp_state`, all `pdp_contexts` (CID, active, IPv4/IPv6), `pdp_context_count`, and first qualifying `active_cid`/`ipv4`/`ipv6`. A zero CID is valid when READY; it is not an absent-value sentinel. States are `unknown` (zero/default, failed/incomplete/malformed query), `inactive` (explicit context states with none active), `active_without_address` (active context with explicit missing/empty/unusable address), and `ready` (at least one active addressed context, with the entire query consistent). Missing active CID address readback, duplicate/conflicting CID, unsupported address syntax, invalid state, empty CGACT response, ERROR/CME ERROR and UART timeout all fail closed to unknown, even if another CID looked usable. `pdp_error` preserves the actual ERROR/CME ERROR line when received, otherwise names the parse/query failure; partial context diagnostics are retained but never authorize transport. SIM, registration and attachment remain separately mandatory. Both command terminal OKs are required; stale/unsolicited PDP rows outside the matching query phase cannot authorize a candidate.

The bounded session telemetry reports state, count and selected actual CID/addresses rather than every context. This is qualification of the modem's existing default PDP, **not proof that a later TCP socket used a particular CID**, Internet reachability, verified TLS or server ACK. Unknown modem-specific formatting requires a captured transcript/manual review, never APN/CID guessing. Hardware qualification remains NOT_RUN.

## Boundedness, errors and reopening

UART line storage is 1200 bytes; HEX payload is <=1024 printable bytes. Byte-at-a-time parser preserves arbitrary UART fragmentation and rejects overflow/control characters, malformed HEX, length mismatch, duplicate data frame, error terminal, cancellation, timeout and data loss. Generic commands have 8s bounds, DNS/open/send/close 30s bounds, per read 8s, NTP 15s. POST establishment/body has one 60s budget; GET stream has a maximum 20 minute lifetime, with the shared OTA outer adapter imposing its own shorter budget. Response headers <=4096 bytes, header line <=1023, chunk line/trailer bounded, decoded response <=32MiB. POST body <=64KiB and output capacity is caller supplied.

The parser accepts exactly one Content-Length or Transfer-Encoding: chunked (never both/duplicates), validates chunk framing/trailers and detects early TLS EOF. Close-delimited bodies, compressed bodies, interim responses and chunk extensions are deliberately rejected, not guessed. Redirects are returned as status without following; OTA requires 200 in the outer adapter. Cancellation/IO ambiguity poisons the lease and returns failure. Before another attempt the one owner drains until one quiet second (bounded eight seconds), attempts stale socket cleanup, then does fresh registration/DNS/open/handshake. There is no automatic replay of failed HTTP requests; caller deduplication handles unknown delivery outcome. Normal clean reuse requires a confirmed close, and every TLS open uses a new TLS context/handshake.

## TLS and clock/entropy trust

ESP mbedTLS performs `VERIFY_REQUIRED`, ESP CA-bundle attachment, `mbedtls_ssl_set_hostname` and a zero verification-result check before sending HTTP/credentials. A compile-time guard requires `MBEDTLS_HAVE_TIME_DATE`; system clock must be >=2025, certificate notBefore/notAfter are not disabled. Modem TLS identity features are deliberately unused. Bundle trust is public-root trust, not application manifest-signing trust; OTA separately verifies its signed manifest/hash.

Main initializes the process-wide `runtime_random` cryptographic DRBG before network work, with explicit ESP RF/SARADC true-entropy ownership and reseeding coordination. TLS uses `runtime_random_fill`, not an assumption that plain esp_fill_random is strong with RF off. No TLS-local SARADC toggling can race Wi-Fi.

If system time is unreasonable, a registered modem first queries CCLK, optionally performs documented MNTP network synchronization and requeries CCLK. Only a complete successful command and strictly valid UTC value permits `settimeofday`. This is **unauthenticated network time bootstrap**, the same trust limitation as ordinary unauthenticated SNTP/NITZ, NOT cryptographically trusted UTC or rollback-resistant time. A hostile time source can influence certificate validity evaluation within the accepted calendar window; deployments requiring authenticated time need provisioned protected RTC/authenticated time policy. Already reasonable system time is not overwritten. Invalid/unsupported/timeouts fail closed, never skip validity checks.

## Verification and remaining hardware qualification

`tests/test_ml307.py` compiles actual `ml307_socket.c`, parser portions of `ml307_at.c`, and actual `ml307_tls.c`. The TLS test uses native mbedTLS built from the installed IDF tree, generated real X.509 certificates, a loopback Python TLS server and a C modem emulator translating production HEX AT transactions into TCP bytes. Only UART/clock/entropy/bundle platform hooks are substituted; handshake, certificate/time/hostname checks, BIO, HTTP framing and public production API run unchanged. It is not a fake-success TLS stub.

Native mbedTLS build (outside repository):

```sh
# Activate the external ESP-IDF environment first (sets IDF_PATH).
export ML307_MBED_BUILD="${TMPDIR:-/tmp}/ml307-mbedtls-native"
cmake -S "$IDF_PATH/components/mbedtls/mbedtls" \
  -B "$ML307_MBED_BUILD" -DENABLE_TESTING=OFF \
  -DENABLE_PROGRAMS=OFF -DUSE_SHARED_MBEDTLS_LIBRARY=OFF
cmake --build "$ML307_MBED_BUILD" -j8
python3 firmware/esp32/esp32_002_local/tests/test_ml307.py
```

`tests/test_ml307_resources.py` is also a standalone Python stdlib gate for header/source/these four docs' UART allocation and absence of PDP configuration-write command literals. The main runner additionally executes `test_ml307_pdp.c` against the actual query/socket C in normal and ASan+UBSan builds: actual multi-CID/CID0, IPv4-only/IPv6-only/dual-stack, no-active, active-no-address, malformed/duplicate/missing CID/invalid IP, real ERROR/CME ERROR, early OK, truncated response and timeout, callback forwarding/restoration, and exact read-only command allowlist. Unknown/error refresh cannot retain an old ready snapshot.

Transcript tests cover one-byte UART fragmentation, binary CR/LF/NUL/FF via HEX, URC interleaving/OK ordering, close/reopen, open failure, oversized count/line, corrupt HEX, partial response/empty timeout, cancellation, strict timezone/calendar parser. Certificate tests cover a trusted positive control and wrong hostname/untrusted/expired/not-yet-valid rejection with **zero HTTP request bytes accepted** on rejected certificates. HTTP fault tests cover chunked fragmented positive control, CL+TE, duplicate CL, truncated body, malformed chunk and over-limit lengths.

Hardware has NOT been exercised: installed modem firmware response formatting, operator APN/default PDP context, radio registration, serial loss/flow control at configured baud and real Internet throughput require bench qualification. No device writes, eFuse, Actions, commits or pushes are part of these tests. Existing modem/default operator PDP context is used; no guessed APN is injected. A nonempty `cell_cfg.apn` is **rejected with ESP_ERR_NOT_SUPPORTED before UART installation or candidate publication**, never silently ignored in favor of default APN. Empty/missing APN means explicitly using operator/modem-default PDP. Existing migrated nonempty APN values are retained but require an explicit local configuration correction before enabling cellular. The generator/patch tool also rejects newly supplied nonempty APN. General AT manual §7.1 pp84–86 documents CGDCONT and §7.4 pp94–95 documents CGACT, but ML307R must retain at least one active PDP: this implementation does not guess a destructive default-CID reconfiguration or claim safe automatic custom-APN/authentication provisioning. A future custom-APN adapter must manage selected unoccupied CID, activation, DNS context selection and credential policy explicitly. A firmware variant deviating from the documented exact framing fails closed and must be qualified against its actual manual/transcript.
