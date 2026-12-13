# Issue #20 — native W5500 / Ethernet-first runtime

## Scope and review base

Software qualification is separate from hardware acceptance. **Ethernet is off by default; every hardware result is NOT_RUN.** Do not flash these artifacts.

The independent branch starts at PR #16 HEAD `92c77a61d727b55283a004f281535c33978f2deb538eedb9921a20ae392c462a`. Owner explicitly amended Issue #20 §2.1 in the execution conversation: integrate #18 on this independent #20 branch, without merging or modifying #16. The prerequisite is adapted cherry-pick `1d6677dade4b042e8d14b7007b997e1cf12653656ab9de44b7405ff38959352a`, from #18 `846c9b327a774c2264409a74c4d16899528aa1d5fe86a9b315ceb1634c095124`. The two test conflicts preserve the newer preverify/verify count and persistent AP-key checks. No concurrent #17 writer remains.

The prerequisite's pre-existing portal cleanup does not change CSP, nonce or resource embedding. Ethernet commits do not change [the page](../main/provisioning.html) or [the portal implementation](../main/provision_portal.c). Issue #21's animation defect remains out of scope. Original PR histories and upstream branches are not rewritten.

## One owner, existing protocol

[Network Manager](../main/network_manager.c) remains the only route arbiter. Priority is Ethernet → WiFi → ML307R → NONE, subject to link qualification and the existing retry rules. Existing transport values NONE=0, WIFI=1, CELLULAR=2 and states 0..8 are unchanged; ETHERNET=3 and ETHERNET_ONLINE=9 are appended.

- Ethernet link alone is not ready. The [driver](../main/ethernet_link.c) requires link plus a usable DHCP IPv4 address. Its boot-local physical epoch never wraps. A native lwIP ext callback immediately invalidates on address/netmask/gateway changes, including a zero-address interval followed by the same address. This is necessary because native LOST_IP is delayed by default for 120 seconds. A matching GOT_IP event can establish a new epoch. The IPv4-valid callback can also establish one when lwIP confirms a DHCP-supplied address, including when the ESP-IDF event queue drops GOT_IP.
- Without an authenticated active route, eligible Ethernet enters the ordinary two-stage Session path. Server failure uses Ethernet's independent 1/2/4/8/16/32/60-second capped retry and permits the existing lower route fallback.
- With an authenticated lower route, [Session](../main/server_session.c) uses its existing codec with a separate candidate context, raw RNG failures local to that candidate, and prospective generation `active + 1`. Both HELLO and REPORT ACKs must exactly match. No default route is changed during these requests.
- Only after both ACKs and physical/base-generation rechecks does the worker select Ethernet's default netif and CAS the unified generation. The candidate becomes active directly; there is no third handshake. A setter-time link/base-generation change rejects the candidate and restores the old default. The old Session and commands cannot authorize against the new generation.
- Failed candidates preserve the old authorization, id and generation if those remain valid; no physical POST or event is automatically replayed. Natural lease expiry is not extended by a candidate probe.
- WiFi's original standalone retry and cellular's 60-second WiFi probe clock are unchanged and independent. Unused WiFi disconnect/IP events no longer invalidate an active Ethernet Session. Physical epochs are checked by command and stream guards before the worker advances the numerical unified generation; stale authorization is already invalid during that interval.
- Generation exhaustion locks out at zero until reboot. No wrap to an old lease is permitted. Explicit legacy protocol=0 behavior is retained; autonomous authenticated candidate promotion requires protocol=1, never automatic legacy downgrade.

The server must retain coexisting pending/ready Sessions as already required by [the storage contract](../../../../sdk/server/STORAGE.md). The SDK regression proves that a generation+1 candidate Bootstrap followed by rejected Ready leaves the old Session and its event/ERP/OTA flow intact.

## Native interface affinity, HTTPS and OTA

[Native HTTPS](../main/erp_https.c) is shared by Ethernet and WiFi; cellular keeps its unchanged ESP-side mbedTLS transport. With W5500 support enabled, DNS UDP and TLS TCP bind explicitly to the selected netif and physical epoch. Candidate requests never temporarily change the default route or global DNS servers. The per-netif DNS cache is enabled through the native SDK option.

The narrowly scoped DNS request accepts IPv4 DNS/A, bounded 512-byte UDP responses and at most 16 ordered A/CNAME answers. TC/TCP-only, IPv6-only, malformed or unavailable selected-interface DNS fail closed, with no cross-interface fallback. Numeric connection URLs pin the answer while SNI, certificate name and Host remain the original DNS authority. CA bundle, chain, date and hostname checks remain enabled. A POST retains the existing ≤5-second DNS plus 20-second native TLS/HTTP budget. Time bootstrap remains unauthenticated SNTP/modem time; an invalid clock does not bypass certificate verification.

Both provisioning's diagnosed POST and its DNS check force WiFi, even when Ethernet is the active default. Native OTA checks route, unified generation, physical epoch and its original 15-minute grant. Each enabled-native read has a 1500ms ceiling within that grant. Missing bytes, link changes, timeouts and stale generations fail; command leases are not extended by the OTA grant.

## Startup and local maintenance

[Main](../main/main.c) initializes the common netif/event loop before the optional driver, including boots without WiFi credentials. Ethernet errors are logged and do not stop WiFi/cellular startup. Default-disabled behavior is unchanged.

In an ERP-enabled profile, a saved, protocol=1 device/server identity with no WiFi credentials gets at most five seconds for Ethernet DHCP before normal missing-WiFi admission. The [existing provisioning owner](../main/wifi_provisioning.c) only skips automatic WiFi maintenance if identity, all saved server fields and actual Ethernet IP are present. Identity alone never hides first setup. Physical maintenance remains available under its existing admission rules. Slow DHCP/cable insertion after the finite opportunity may still enter the original bounded AP window; this is not a second onboarding runtime.

The optional [private-lab HTTP service](../main/local_http.c) remains WiFi-scoped: when Ethernet support is enabled its accepted-socket callback validates STA address/subnet and binds the socket to STA before HTTP/token parsing, retaining the accept epoch for subsequent requests. Native HTTPD still has an ANY listener: this is **not** listener-level binding or a SYN firewall, and pre-accept data can already be queued. Overlapping/aliased LAN addresses and actual ingress behavior remain Owner hardware/network qualification items. All existing per-request authorization and maintenance checks remain.

## Configuration, profiles and hardware gate

See [the evidence-based hardware mapping and Owner checklist](ETHERNET_HARDWARE.md). Do not copy synthetic compiler fixture GPIOs into a device configuration.

[Ethernet Kconfig](../main/Kconfig.ethernet) has separate software and Owner hardware-confirmed gates, both default off; every GPIO defaults to -1. INT=-1 uses native bounded polling. SPI host is exclusive: an occupied bus is not taken over or freed. MAC comes from ESP_MAC_ETH and must differ from STA. Callbacks do not run TLS or change routes.

| Profile | Default W5500 | Qualification purpose |
|---|---|---|
| production / ERP | off | existing strict gateway, no guessed wiring |
| lab | off | private WiFi-only local-control default |
| combined | off | existing ERP plus explicit lab default |
| recovery | unchanged / absent | separate small read-only project; no Ethernet dependency |

An additional **external compile-only** combined fixture enables native W5500 code and the hardware gate with synthetic GPIO values. It is never executed and is not wiring advice. It proves enabled code compiles/links, not module presence or operation. Default-off builds alone would not prove this.

No partitions, flash size, release counter, ML307 UART/PDP/APN/TLS, E100 coordinates/hold/ACK semantics, HX118 path or ADH firmware are changed. Normal applications still belong in 2MiB OTA slots; the retained factory slot is 1MiB. **Never run runtime default idf.py flash.**

### Known native SDK boundary

IDF5.5.6's native W5500 SPI constructor can lose its SPI device handle if its internal semaphore allocation fails after adding the device. Local cleanup then cannot free that occupied bus. The application retains ownership/fails closed rather than deleting in-use resources; retry may require reboot. Fake-SDK constructor-NULL tests do not certify cleanup of this upstream internal OOM. This task does not fork the SDK or add a second SPI/W5500 implementation to hide it.

## Reproducible software qualification

Run [the complete host matrix](../tests/run_all.py) with the installed SDK cJSON/native crypto prerequisites. It retains every existing runner and explicitly includes the #17 real ConfigStore/Session integration plus:

- [real driver C and SDK-boundary faults](../tests/test_ethernet_link.py), including zero/same-IP recovery without the delayed LOST_IP event;
- [real native HTTPS/OTA C](../tests/test_ethernet_https.py), including interface/DNS isolation and malformed DNS;
- [real Manager/Session/Gateway/Telemetry C](../tests/test_ethernet_session.py), including the full old 10,000-cycle harness, both lower routes, exact retry deadlines, prospective ACK promotion and the generation limit binary;
- real controller and local-HTTP on/off variants; real WiFi callbacks with gateway on/off; original crypto, provisioning, receipt/journal, TLS and mutation gates.

The [SDK](../../../../sdk/server/README.md) adds only `transport=ethernet`; DTO shape, ACKs, endpoints and protocol major stay unchanged. **Upgrade the old strict server SDK before enabling Ethernet telemetry.** Typecheck/build/all SDK tests and actual Node→C canonical/RSA verification must be rerun on the final source.

Use [the recorder](../tools/record_validation.py) against a clean committed tree and [the five-profile builder](../tools/build_matrix.py), writing logs/artifacts outside the repository. Final delivery records exact commit/tree, actual commands/exits, environment, unchanged-source checks, log/artifact hashes and each image size. Prerequisite/iterative logs are separate and never relabelled as final-commit evidence. No host, loopback or cross-build result is hardware PASS. No flash, COM/serial, eFuse, deployment, merge or Actions operation is authorized.

## 黄浦现场纯有线配置（huangpu-20261212-r12）

使用 W5500 领取 ERP 任务。已经通过 ERP 认证的有线连接出现一次传输错误，或服务器明确返回 401、403、5xx 时，固件记录请求类别、耗时、ESP 错误和 HTTP 状态。首次故障在下一次 1 秒检查时申请安全重启。柜控执行、维护升级或配置窗口会推迟重启；在此之前已恢复认证则取消这次过时的请求。

正常 ERP 请求共用 8 秒的 DNS 和 HTTPS 时间预算。成功认证会清除有线重试的累计次数，验证成功的业务轮询也能证明链路正常。轮询不能延长认证会话的租约。

冷启动或首次静默失联，45 秒仍无有效应答时重启。重启后仍持续失联，依次等 60 秒、90 秒，后续保持 90 秒。连续 60 秒收到有效应答且相邻应答间隔不超过 10 秒后，再次出现确认的故障会重新走首次快速重启。开柜操作和回执沿用原有日志与去重流程。

## 黄浦现场纯有线配置（huangpu-20261213-r13）

2026-12-13 现场 R12 出现过约 8 秒的业务 HTTPS 超时。同一启动中，重新认证有时能恢复服务。R13 在一次超时后释放失败的 HTTPS 客户端，撤销当次会话，通过原有的 bootstrap 和 ready 两次认证应答重新建立会话。有 IP 时，工作线程每 500ms 检查现有重试时钟。原 POST 不会自动重放。此前已经执行或结果未知的指令按已持久化的 UUID 和租约水位处理，只补报已有结果。

**重启条件**　连续没有已验证的 ERP 应答，第一次等待 45 秒，重启后仍持续失联则等 60 秒，以后每次 90 秒。另有业务检查，防止 ERP 心跳正常却长期领不到指令：实际业务轮询连续失败达到同一阈值，并且有至少两次失败、最近一次在 15 秒内时，才申请重启。两个失败之间间隔超过 35 秒会重新计时；业务轮询成功立即清除此状态。惟有健康应答累计跨度 60 秒、相邻间隔不超过 10 秒且业务未持续失败，才解除连续重启限频。保护仍包括开门、持久化去重、维护/OTA 的互斥和配置窗口。

**设备事件**　网络类型为 4。遇到传输失败或 HTTP 状态不为 200 时，最多每 30 秒提交一条 `wired_request_failed`，包括请求类别、ESP 错误、HTTP 状态、总耗时、最后可观察阶段、是否复用同一 HTTP 客户端、DNS 耗时/错误、TLS 错误/证书标志、HTTP 正文已收字节数和被限流的失败数量。新建连接阶段 `connect_tls` 覆盖 TCP 与 TLS，单凭该标记无法确定具体是哪一层失败。`http_sdk` 表示未能定位到更细的原生传输操作。每约五分钟的 `wired_poll_summary` 汇总轮询数量、HTTP 成功数、失败数、至少 2 秒的成功请求数、成功请求耗时均值和最大值；没有正常轮询就不会产生连续窗口。队列满时诊断可能缺失。

动作类型为 8。来自 ERP 的既有动作事件携带 `commandId`、`row`、`column`、`outcome`、`adhMs`（含控制板身份核验的实际调用耗时）、`fc10Ack` 和 `mechanical_confirmed`。`fc10Ack=true` 表示收到且校验通过指定的 FC10 正常响应。现场无门磁，因此始终按机械状态未经确认记录。采样与日志不发开门指令。网络与开门事件均未包含口令、Bearer Token 或原始 HTTPS 正文。
