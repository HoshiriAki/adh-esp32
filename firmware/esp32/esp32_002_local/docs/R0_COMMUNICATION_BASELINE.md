# R0 通信、物理执行与持久化契约

## 1. 范围、精确身份与证据等级

本文是**既有实现的源码契约**，不是新协议设计或部署许可。核对基线为 `esp32-integrated-development`：commit `62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921`，tree `c1dfe4008c75f3e4aa9cdd8a1ab02fb250c91d08941d87016655bcb5791fa81f`；PR #23 source 为 `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc`。以下 S 编号在末尾同时给出源码相对链接与不可变 **pin62** 链接，不能用历史文档替代该源码。

- 本文编写只做静态阅读和文档自检，**未运行 tests/build，未访问设备或私有材料**。
- Root 已有本轮 R0 执行结果：25 个顶层 Host 命令中 **20 PASS / 5 FAIL**；ESP-IDF **5.5.6** 黄浦 profile build / artifact / integrity **PASS**。这不是 25 项全绿，更不是硬件验收；命令、日志、哈希和失败解释统一见 [R0 验证](R0_VERIFICATION.md) 与 [机器证据](R0_EVIDENCE.json)。
- 历史归档仅记录一次有线单格 365 ms；不能提升为 40 格全覆盖、蜂窝/WSS 长稳或 OTA 断电资格。[现场归档](../release/huangpu-20261205/README.md)；当前设备镜像/NVS 未读回，状态 **UNKNOWN**；本轮硬件 **NOT_RUN**。
- 工作包、差距、移交分别见 [R0 工作包](R0_WORKPACKAGE.md)、[实现差距](R0_IMPLEMENTATION_GAPS.md)、[迁移交接](R0_MIGRATION_HANDOFF.md)。本文不修改这些文件。

## 2. 当前 HTTP polling 与未来 WSS 必须分栏

| 当前 pin62 实现 | 后续目标，尚未实现 |
|---|---|
| Worker 调用 `erp_gateway_poll()`，POST 领取命令；默认循环等待 2500 ms，成功非蜂窝 poll 将本次等待设为 500 ms；完成并确认回执后可以直接进入下一轮。[S1](#s1) | R3 才用 WSS 全双工替换生产轮询；**不保留 HTTP polling fallback**，也不把旧回归夹具变成兼容生产入口。 |
| 原生 HTTPS 可复用顺序 ERP 连接；同 origin、有效 route/generation/physical epoch、空闲小于 15 s 等条件限制复用；旧 socket 失败不自动重放 POST。[S4](#s4) | HTTP/1.1 keepalive 不等于 WebSocket。当前无已实现的 WSS Upgrade、消息收发 owner、Ping/Pong、WSS 重连参数或 WSS delivery ACK。不得给它们填“已启用”。 |
| 应用报告在 session lease 半程续租；这是 HTTP 报告，不是 WebSocket 心跳。[S3](#s3) | R3 心跳/重连及消息信封需要独立实现与故障验证；RFC 仅是目标参考，不是当前代码证明。 |

阶段边界：R0 固化事实和失败证据；R1 模块化；R2 自主身份/enrollment；R3 WSS；R4 OTA/Recovery 资格；R5 集成长稳。不得在 R0 提前改实现。目标约束见 [全双工契约](ADH_FULL_DUPLEX_COMMUNICATION_CONTRACT.md)。公开目标参考仅需 [RFC 6455](https://www.rfc-editor.org/rfc/rfc6455)，不把它当成固件已实现证据。

## 3. 身份与认证：预置字段不是自主注册

当前 `device_cfg.device_id/model/hw_rev/protocol` 来自 Config Store；缺失 protocol 默认 1，只有显式 0 才进入 legacy，未知值拒绝。`deviceId` 是**预置软件字段**，不是硬件根身份，也不是自主生成的 Device Instance ID。随机 bootId/sessionNonce/requestId 和事件 installation ID 各有独立寿命，均不能冒充设备 enrollment。[S2](#s2) [S3](#s3) [S9](#s9)

同一远端身份是 `erp_cfg.base_url/site_id/token`：严格 `https://DNS-name` origin（不含端口、路径、IP literal、userinfo、query 或尾斜线），Device Access Key 在存储校验中为 32–192 个非空白可见 ASCII 字节。远端使用 `Authorization: Bearer …`；本地维护 token 独立，不能与远端 token 相等。源码存储限制是 device ID 64、model **32**、hw_rev 32 字节；Session 的 model 接收缓冲区较大不扩大存储上限。[S2](#s2) [S5](#s5)

没有实现远端首次注册、自动领 key、硬件认证、制造注入闭环或远端旋转信任根。门户验证候选连接也不是 enrollment。不得发布真实 identity/key/NVS 值；只记录字段、资格和 UNKNOWN。完整操作与风险复用 [配置专项](CONFIGURATION.md)。

## 4. 双 ACK、lease 与世代

### 4.1 v1 两阶段授权

1. `DEVICE_HELLO → SERVER_HELLO_ACK`，POST `session/bootstrap`。
2. `DEVICE_SESSION_REPORT → SERVER_REPORT_ACK`，POST `session/ready`。

两 ACK 均验证唯一字段、version/type、deviceId、bootId、generation、sessionNonce、requestId 和 sessionId 格式；REPORT 还必须保持已获 sessionId，并提供整数 `leaseMs ∈ [5000,120000]`。租约从 ACK 收到后的本地单调时钟计时，在半租约报告续期；**仅 HELLO ACK 不允许物理执行**。ADH 离线可如实认证上报，但新命令仍需 ADH online/qualified/not busy。[S3](#s3)

bootId 每次启动更新；sessionNonce 区分会话/候选，requestId 区分每次请求。generation 是本地失效世代，不从命令 JSON 接受；0 不可用、耗尽锁定至重启，不回绕。链路/IP/route 或有效性改变、TLS/传输失败、401/403/5xx、错误应用握手 ACK、lease 到期会使授权失效；旧响应不能复活它。[S3](#s3) [S6](#s6)

### 4.2 断线取消和重试的实际边界

- Manager 每个 POST 只派发一次；派发前后检查世代。原生与蜂窝路径都不自动重放失败请求。错误/取消表示交付可能未知，不表示业务可重做。[S4](#s4) [S6](#s6) [蜂窝专项](CELLULAR_TRANSPORT.md)。
- Ethernet 与独立 Wi-Fi 服务器失败回退使用各自 1/2/4/8/16/32/60 s 上限退避；蜂窝期间 Wi-Fi 恢复候选另有 60 s 时钟。候选双 ACK 成功且链路/base generation 复核后才提升；候选失败保留仍有效的旧会话，不能延长旧 lease。[S3](#s3) [S6](#s6)
- 通用优先级 Ethernet > Wi-Fi > Cellular；现场 `CELLULAR_ONLY` 将 runtime Wi-Fi epoch 置零，**Ethernet > Cellular 为唯一 fallback**。维护 AP/候选 STA 不得偷变成 ERP 运行路由。[S6](#s6)
- “断线取消”是撤销后续授权、终止受世代约束的请求/流，不是撤回已提交的 USB 字节或保证 UART 边沿瞬时取消。[S8](#s8)
- 显式 protocol=0 仅是既有迁移模式：真实有效 poll 响应建立 legacy readiness，回执 ACK 不授予新命令权利；v1 失败不自动降级。R3 不得据此保留 polling 回退。[S1](#s1) [S3](#s3)

## 5. 命令生命周期、ReceiptACK 与 UNKNOWN

### 5.1 命令资格与有限去重

命令仅接受小写标准 36 字符 UUID、相同 siteId、`mappingVersion=E100`、holdMs=200、row=1..10、column=1..4 和严格 UTC 毫秒 expiresAt。命令当前性要求系统 UTC 至少 2025 年、`now < expiresAt` 且剩余 TTL **不超过 17000 ms**；17 s 是允许的剩余寿命上限，不是送达或开门时延 SLA。Worker 的发送 guard 还合并 quiesce、命令世代、当前网络、session lease 和 UTC 当前性；仅调用 parser/UTC predicate 不等于授权。[S1](#s1) [S5](#s5)

持久化顺序：

```text
有效新 UUID / expiry > watermark / 最终资格
  → commit UNKNOWN + pending（失败则不动作并停止 worker）
  → ADH/HX118 最终 guard → 单次 FC10
  → commit 实际结果（失败仍以先前 durable UNKNOWN 保守补报）
  → report pending → 精确服务器回执确认 → commit pending=false
```

ERP journal 在默认 NVS `erp_ops/last_claim` 单 blob 中维护版本 2、最新结果/pending、**64 UUID history + expiryWatermark**。保留窗口内 UUID 已消费，即使 expiry 被改也只补报；第 65 个不同 UUID 淘汰最老项，不清 watermark。服务器必须保证同 UUID 内容和 expiresAt 终身不可变、claim 的 expiry 严格递增、终态/未知动作不再重新租出、重复结果幂等。不能防止恶意认证服务器在淘汰后给很老 UUID 改成更高 expiry；不是无限去重或物理 exactly-once。[S1](#s1) [S7](#s7)；复用 [ERP 去重专项](ERP_DEDUPLICATION.md)。

### 5.2 当前 ReceiptACK 校验边界（不可写得更强）

“ReceiptACK”在此是说明用语，**当前 wire 没有名为 `ReceiptACK` 的 v1 消息**。设备 POST `commands/{uuid}/result`，body 为 outcome (`accepted/not_sent/unknown`)。代码成功条件是认证请求获得 HTTP 200，响应 JSON 含唯一 `operation`，其 `id` 与所报 UUID 相同，`status` 是 `completed | failed | needs_review` 之一。[S5](#s5)

当前并**不**额外校验回执响应中的 sessionId、generation、bootId、requestId、siteId、echoed outcome，也不把 `accepted→completed` 等映射绑定为校验条件。Manager 仍做请求世代和传输检查；这不等于回执 body 有更强的身份绑定。pending 可在 v1 device identity 缺失或 ADH 消失时使用既有 ERP 身份补报；只有 report 返回成功且 pending=false 落盘，才完成本地回执清理。[S1](#s1) [S5](#s5) [S6](#s6)

### 5.3 物理结果不能混淆

- `ACCEPTED`：得到合法 FC10 接受 ACK；**不等于门已机械打开或门磁确认**。
- `NOT_SENT`：有明确未提交证据；`BUSY/REJECTED` 在本地保留语义，ERP worker 将它们映射为 not_sent。
- `UNKNOWN`：可能已发送，ACK 缺失/损坏、传输歧义或持久化中断均不能证明未动作。只重试报告，**绝不恢复或重放物理动作**；新用户动作需要新 UUID，不得自动把 UNKNOWN 转成重试。[S1](#s1) [S8](#s8)

## 6. USB → HX118 → ADH814E/E100：40 格物理链路

唯一 ADH owner 串行控制，共用总线/维护互斥；USB 连通不构成 E100 身份。HX118 使用配置的实测 VID/PID/interface，VCP 下游 **9600 8N1**；连接世代改变使旧身份资格失效。[S8](#s8)

| 项目 | pin62 行为 |
|---|---|
| 读身份 | unit=1，FC03 一次读 holding registers 0x0004..0x0010；校验长度/CRC/address/function/byte-count。 |
| 资格 | FW=0x0105、MODEL=0x0814、CAPABILITY=0x079f 精确相等；控制前重新读身份，不依赖旧缓存。 |
| 坐标 | 10 行 × 4 列（40 格）；`w5=10+(row-1)/2` 整数除法，`w8=(偶数行?4:0)+column-1`，`mask=(0x7c00 & ~(1<<w5)) \| (1<<w8)`。 |
| 写控制 | FC10（0x10），起始 0x0109，3 个寄存器，固定 200 ms；单次提交，校验 ACK 地址/功能/寄存器范围/CRC。 |
| 最后取消点 | HX118 取得 USB session lock、检查 stale RX 和 USB generation，再执行网络/session/expiry guard，紧接单次 USB transmit；设置 possibly_sent 后出现错误按歧义处理。 |

以上逐项证据：[Modbus S10](#s10)、[ADH/HX118 S8](#s8)。源码注释声称历史 40 格方向已确认，不是本轮实测。调度抢占和 USB/UART 缓冲可跨越 expiry；提交后的失效不能撤销脉冲，有效物理 ACK 也不能因随后网络变化被丢弃成“未发送”。40 格真实一一映射、动作、门磁与长期循环仍 **NOT_RUN**。

## 7. 三类存储：不能把 ACK 和事务串错

| 存储 | 单位、顺序与失败契约 |
|---|---|
| 配置 | `gateway_cfg/cfg_store/state` schema 2 单快照；维护 token + expected revision CAS + 全 TLV 校验，完整候选一次 set_blob/commit，成功才加 revision。写/commit 不确定则本 boot getters/patch fail closed，不能发 CFG_OK；重启读 authoritative old/new 状态。ACK 是 durable 配置，不是热切换，需受控重启。[S2](#s2) |
| ERP 物理结果 | `erp_ops/last_claim`，FC10 **前**必须 UNKNOWN durable；报告清 pending 不清 UUID history/watermark；不确定只补报。[S1](#s1) [S7](#s7) |
| 事件 outbox | 独立 `event_log/evt_journal/snapshot`，**16 durable + 8 RAM staging**、payload ≤256；submit 成功仅 staged，重启可丢；writer commit 后才 durable。满队列拒绝最新，不覆盖旧记录；单 blob 错误锁存且不自动 erase/fallback。[S9](#s9) |

事件每次上传 durable head 一条，full ID（installation 随机值 + 持久 sequence）跨重启/重传保持。仅当前授权会话中匹配 version/type/sessionId/generation/id 的 `EVENT_ACK` 可删除该 head；与 ERP ReceiptACK 完全不同。服务端应先 durable 幂等接收，再 ACK；丢 ACK 会重复上传，属于 at-least-once，不是 exactly-once。sequence 是 durable 插入顺序，uptime 是捕获时间，同步 append 可能先于 RAM staged 项落盘。[S9](#s9)；复用 [事件专项](EVENT_JOURNAL.md)。NVS CRC 仅检测损坏，不是加密/认证，也没有与机械动作跨设备原子事务。三类业务存储之外，AP凭据由独立[provision_ap_key](../main/provision_ap_key.c#L84-L139) owner存于default NVS的setup_ap/password_v1，commit并读回确认后才输出；不是Config Store快照或仅RAM密码。

## 8. OTA 只交通信和安全契约，不复制专项实现

复用 [OTA 专项](OTA_DESIGN.md) 和 [配置矩阵](R0_CONFIGURATION_MATRIX.md)。既有契约：同 origin/Bearer、strict v1 session 取得 manifest，签名和 target/model/release floor 在写 flash 前校验；只写非活动 A/B slot，精确 size/hash/native image 校验后才 boot commit；新启动健康确认后才激活远端 worker。共享下载流绑定 route/generation、具有总 15 分钟授权，不延长物理命令 lease。断流/世代变化不恢复开柜动作。[S11](#s11)

默认 release target/model/counter/key 为 empty/0，**OTA service 默认拒绝更新**；有分区/rollback 编译开关不等于已有可信发布 key。Recovery 是独立最小物理 UART 只读诊断工程，不是 WSS/远程救援；ADH ISP 生产路径明确 unsupported。R0 不补齐签名发布、Recovery 镜像/迁移包或硬件断电资格。[S11](#s11) [S12](#s12)

<a id="source-index"></a>
## 9. 源码证据索引（相对源码 + pin62）

每个 S 编号覆盖上文相应事实；pin 链接固定本次 commit，不指向漂移 branch。

<a id="s1"></a>**S1 Worker**：[源码](../main/erp_worker.c#L92-L235) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_worker.c#L92-L235)；启动 barrier：[源码](../main/erp_worker.c#L174-L265) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_worker.c#L174-L265)。

<a id="s2"></a>**S2 Config Store**：[字段与校验](../main/config_store.c#L25-L140) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/config_store.c#L25-L140)；[迁移/CAS/uncertain](../main/config_store.c#L157-L224) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/config_store.c#L157-L224)；[patch/ACK](../main/config_store.c#L306-L345) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/config_store.c#L306-L345)。

<a id="s3"></a>**S3 Session**：[身份/ready](../main/server_session.c#L109-L140) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/server_session.c#L109-L140)；[codec/双 ACK](../main/server_session.c#L187-L248) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/server_session.c#L187-L248)；[tick/恢复](../main/server_session.c#L331-L412) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/server_session.c#L331-L412)。

<a id="s4"></a>**S4 HTTPS 连接复用/TLS**：[源码](../main/erp_https.c#L362-L555) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_https.c#L362-L555)。

<a id="s5"></a>**S5 Gateway wire/TTL/ReceiptACK**：[源码](../main/erp_gateway.c#L10-L257) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_gateway.c#L10-L257)。

<a id="s6"></a>**S6 Manager**：[profile/epoch/backoff](../main/network_manager.c#L20-L180) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/network_manager.c#L20-L180)；[route/POST](../main/network_manager.c#L377-L504) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/network_manager.c#L377-L504)。

<a id="s7"></a>**S7 ERP journal**：[容量/API](../main/erp_journal.h#L13-L21) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_journal.h#L13-L21)；[持久化实现](../main/erp_journal.c) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_journal.c)。

<a id="s8"></a>**S8 ADH/HX118**：[身份/串行执行/结果](../main/adh_local.c#L88-L260) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/adh_local.c#L88-L260)；[9600 8N1](../main/hx118_host.c#L215-L257) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/hx118_host.c#L215-L257)；[最终提交 guard](../main/hx118_host.c#L448-L530) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/hx118_host.c#L448-L530)。

<a id="s9"></a>**S9 Events**：[容量/API](../main/event_journal.h#L11-L69) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/event_journal.h#L11-L69)；[持久化实现](../main/event_journal.c) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/event_journal.c)；[上传/exact ACK](../main/telemetry.c#L77-L105) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/telemetry.c#L77-L105)。

<a id="s10"></a>**S10 Modbus**：[源码](../main/modbus_rtu.c#L4-L132) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/modbus_rtu.c#L4-L132)。

<a id="s11"></a>**S11 OTA**：[manager](../main/ota_manager.c#L105-L200) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ota_manager.c#L105-L200)；[release policy](../main/ota_release_policy.h) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/ota_release_policy.h)；[stream](../main/erp_https.c#L565-L683) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/erp_https.c#L565-L683)。

<a id="s12"></a>**S12 Recovery / ISP**：[Recovery 源码](../recovery/main/recovery_main.c) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/recovery/main/recovery_main.c)；[ADH ISP](../main/adh_isp.c) / [pin62](https://github.com/HoshiriAki/adh-esp32/blob/62c86acba3ef8073d1842354566c9c0544506e324261ecc644dba430010f7921/firmware/esp32/esp32_002_local/main/adh_isp.c)。

进一步说明复用[Device v1](DEVICE_PROTOCOL_V1.md)、[蜂窝](CELLULAR_TRANSPORT.md)、[Ethernet runtime](ETHERNET_RUNTIME.md)、[Ethernet hardware](ETHERNET_HARDWARE.md)。旧专项有明确差异：CELLULAR_TRANSPORT的CCLK local-calendar/timezone转换描述不能覆盖pin62；[当前parser](../main/ml307_at.c#L21-L40)按ML307R数字已UTC处理，后缀仅验证、不再扣时区，详见[架构说明](ARCHITECTURE.md#4-network)。Device v1的model缓冲描述不扩大当前32字节存储上限。旧文档的历史PASS/NOT_RUN只属于其自身上下文，不能覆盖本轮验证。平台语义参考固定版 [ESP-IDF 5.5.6 NVS](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32s3/api-reference/storage/nvs_flash.html) 与 [OTA](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32s3/api-reference/system/ota.html)，平台说明不替代设备断电实测。
