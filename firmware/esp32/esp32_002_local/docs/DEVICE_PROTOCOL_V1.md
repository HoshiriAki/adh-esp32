# Device protocol v1 — implementation and acceptance boundary

## Status (2026-12-03)

Implemented: WiFi HTTPS with certificate chain/hostname verification, single provisioned remote origin and bearer identity, mandatory two-phase application session by default, generation-bound ERP execution, bounded event upload with exact ACK, and shared authenticated OTA streaming. Host tests compile the **actual** network manager, session, ERP parser and AT parser with cJSON, not a Python reimplementation.

**Cellular implementation status must be read with its dedicated source/tests:** ML307R UART diagnostics and cached-HTTP receive parser are implemented. The module's own TLS dialect stays **fail-closed** because supplied SSL documentation does not establish server hostname verification. The integrated implementation uses documented AT TCP sockets with **ESP-side mbedTLS custom BIO** (CA chain, hostname and time verification), a valid non-PPP alternative rather than pretending modem TLS is secure. See [Cellular transport implementation and evidence](CELLULAR_TRANSPORT.md). Network/session code routes through that adapter, and the shared same-origin OTA stream dispatches over either WiFi or cellular. Injectable verified transport exercises failover and autonomous recovery. Do not claim cellular hardware/server acceptance solely from those injected tests. There is no PPP, SIM PIN guessing, power cycling, EN GPIO, fabricated AT dialect, or claim of hardware validation.

The requested Yuque URL `https://www.yuque.com/zn-iot/ynprd/cmum9yvxph1v6v2w` returned HTTP 200 titled `YN038-ESP32-S3-DevKitC-1`, not an ML307 HTTPS specification, during this work. Session history service was unavailable; current source and local git history were independently inspected.

## Configuration / integration

All reads go through the shared config store, not a second credential database:

- `erp_cfg.base_url`: strict `https://DNS-name` origin (no port, path, query, userinfo); `site_id`; `token` (192 printable non-space bytes maximum).
- `device_cfg.device_id` (64 bytes max), `model` (48), `hw_rev` (32): restricted `[A-Za-z0-9_.-]` identifiers.
- `device_cfg.protocol` u8: **missing means 1** (strict v1). Only explicitly provisioned `0` permits legacy ERP migration. Unknown values fail closed. Missing v1 identity blocks new commands, but an already durable ERP receipt may still be delivered using the existing ERP identity.
- `cell_cfg.enabled` u8; `rx` i32 (must be 11), `tx` i32 (must be 12), `baud` u32 (9600..921600, default 115200); optional `apn` is retained configuration but **not applied to an unverified data path**. No EN/power pin is assumed. ML307R exclusively owns **UART2 (`UART_NUM_2`), GPIO11 RX / GPIO12 TX, default 115200 8N1** while enabled. UART0 remains the existing debug/flashing path; UART1 is reserved for future ADH ISP, not implemented here. Hardware owner must verify the actual harness and supply.

`erp_worker_start()` initializes gateway/session/modem and allocates the network task, but the task blocks on a notification before any ERP poll, receipt delivery, session exchange, OTA check or physical dispatch. Main must call `erp_worker_activate()` **once, only after boot-health/OTA rollback validation succeeds**. This allows task-allocation health testing without sending FC10 before an image might roll back. The activated worker owns all session operations. `network_manager_refresh()` selects only an available candidate. WiFi events invalidate generations immediately on lost/replaced IP. `server_session_ready()` is distinct from IP acquisition and modem registration. A failed application ACK also invalidates the generation and can trigger cellular selection when a separately verified adapter is bound. No network request is automatically replayed by the transport manager.

Network states: `INITIALIZING`, `WIFI_CONNECTING`, `WIFI_ONLINE` (link candidate only), `CELLULAR_CONNECTING`, `CELLULAR_ONLINE` (link candidate only), `SERVER_HANDSHAKE`, `SERVER_READY`, `NETWORK_UNAVAILABLE`, `RECOVERING`. The online link states do **not** authorize operations. The 60-second WiFi recovery interval only makes WiFi a candidate: an active cellular route/session remains intact. `server_session_tick()` automatically performs an independent candidate HELLO+REPORT exchange over WiFi using the same codec and credentials but a separate random session nonce/context. Failed probes preserve the active cellular session and defer for 60 seconds; only both validated candidate ACKs invoke `network_manager_confirm_wifi_recovery()`, invalidate old commands, switch route and establish a fresh active generation. Tests cover failed candidate preservation and autonomous successful cutback. No external manual confirmation is needed.

**Independent standalone WiFi retry:** a failed WiFi transport or application handshake starts a separate monotonic backoff of 1, 2, 4, 8, 16, 32, then 60 seconds, capped at 60 seconds on every subsequent failure (failure counter saturates at 7). Without a usable cellular fallback, selection is `NETWORK_NONE` before the deadline; both worker session ticks and direct transport posts are rejected without a request. There is no terminal fallback that can reselect WiFi early. At the exact deadline WiFi becomes eligible again. A changed/lost WiFi link epoch resets this standalone backoff; successful **WiFi** server readiness also resets it. Cellular success does not erase a failed WiFi attempt. The fixed 60-second cellular recovery-probe timer is independent: entering cellular starts that interval, failed candidate probes defer it for another 60 seconds, and WiFi epoch changes do not accelerate it or revoke a working cellular lease.

## Transport requirements

### Ethernet v1 enum compatibility (2026-12-04)

`status.transport` is exactly `wifi | ethernet | cellular | none`. It describes
the actual route used for that report (including an independently bound candidate),
not merely an available interface. Ethernet is never labeled WiFi; `none` means
`NETWORK_NONE`, not an unknown transport. Unknown internal transport values fail
snapshot construction, and the SDK still rejects unknown wire values. Ethernet
has no radio RSSI and reports `rssiDbm:null`; existing cellular diagnostics remain
cached modem facts, not evidence that the current route is cellular.

This is an enum-only **v1** extension, not a new field, endpoint, DTO structure,
ACK or protocol major version. **Upgrade the business server's SDK before enabling
device Ethernet reports:** older strict SDK versions reject `transport=ethernet`,
even with `version=1`. WiFi, cellular and none remain legal. Session, event durable
ACK, ERP expiry/idempotency and OTA authorization semantics are unchanged.
`network_transport_t` preserves `NONE=0`, `WIFI=1`, `CELLULAR=2` and appends
`ETHERNET=3`; `diagnostics.networkState` preserves all existing numeric values
(0..8 in the order listed above), with new Ethernet states appended only.

Every endpoint below uses HTTP POST, UTF-8 JSON, `Content-Type: application/json`, `Authorization: Bearer <same ERP token>`, and the **same origin**. Success requires HTTP 200 and the expected application body. Redirects are disabled, including same-origin redirects. TLS verification is not disabled. JSON bodies and recursion are bounded; duplicate identity/protocol fields and decoded NUL are rejected. No credentials appear in telemetry or logs.

Device v1 base: `/api/device/v1/`. ERP compatibility wire remains `/api/lockers/gateway/{siteId}/poll` and `/commands/{uuid}/result`.

## Two mandatory phases

### 1. DEVICE_HELLO → SERVER_HELLO_ACK

POST `session/bootstrap`, before ADH is available if necessary:

```json
{"version":1,"type":"DEVICE_HELLO","deviceId":"cabinet-gateway-1","model":"YN038","hwRev":"rev-a","firmwareVersion":"1.0.0","bootId":"32-lowercase-hex-random-bytes","generation":7,"sessionNonce":"32hex-session-random","requestId":"32hex-per-request-random","capabilities":["erp-e100","events-v1"]}
```

`bootId` is a fresh 128-bit random value per boot. All session random material uses the shared boot-seeded cryptographic DRBG, not an assumed RF-less hardware RNG; RNG failure revokes readiness and propagates an error. Successful WiFi startup explicitly sets `WIFI_PS_NONE` to keep the RF entropy source awake for allowed reseeding; this reliability/security configuration is not a battery/modem-sleep target. If that setting fails after RF start, `radio_active` remains truthful and main blocks network startup rather than relabeling RF off or enabling conflicting SAR entropy. `generation` is a local uint32 monotonically increasing invalidation epoch; zero is unusable, exhaustion locks out until reboot. The pair prevents a prior boot/transport ACK authorizing the current run. The server must authenticate device/site ownership from credentials, not trust a body identifier alone.

Required response:

```json
{"version":1,"type":"SERVER_HELLO_ACK","deviceId":"cabinet-gateway-1","bootId":"32-lowercase-hex-random-bytes","generation":7,"sessionNonce":"32hex-session-random","requestId":"32hex-per-request-random","sessionId":"server-generated-session"}
```

All echoes must match exactly, including `requestId` and `sessionNonce` in **both** ACK types. `sessionNonce` is fresh random 128-bit data per session generation/candidate; `requestId` is fresh random 128-bit data per HELLO, REPORT or heartbeat request. A stored ACK from the same boot/generation still cannot satisfy another request. `sessionId` is 1..64 restricted identifier bytes. A TCP connection, modem `OK`, HTTP 200 with invalid JSON, or this ACK alone **does not authorize ERP execution**.

### 2. DEVICE_SESSION_REPORT → SERVER_REPORT_ACK

POST `session/ready`:

```json
{"version":1,"type":"DEVICE_SESSION_REPORT","deviceId":"cabinet-gateway-1","bootId":"32-lowercase-hex-random-bytes","generation":7,"sessionNonce":"32hex-session-random","requestId":"32hex-per-request-random","sessionId":"server-generated-session","adh":{"online":false,"qualified":false,"busy":false,"firmwareVersion":0,"modelCode":0,"capability":0},"status":{"transport":"wifi","rssiDbm":-65,"uptimeMs":"12345","resetReason":1,"freeHeapBytes":123456,"events":{"durable":2,"staged":0,"storageError":0},"adh":{"online":false,"qualified":false,"busy":false,"firmwareVersion":0,"modelCode":0,"capability":0},"cellular":{"state":0,"simReady":false,"registered":false,"attached":false,"pdpState":"unknown","pdpContextCount":0,"activeCid":null,"ipv4":null,"ipv6":null,"rssiRaw":null,"rssiDbm":null,"rssiCached":true},"operation":{"last":null,"unknownCountBoot":0},"ota":{"enabled":false,"phase":"disabled","lastResult":262,"lastCheckMs":"0","runningRelease":null},"diagnostics":{"networkState":5,"cellularTlsCapable":false}}}
```

ADH status is truthful and may be absent/offline. The compatibility `adh` wrapper is copied from the same frozen `status.adh` object, not independently cached authority; identity is meaningful only while `qualified=true`. The unified snapshot also exposes actual free heap, WiFi RSSI or `null`, cached cellular CSQ (explicit `rssiCached=true`, unknown/disabled signal `null`), queue statistics or `null`, the latest shared ERP/local operation result and a saturating **boot-local** unknown count, and the actual OTA service state/policy. `operation.last=null` means no operation observed since boot; this is not persistent fleet/lifetime accounting. OTA `runningRelease=null` means trusted policy unprovisioned; no download percentage or successful reboot is fabricated. Cellular PDP readback is separate from PS attachment: `cellular.pdpState` is `unknown`, `inactive`, `active_without_address`, or `ready`; `pdpContextCount` is the number of readback contexts (0..16), not the number eligible for traffic. `activeCid` is 0..15 only in `ready` (otherwise `null`); CID 0 is valid, never an absent sentinel. `ipv4` and `ipv6` are validated addresses from the **first actual active context with an assigned address**, each `null` when absent/not ready. The full context array and query failure diagnostic remain available through the modem status API, not duplicated into the bounded 1536-byte session snapshot. SIM+registration+CGATT without an active addressed PDP is not an eligible cellular candidate; unknown/parse/query failure is fail-closed. No APN/CID activation or reconfiguration commands are issued. ADH changes trigger a fresh report rather than waiting only for the periodic heartbeat. Its absence does not prevent gateway authentication, event delivery or remote status reporting. New ERP operations still require independently qualified/nonbusy ADH at claim and final physical guard.

Required ACK:

```json
{"version":1,"type":"SERVER_REPORT_ACK","deviceId":"cabinet-gateway-1","bootId":"32-lowercase-hex-random-bytes","generation":7,"sessionNonce":"32hex-session-random","requestId":"32hex-per-request-random","sessionId":"server-generated-session","leaseMs":60000}
```

Integer lease 5000..120000 ms, measured with local monotonic clock **after** ACK receipt. Reports renew at half lease; expired leases invalidate the generation before another handshake. Only this ACK establishes `SERVER_READY`. Wrong/missing/duplicate fields, changed session ID, disconnect, TLS/transport failure, or 401/403/5xx revoke the generation. Old responses cannot revive it. Network time is needed for certificate validation and ERP UTC lease validation; SNTP is initialized by the worker. **Actual extra destinations:** WiFi SNTP uses `ntp.aliyun.com` and the modem-owned documented `AT+MNTP` UTC bootstrap uses `ntp1.aliyun.com` (DNS plus UDP/123), in addition to DHCP/DNS and authenticated HTTPS to the configured origin. This build must not be represented as zero-other-destination traffic. WiFi SNTP starts only when WiFi has an IP. The registered cellular owner bootstraps UTC via documented `AT+CCLK?` with strict date and quarter-hour time-zone parsing when system time is invalid, and falls back to documented TCP/IP §3.15 `AT+MNTP="ntp1.aliyun.com",123,1,10`, validated asynchronous completion and another CCLK read when needed; exact acceptance checks and tests are in the cellular implementation. Worker accepts a plausible retained/platform/registered-cell clock (2025+) instead of requiring a WiFi SNTP event. **Both plain SNTP and cellular network clock are unauthenticated time-bootstrap trust assumptions**, not cryptographic time proofs. TLS still verifies certificate time, chain and hostname; an invalid/unavailable clock blocks new ERP commands/TLS rather than bypassing verification. Making the inherited NTP hostname provisionable is a future configuration extension, not silently implemented here.

Phase bodies may gain optional fields in later minor revisions, but `version=1` and these required fields are strict. OTA manifest schema and signing are separately specified in OTA design.

## ERP compatibility, no physical replay

Default v1 must complete both phases before polling ERP. Explicit `protocol=0` is visibly a migration mode, **not two-phase**: only a valid authenticated ERP poll observed by the worker establishes legacy command readiness (receipt ACK alone does not grant new command authority); it does not silently downgrade on a v1 failure. Legacy mode disables v1 events and OTA.

Layering is deliberately one-way: Session may use Gateway's shared authenticated identity/post accessors, but Gateway does not include or call Session. Gateway is only bounded wire/parse/transport plus local network-generation binding; its `erp_gateway_command_is_current()` checks **UTC lease only, not authorization**. Worker owns the ready/explicit-legacy poll gate, observes validated legacy responses and combines command-generation equality, current network generation, session authorization and UTC lease again in its final physical guard.

ERP response retains `command.id/siteId/mappingVersion/holdMs/row/column/expiresAt`; only E100, 200ms hold and validated coordinates are accepted. A **local-only** generation is added after parsing. It is never accepted from server JSON. The final authorization guard checks current network/session generation, unexpired session lease and ERP command UTC lease, in addition to ADH state. A session generation change therefore invalidates already fetched commands.

The ERP durable receipt is committed `unknown` **before FC10**. A reset or ambiguous transport result is report-only: never resend FC10. Pending receipts are delivered even if the cabinet disappears or v1 device identity is missing. An ACK must refer to the exact UUID and terminal operation status. Network failure retries only the receipt, not the physical operation.

The ERP safety owner extends the journal with bounded durable UUID history and a lease expiry watermark. Server contract is indispensable: a UUID has immutable command contents **and immutable expiresAt for its entire lifetime**, expiresAt leases are strictly ordered as assumed by the watermark, terminal operations are never leased again, and duplicate results are idempotent. Bounded history is **not unlimited dedup against a malicious authenticated server rewriting very old UUIDs/expiry after eviction**. Physical transmission authorization is linearized by the shared ADH/HX transport guard; software checking is not a promise that a radio disconnect after transmission can undo a sent byte.

## Durable events

POST `events` only after v1 ready. One durable event per attempt, oldest first:

```json
{"version":1,"type":"DEVICE_EVENT","sessionId":"server-generated-session","generation":7,"id":"32hex-installation-0000000000000001","sequence":"1","uptimeMs":"12345","eventType":4,"encoding":"hex","payload":"7b7d"}
```

Sequence/uptime use decimal strings to preserve uint64 precision. Payload is exact length-delimited journal bytes encoded hex, not assumed to be a NUL-terminated JSON string. Server idempotently stores by the **full event ID**, then responds:

```json
{"version":1,"type":"EVENT_ACK","sessionId":"server-generated-session","generation":7,"id":"32hex-installation-0000000000000001"}
```

Only exact positive ACK under the current session removes the durable head. Wrong/stale/duplicate ACK cannot remove another event. Upload failure or transport switch retains the same ID. The journal producer path is zero-wait RAM staging, not guaranteed durable until writer commit; bounded queues retain old durable records and reject new data when full. Lost ACK may duplicate an upload, never silently delete a record.

Type codes: 1 boot, 2 WiFi, 3 cellular, 4 network, 5 session, 6 ADH link, 7 ADH identity, 8 operation, 9 OTA, 10 error.

## OTA shared stream

`https_ota_transport()` uses the same configured origin and bearer credential, certificate bundle and hostname validation. It rejects other origins, embedded fragments/backslashes/control bytes, redirects and non-200 responses. Open requires a ready authenticated session; the OTA caller verifies the signed manifest **before opening**. Each read and final `valid()` checks the captured network generation/route plus a fixed total **15-minute download deadline**. A prevalidated signed manifest authorizes this bounded download independently of the much shorter control-session lease; an OTA transfer never extends physical-command rights. Thus multi-minute cellular images do not fail merely because the control heartbeat is paused in the synchronous installer. Route/generation change or 15-minute expiry still aborts. A short/incomplete stream is an error, not EOF success. Signed target/hash/length/native image validation is owned by OTA, not replaced by TLS.

## Real ML307R source evidence and module-owned TLS boundary

Trusted source is the repository's original `hardware/yn028-ml307r/vendor/野牛-YN028-ML307R-AT.zip`, SHA-256 documented in its README. Extractor is reproducible but generated manual copies are not retained in the worktree.

- Repository `AT_Commands_Reference_Guide_4G_Series_V1.7.0.pdf`: §§6.3 CSQ, 7.1 CGDCONT, 7.3 CGATT, 7.5 CGPADDR, 7.9 CEREG, 8.1 CPIN. PDP qualification is additionally checked against the official [OneMO 4G AT reference V1.8.1](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1189/AT_Commands_Reference_Guide_4G_Series_V1.8.1.pdf), §7.4 CGACT pp94–95 and §7.5 CGPADDR. The UART2 worker sends AT, ATE0, CPIN?, CEREG?, CGATT?, read-only CGACT?, parameterless read-only CGPADDR, CSQ with bounded lines/timeouts and capped retry. A successfully queried actual active CID with valid IPv4/IPv6 is mandatory; unknown, inactive, missing address and malformed/query-error states remain distinct and ineligible. Unsolicited registration loss never means command success. It does not auto-enter PIN, write CGACT activation, write CGDCONT, guess APN, or assume CID1.
- `HTTP_HTTPS用户手册_V6.0.5.pdf`: §§3.1..3.10 real dialect `MHTTPCFG`, `MHTTPCREATE`, `MHTTPHEADER`, `MHTTPCONTENT`, `MHTTPREQUEST`, `MHTTPREAD`, `MHTTPDEL`, `MHTTPTERM`; §4.2 HTTPS uses `MSSLCERTWR`, `MSSLCFG="cert"`, `MSSLCFG="auth",1,1` and `MHTTPCFG="ssl",0,1,1`. Cached completion is `+MHTTPURC: "recv",id,status,header_len,body_len`, body reads `+MHTTPREAD: id,1,unread,length,<exact binary bytes>`; `OK` alone is not request completion. Receive state machine tests include payload newlines and `OK` text, malformed lengths, unrelated IDs and error URCs.
- `SSL用户手册_V5.1.0.pdf` pp15–17: `auth` default **0/no identity authentication**; `ignorestamp` default **1/ignore certificate timestamp**; `ignoreverify` default 0; TLS1.2 is version3. Merely enabling SSL is insecure. The command list/parameter definitions do **not specify SNI, DNS-name-to-SAN/CN matching, or guarantee hostname verification**. CA-chain verification alone cannot authenticate the configured server hostname.

Before replacing the implemented ESP-side TLS with module-owned TLS, supplier acceptance would be needed: exact installed ML307R firmware version; documented hostname verification/SNI behavior and configuration; successful correct-host test plus rejection of wrong-host, wrong-CA, expired/not-yet-valid certificates; trustworthy module UTC provisioning; bounded redirect/header/body behavior; certificate install/readback/update semantics and a recorded UART transcript. Until those properties are established the **module-owned TLS** path cannot be bound. This does not block the alternative ESP-side mbedTLS-over-AT-TCP implementation, whose code, TLS-negative tests and hardware validation must be evaluated separately; `ml307_at_https_available()` reports the integrated adapter's actual availability, not that registration alone authenticates a server. This is a concrete blocker for one protocol path, not evidence that every secure cellular implementation is impossible.

## Tests

From repository root in WSL:

```sh
sh firmware/esp32/esp32_002_local/tests/test_network_session.sh
```

The runner additionally advances the production C monotonic clock through no-cell WiFi failure delays 1/2/4/8/16/32/60/60/60 seconds, verifies repeated worker ticks and direct POSTs emit **zero** requests before each deadline, exact-deadline eligibility, successful WiFi-session reset, WiFi-epoch reset and malformed-ACK backoff. Cellular probe tests separately verify failed probes retain the generation/session, wait another full 60 seconds, and do not cut back on an epoch change. The runner requires `CJSON_DIR` pointing to a cJSON source checkout, or `IDF_PATH` set by sourcing ESP-IDF; it has no machine-specific fallback. Set `CFLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer'` for the sanitizer run (also passed here). It additionally performs 10,000 actual session invalidation/recovery cycles with a stale-generation guard assertion after every recovery, plus RNG-failure revocation and rich-snapshot/exact-event-ACK checks. The runner also extracts the actual production worker loop/activation function verbatim and compiles it against RTOS/I/O mocks to verify the boot-health activation barrier, strict/explicit-legacy poll gates and pending-receipt-only flow. The separate journal tests compile the actual final worker guard/execute path to ensure a valid wire lease without session authorization can never reach FC10. Compiles real production C with `-std=c11 -Wall -Wextra -Werror` and mocks only OS/HTTPS/config/journal boundaries. Covers both ACK phases, IP-without-server, wrong/duplicate ACK, in-flight disconnect, stale command generation, lease expiry, injected verified cellular fallback without request replay, 60s recovery-candidate hysteresis without dropping active cell, independent two-phase WiFi probes with failed-probe preservation and autonomous cutback, request-ID/nonce tampering rejection, explicit legacy mode, CPIN/CEREG/CGATT/CSQ URCs, real cached-HTTP frame completion/length/error handling. ESP-IDF firmware matrix and hardware/server acceptance remain separate evidence.

### 黄浦 R21 有线重连时序

在已认证的有线会话内，复用连接的业务请求出现读写故障后，原请求重试经新连接取得有效回复时，下一次常规 READY 可携带 `status.diagnostics.coldRetry`。记一次必须满足当前网口世代和原会话租约仍有效，且应用已验证领取回复或对应命令 ID 的终态回执。两个累计数仅存于 RAM，到达 uint32 最大值后饱和。设备重启后重新计算。

```json
{"coldRetry":{"n":[3,1],"last":["poll",2,2500,250,140,45,45,2935]}}
```

`n` 依次是本次启动内符合上述条件的 poll、result 次数。没有首个样本时字段缺省。`last` 依次包含操作、该请求的尝试序号（首次为 1）、主 DNS 耗时、备 DNS 耗时、TCP 与 TLS 握手合计耗时、开始应用层读取到首个正长度解密 HTTP 数据的时间、开始应用层读取到通过业务校验的时间、本次成功冷尝试开始到业务校验的总时间。单位均为毫秒，未进入或未观察到的阶段为 -1。DNS 计时从尝试对应已配置解析器至该次查询结束，包含实际等待时间。首个解密字节可以来自 HTTP 标头。最后三个耗时有重叠，不能相加。

同一 READY 可能被查询多次，应按启动和 READY 租约更新时间去重。两次 READY 之间若有多次恢复，`n` 保留累计次数，`last` 只保留最近一次。冻结、取消和证书失败的请求仍可通过既有故障诊断查看。

### 黄浦 R22 有线 TLS 1.2 重连对照

对同一 ERP HTTPS 域名、443 端口，只有获得串行 ERP 连接所有权并携带设备凭据的 W5500 请求，才能通过原生 TLS transport 借用上一条已经验证过的 TLS 1.2 会话。首次连接通过原有 CA、域名和时间检查，收到完整 HTTP 200 后导出一份内存会话。遇到有线连接需要重建时，TLS ClientHello 可携带保存的 session ID。入口不接受时，客户端在这一次握手中照常验证完整证书。每次新 TCP 连接仍须完成握手，此机制不会重发 HTTP、领取或开门指令。

R22 的缓存最多 5 分钟，R23 最多 1 小时，成功恢复不会延长这个时间。可使用期限还受已验证证书链的起止时间约束。下次使用前检查域名、端口、网口会话与路由世代、墙上时钟及单调时钟；认证拒绝、证书错误及未能确认原因的冷握手失败会清除缓存。R23 遇到 SDK 明确标记的 TCP 连接失败或连接超时，且网口、路由和 TLS 校验均正常时，保留已有缓存。缓存只在 RAM，重启后重新验证。局域网配置探测、独立调用、Wi-Fi、蜂窝和 OTA 文件流不借用这个缓存。R21 的八个 coldRetry 字段、原 POLL/RESULT 读取预算与原订单期限继续适用。

**辨别尝试和实际恢复。** TLS 1.2 的 ClientHello 提供既有非空 ID，只证明客户端尝试恢复。服务端接受的连接可在其第一条 HTTP 请求的 Nginx 日志看到 `$ssl_session_reused` 为 `r`；其余为 `.`。同一 TCP 连接上的后续请求不可重复算作新握手。固件在 HTTP 200 后比较通过 Finished 校验的协商 ID 与密码套件，可打印 `TLS1.2 session ID restored` 或 `TLS1.2 full handshake after offer`。只观察握手状态，不记录 ID、会话密钥、票据、令牌、客户或柜门信息。R21 原生冷连接时序仍用于比较实际时间。

项目基于 ESP-IDF 5.5.6。含客户端会话选项的纯有线构建会按 SHA-256 匹配两个 SDK 源文件，在构建目录应用 `tools/tls-resume/idf-5.5.6.patch`。原生 TLS context 只在创建时导入一次 session，后续异步 WANT_READ/WANT_WRITE 继续原握手；应用层的自定义 HTTP transport 不参与原生句柄转换。重新配置时会校验源文件，不修改 SDK 安装。关闭 `CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS` 可以在相同源码上构建无会话缓存的对照。

在该版本 IDF 的宿主 mbedTLS 3.x 静态库就绪后，设置 `IDF_PATH` 和 `ML307_MBED_BUILD`，运行 `python3 tests/test_tls_resume.py`。独立的本机 TLS 1.2 服务端关闭 tickets，测试正常/恢复/服务端拒绝后完整握手/证书错误、网络变化和会话释放。加 `--reproduce-upstream` 可复现该 SDK 未修订时配置会话在非阻塞第二次握手回调失败。真实 ERP HTTP 生命周期的清理和超时通过 `tests/test_ethernet_https.py` 验证。

R23 在同一 ERP 的有线带票据取任务请求中可附带 `X-ADH-Poll-Sent-At-Ms`（13 位 UTC 毫秒）。每笔 HTTP POST 在 DNS 完成、调用 perform 前读取一次，涵盖可能发生的 TLS 握手。RTC 未就绪时省略，请求完成后清除。服务端将它用于首笔恢复查询的新鲜度判断；回执、其他接口和旧版空查询不携带此头。
