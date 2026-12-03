# 本地 HTTPS Device v1 模拟服务器

## 用途与硬边界

`tools/mock_device_server.py` 是**可运行的本地 HTTPS 协议模拟器**，不是生产 ERP、不是设备实测、不是 flash/OTA 工具。运行时仅使用 Python 标准库；TLS 证书链与私钥必须由操作者通过外部路径提供。仓库不携带任何服务端 TLS 私钥，也不自动生成/信任生产证书。

- 一个环境变量 Bearer credential 仅绑定一个 device/site/model/hardware identity；所有接口复用该身份，没有独立的 OTA/蜂窝凭据。
- 默认**仅监听 `127.0.0.1:8443`**。非 loopback IPv4 需同时显式 `--bind` 和 `--allow-nonloopback`，仅用于受控隔离实验网。
- 只实现 POST/JSON，**永不下发物理命令**，poll 恒为 `{"command":null}`；OTA manifest 恒为 `{"schema":1,"available":false}`，不提供固件镜像下载或签名 fixture。
- 不记录请求/Authorization/body/query/证书私钥路径，不把凭据放命令行参数。启动/错误只输出固定文字。操作系统、shell、反向代理等外部日志不受此程序控制，部署者必须独立禁用敏感捕获。
- **所有 session/replay/event/result 状态仅在 RAM 中。EVENT_ACK 表示模拟器当前进程已接受，不是耐久落盘。服务器重启会丢失已 ACK 事件和去重记录。不要把真实设备唯一事件送到该模拟器后误以为已有生产服务器备份。**

## 启动

需要 Python 3.9+。事先在工程外受限目录准备适用于访问 hostname 的 TLS server fullchain PEM 与匹配 key PEM；不要放进工程，不要提交 key。没有证书或环境身份配置时，启动拒绝，不降级到 HTTP。

在可信 Bash/WSL 终端设置环境（身份值仅为实验例子；token 必须使用设备实际 provision 的远端 ERP token，并安全输入）：

```sh
read -rs -p 'ERP bearer token: ' MOCK_DEVICE_TOKEN
printf '\n'
export MOCK_DEVICE_TOKEN
export MOCK_DEVICE_ID='device-1'
export MOCK_SITE_ID='site-1'
export MOCK_DEVICE_MODEL='YN038'
export MOCK_DEVICE_HW_REV='rev-a'
python3 tools/mock_device_server.py \
  --cert /secure/mock/server-fullchain.pem \
  --key /secure/mock/server.key
```

Bearer token 需 32–192 个 ASCII 非空白可见字符；设备的配置工具可能进一步收窄字符/长度范围，实际 token 必须两边都可接受。身份最大长度 device=64/model=48/hw=32，字符范围 `[A-Za-z0-9_.-]`，site=1–32 个字母数字或 `-`。配置工具的 model 限制可能更短，以实际 provision 范围为准。不要在共享 shell、CI 日志、命令历史或截图中暴露环境内容；进程环境不是抵抗同用户/管理员读取的秘密保险箱。

默认地址适合 hostname 为 localhost 的开发证书，客户端访问 `https://localhost:8443`。若是自己控制的开发 CA，客户端必须显式加载**该 CA**并继续验证 hostname，而不是关闭验证。

### 与真实固件连接的额外要求

固件的 `erp_cfg.base_url` 是严格 `https://DNS-name`，目前**不接受端口**，因此默认 8443 是 host integration test 地址，不是声称可直接写入固件的配置。若未来做真机实验，需要：

1. 使用设备可解析、可访问的实验 hostname 和标准 443 入口；设备的 `localhost`/`127.0.0.1` 不是开发电脑。
2. 显式隔离网 bind（或经审查的 TLS 入口）并配置 firewall，不能把它暴露公网。
3. 证书必须被设备实际信任链接受，且 hostname 与有效期正确。临时测试 CA **不在 ESP 证书 bundle 中**，本模拟器没有修改固件信任库。不得为连上模拟器而禁用 TLS hostname/chain/time 验证。
4. 配置同一 ERP token 与匹配 device/site/model/hw；使用现有安全增量流程，不覆盖 NVS 分区。
5. 有可信设备时间。模拟器不伪造 SNTP，也不证明现有外部 NTP bootstrap 在目标网可用。

本次测试仅 Python HTTPS client → Python server，不是 ESP32、ML307R、ADH 控制板或真实服务器验收。

## 已核对的 wire

实现依据 `main/server_session.c`、`main/telemetry.c`、`main/erp_gateway.c`、`main/ota_service.c` 与 `docs/DEVICE_PROTOCOL_V1.md`；已与 network owner 确认最终 nonce/requestId 及 `cellularTlsCapable` 字段。

所有 endpoint 使用 `Authorization: Bearer <同一 token>`、`Content-Type: application/json` 和明确 `Content-Length`。仅 200 才代表成功；错误只包含固定 `error` 标识，不回显内容。

| POST endpoint | 请求与行为 |
|---|---|
| `/api/device/v1/session/bootstrap` | `version:1,type:DEVICE_HELLO,deviceId,model,hwRev,firmwareVersion,bootId,generation,sessionNonce,requestId,capabilities`；核验配置身份、随机 ID 格式及 replay，返回 `SERVER_HELLO_ACK` |
| `/api/device/v1/session/ready` | `DEVICE_SESSION_REPORT`，同一 device/boot/generation/nonce/sessionId + 新 requestId；验证 adh/status，返回 `SERVER_REPORT_ACK`、`leaseMs:60000` |
| `/api/device/v1/events` | ready session 下 `DEVICE_EVENT`；完整 id、sequence、uptimeMs、eventType、encoding=hex、payload，精确 `EVENT_ACK` |
| `/api/lockers/gateway/{site}/poll` | 请求 `{}`，响应 `{"command":null}`，包括显式 legacy 模式，不下发任何控制 |
| `/api/lockers/gateway/{site}/commands/{uuid}/result` | `{"outcome":"accepted/not_sent/unknown"}`；响应 exact operation.id，status 分别 completed/failed/needs_review |
| `/api/device/v1/firmware/manifest` | **实际 OTA wire 使用 snake_case**：`schema:1,session_id,target,release_counter,version`；要求 ready session，响应 `{"schema":1,"available":false}` |

HELLO/REPORT 的 ACK 都逐字 echo `deviceId,bootId,generation,sessionNonce,requestId`，同时带 `version:1`、对应 type、server-generated `sessionId`。HELLO 只建未 ready session，30 秒内必须 REPORT。REPORT 成功才 ready；有效 lease 60 秒，fresh requestId 的 REPORT 可续约，已过期 session 不能靠 REPORT 复活。

- `bootId/sessionNonce/requestId` 是 32 个小写 hex；generation 为非零 uint32。requestId 全进程唯一，重放 409。
- 同一 boot/generation 下不同 nonce 的独立 candidate 可以并存，不会误伤 active cellular session；相同 boot/generation/nonce 的 HELLO 即使换 requestId 仍视作 replay。
- ADH offline/未 qualified 并不阻断服务器认证和事件接收。status 使用真实源码字段 `diagnostics.cellularTlsCapable`，不凭此宣称蜂窝链路已验证。
- 事件 id 是 32hex 安装身份 + `-` + 16hex sequence；decimal string sequence 与其尾部一致。uint64 uptime/sequence 保持字符串，不转浮点。
- 去重按**完整事件 ID**，相同不可变事件重复上传只保存一份；跨 session/transport retry 合法，ACK echo 本次 session/generation，不 ACK 其他 ID。相同 ID 的内容改变返回 409，不覆盖旧记录。
- terminal result 不要求 session ready，兼容设备启动后先补发已持久 receipt；只接受同一配置 site 和 Bearer。重复相同 outcome 幂等；相同 UUID 改 outcome 返回 409。模拟器从不 lease command，接收 receipt 仅验证 wire。
- 未提供签名升级 fixture 是有意的 no-upgrade 边界，不伪装下载/安装成功。已与 updates owner 核对 manifest wire。默认量产策略 `OTA_RELEASE_COUNTER=0` 或 key 为空时，设备的 OTA service 根本不会发起查询；host 测试不证明该默认构建会请求 endpoint。需要验证查询时仅使用经审查的受控 test policy 构建，不能把测试公钥带入量产。

## 有界行为

- body 最大 8192 字节；JSON 深度最大 8，拒绝重复键、解码 NUL、NaN/Infinity、无效 UTF-8；对象以外的 root 拒绝。
- 拒绝 Transfer-Encoding、重复/缺失 Content-Length、重复 Authorization、非 JSON Content-Type、query/fragment 路由。应用接受的 header 总量最大 8192 字符；**Python stdlib 在进入 handler 前仍按自身有限 header 行长/数量限制解析 headers**，不是自定义零分配 HTTP parser。
- 8 个 handler 线程、8 个连接 backlog；TLS 握手 3 秒、请求读取 5 秒超时；TLS 最低 1.2。不是抗互联网 DoS 的服务。
- session 最多 128、requestId 最多 4096、events 最多 4096、results 最多 4096。为避免偷偷遗忘去重/replay，**不静默淘汰已有记录**；满载对新记录返回 503，不发送成功 ACK，已有相同 event/result 仍可重试。
- expired sessions/replay ID 仍计入本进程上限；长时间实验达到上限后需人工停止并重启，但重启丢失所有 RAM 状态。生产服务需要真正的耐久数据库、保留策略、部署鉴权和审计，不能把这里的有限内存表包装成生产 exactly-once。

## 可复现 HTTPS 集成测试

```sh
python3 tests/test_mock_device_server.py
```

需要 `openssl` executable（WSL Ubuntu 可用）和 Python 标准库。测试在权限受限临时目录中生成一次性 RSA 测试 CA、localhost SAN server certificate/key；从临时 CA 建立**实际校验证书链及 hostname 的 HTTPS socket**，测试结束清理，不提交证书或私钥。测试不使用 `CERT_NONE`、`check_hostname=False` 或 HTTP 冒充 TLS。

10 个 integration tests 覆盖：

1. 正确 CA/localhost 成功；错误 CA、错误 hostname 拒绝。
2. 两阶段完整关联 echo、offline ADH、fresh heartbeat 续约。
3. 错误/缺失 Bearer、错误 device/site 身份。
4. HELLO/REPORT requestId replay、nonce 和 generation 绑定。
5. 未 ready event 拒绝、exact ID ACK、重复 event、内容冲突、跨 session 去重。
6. lease 到期失效且不能旧 REPORT 复活。
7. ERP null poll 与三种终态 receipt 的精确 UUID / 幂等 / 冲突。
8. OTA manifest 无升级且必须 authenticated ready。
9. body/depth/duplicate/NUL/type/transfer 编码限制。
10. 去重/session 表满返回错误，不悄悄淘汰。

这些是模拟器/协议测试，不替代真实固件作为 TLS client 的交互，也不证明蜂窝硬件、实际服务策略或物理执行安全。
