# 配置、迁移与本地增量更新（schema 2）

## 安全边界

- **常规固件更新 / OTA 仅更新应用，不得写 `gateway_cfg`，不得附带 `local-config.bin`，不得 `erase_flash`。**
- `init-image` 是**首次初始化的完整分区镜像**，不是 patch。写入它会替换整个分区、丢失已有配置及凭据。工具不执行任何 flash 命令；不得使用历史文档的固定地址，必须读取实际分区表确认 `gateway_cfg` 地址与大小。
- 已有设备使用下面 `status → patch → apply → 核验 → 重启`，不重烧配置分区。没有设备 ACK 绝不宣称更新成功。
- 秘密放在工程 `private/` 或工程外的受限目录；该目录、bin、根目录 `*.private.json` / `*.patch.json` / `*-token.txt` 已忽略。不提交真实 Wi-Fi、ERP/维护 token、运营商凭据、导出的 NVS。`.gitignore` 不是安全边界；添加文件前检查 `git diff --cached`。Windows 需自己设置目录 ACL，POSIX umask/chmod **不保证 Windows ACL 私密性**。
- 维护 token 与 ERP token 必须分离。本地维护 token 只用于可信物理 UART，不被远端 ERP 接受。NVS 本实现**未提供加密**；物理 flash 读取者可能取得凭据，CRC 不是密码学防篡改或硬件安全启动。

Issue #15 的[首次三步配网](PROVISIONING.md)使用同一 schema/snapshot，不另写 NVS：Wi-Fi 两字段缺失且 Store 有效才自动进入，partial/CRC/future-schema/uncertain 不当首次设备。身份只读且必须预置 protocol=1；Site 仅本地格式检查，不调用有副作用的 poll。向导获取绑定启动 revision 的 Config Store RAM 写 lease，持有期间认证 console patch 仍会被拒且不会写入；取消并完整恢复旧消费者后才释放，成功/uncertain 则保持至重启。需要预置缺失身份时先取消向导，再走可信物理配置并重启，不与页面并行提交。

## 字段及单一权威

固件所有配置读取必须使用 `config_store_get_*`，**不得混用 raw `nvs_get_*` 读取 legacy 配置**。逻辑命名空间保持兼容；schema 2 的物理权威是 `gateway_cfg/cfg_store/state` 单一快照。legacy 命名空间原样保留，但快照创建后不再读取或同步更新它们；它们不是第二份活动身份。

| 逻辑 namespace | 字段 | 类型/约束 |
|---|---|---|
| `wifi_cfg` | `ssid`, `password` | UTF-8，分别 1–32、8–63 字节；当前仅 WPA2 带密码模式 |
| `local_cfg` | `token` | 64 个小写十六进制字符，独立本地维护身份 |
| `local_cfg` | `private_lab` | u8，缺失默认 0，只有**显式 1** 才具备本地 HTTP 启动资格 |
| `local_cfg` | `usb_vid`, `usb_pid`, `usb_if`, `usb_probe` | 非零 u16 VID/PID，u8 接口、0/1 probe；probe=0 表示非探测模式 |
| `erp_cfg` | `base_url`, `site_id`, `token` | 唯一远端身份；严格 HTTPS DNS origin 最多 127 字节，无 IP/userinfo/路径/端口/尾斜线；site 1–32 字母数字/`-`；Device Access Key 32–192 个非空白 ASCII 可见字节（0x21–0x7e），不截断。SDK 接受 1–192；固件有意采用高熵凭据的 32-byte 下限 |
| `device_cfg` | `device_id`, `model`, `hw_rev` | 字母数字/`_.-`；最大 64、32、32 字节 |
| `device_cfg` | `protocol` | u8，缺失默认 **1** 双阶段握手；仅显式 0 允许旧协议迁移，不自动降级 |
| `cell_cfg` | `enabled` | u8，0/1，缺失默认 0 |
| `cell_cfg` | `rx`, `tx`, `baud`, `apn` | i32 GPIO 0–48，u32 baud 1200–4000000，APN 最多 100 个字母数字/`._-` |

字段仅代表配置存储合法范围，**不表示 GPIO/模组/板型能力已获验证**。板级保留脚和安全 UART 元组由网络驱动另行验证。蜂窝 TLS 验证未获证实时必须 fail closed，配置不能绕过。**当前 APN 仅支持缺失/空字符串，即模组已有运营商默认配置；非空 cell_cfg.apn 不受支持，工具生成 init/patch 时明确拒绝。** legacy namespace 中已有非空 APN 仍原样迁移保留，但蜂窝驱动会在任何 UART/worker 动作前返回 ESP_ERR_NOT_SUPPORTED，而不是忽略它后宣称连接成功；可经认证 patch 显式设为空以恢复默认策略。没有擅自猜测 CGDCONT CID、修改最后激活 PDP 或实现 APN user/password，不凭空暗示所有运营商皆可用。

### ML307R UART / PDP 运行时资格

蜂窝驱动固定 **UART2 (`UART_NUM_2`), GPIO11 RX / GPIO12 TX, 115200 8N1 默认**；现有合法波特率范围 **9600–921600** 保留。UART0 调试/烧录，UART1 保留给未来 ADH ISP，不被 ML307R 占用。`cell_cfg.rx/tx` 必须等于 11/12；存储层更宽的 GPIO/baud 范围不代表驱动接受，也不改变实际接线。

空/缺失 APN 只允许读取模块已有配置：每次资格刷新用 `AT+CGACT?` 和无参数 `AT+CGPADDR` 读取全部实际 CID/地址，不假设 CID1。SIM/注册/PS 附着及至少一个 active+有效 IPv4/IPv6 的 PDP 缺一不可；inactive、active_without_address、unknown（解析/查询失败）均不得作为蜂窝候选。CID0 是合法初始 context，不以 0 代表缺失。状态、CID 与地址供遥测/诊断；ERROR/CME ERROR 保留真实错误文本，未知格式 fail closed。不发送 CGACT 激活/去激活、CGATT 写、CGDCONT、APN 或其他 PDP 配置写命令；配置 patch 不是 PDP 自动修复。详见 `CELLULAR_TRANSPORT.md` 和 `tests/test_ml307_resources.py` 的代码/文档一致性检查。实机 PDP/TLS 仍为 NOT_RUN。

本地 HTTP 的 gate 是 `private_lab == 1 AND cell_cfg.enabled == 0`；编译实验 profile 不等于授权。不存在该 flag 的旧设备迁移后保持关闭。HTTP token 是明文 HTTP 的实验性保护，不替代隔离网络/TLS，严禁暴露公网。生产控制走统一远端 `erp_cfg` 身份和双阶段握手。

OTA 验签公钥、可信已安装 release floor、ADH ISP enable **不在普通配置 patch 白名单中**。OTA 策略需编译固定或受控有线 provision；manifest 不能自带可信 key，不下发签名私钥。OTA 不写配置分区。

## schema 迁移与断电语义

1. `nvs_flash_init_partition("gateway_cfg")` 成功后、启动网络/HTTP/控制任务前调用 `config_store_init()`。任何 init 失败均不自动擦除分区，不用“清 NVS 再试”掩盖异常。
2. 有有效 schema 2 快照：校验固定长度、magic/schema/revision、CRC32 和字段约束后加载；损坏或未来 schema **拒绝启动配置**，不回退旧 token。
3. 无快照：从 legacy `wifi_cfg/local_cfg/erp_cfg/device_cfg/cell_cfg` 复制已知键。缺失 `config_meta.schema`（原工具）或 schema 1/2 均可迁移；未来版本 marker 拒绝降级。未知 namespace/key 不修改；已有凭据不重新生成、不删除、不另建 cellular/OTA ERP 身份。
4. 默认补入 `private_lab=0`、`protocol=1`、`cell_cfg.enabled=0`。完整校验后仅一次 `nvs_set_blob(state)` + `nvs_commit()`，生成 revision 1。不写一系列跨 namespace 的半配置状态。
5. patch 在互斥锁内验证本地 token、expected revision（CAS）、所有 TLV 字段，再构建完整候选快照；**全部合法才写一个 blob**。成功 commit 后 revision 加一；重复、过期、未知字段、错误类型、截断、无身份等全部拒绝。
6. 依赖 ESP-IDF NVS 单 blob 键的断电一致性：数据 chunk 完整后才切换 blob index，启动只接受旧或新完整快照。CRC 进一步检测损坏；若硬件/存储损坏违反该前提，本实现 fail closed，不承诺自动恢复。无额外跨 key commit 协议。
7. `set_blob` / `commit` 返回错误可能意味着未持久或已持久但未获确认。本进程进入 **uncertain**，getters/后续 patch 全部失败，revision 查询返回不可用，需重启。**不发 `CFG_OK`**。串口 ACK 丢失也不能盲重放；重启后查询 revision，确认是 old 还是 new。
8. patch ACK 表示**持久化成功**，不表示已有 Wi-Fi/HTTP/session 热切换。必须受控重启使所有服务以同一配置启动；维护期间先停止物理操作。getter 返回快照的已提交值，已缓存旧身份的运行任务不会自动切换。不要把单字段 getter 的多次调用当作外部原子事务。

保留 legacy 原文是兼容/回滚诊断选择，不是支持无审计降级：运行旧固件将读取过期旧配置/旧 token，可能重新启用旧行为。因此生产应禁止任意固件降级。配置更新不是 flash 高频日志：约 4 KiB 快照只在人工维护更改时写，NVS GC 会产生额外磨损；不得每轮心跳写配置。分区必须有足够空间保存旧/新 blob 和遗留键；空间不足报错而非删除旧数据。

## 首次初始化（完整镜像，只用于新设备）

先在**受限目录**手工准备完整私有 JSON（namespace → 字段），USB VID/PID/interface 必须来自真实描述符。工具不提供未验证硬件默认值。Wi-Fi 不在输入时交互询问；维护 token 缺失时随机生成。ERP 三字段初始 provision 必须完整。

```text
python tools/make_local_nvs.py init-image --confirm-new-device --input private/initial.private.json --output-dir private/new-device --partition-size 0x6000
```

必须在已激活 ESP-IDF 环境中运行。`--private-lab` 是可选显式实验开关；默认关闭。已有 JSON 的显式 flag 也保留。生成 `local-config.bin` 和独立 `maintenance-token.txt`；这是完整替换分区，无自动 flashing。旧版无子命令的用法已移除，防止把“更新”误当成重建分区。生成中途失败的目录不代表完整产物，不得烧录。

## 已有设备：真正的增量 patch

工程编入 `config_store.c`，main 完成 init，serial REPL 注册 `config_store_register_console()`，行长至少 8192。安装可选 Python `pyserial` 后，用独占的可信本地串口；停止 monitor、串口共享、录屏和日志捕获。

```text
python tools/make_local_nvs.py status --port COM10
```

只接受 `CFG_STATUS 2 REVISION`。若设备固件没有该命令或没有 ACK，工具报错，不会退回 flash。私有 patch JSON 仅列修改的字段，例如关闭实验 HTTP 的非敏感示例为 `{"local_cfg":{"private_lab":0}}`。其他字段，包括未列出的凭据，保留原值。null/删除不支持；probe 切正常模式用 `usb_probe:0` 并补接口。

```text
python tools/make_local_nvs.py patch --input private/change.private.json --expected-revision 1 --output private/change.patch.json
python tools/make_local_nvs.py apply --patch private/change.patch.json --maintenance-token-file private/maintenance-token.txt --port COM10
```

- `patch` 仅生成文件，明确输出“Device unchanged”，不宣称 update 成功。
- `apply` 发送 `config-update TOKEN EXPECTED_REV HEX_TLV`，仅完整匹配 `CFG_OK EXPECTED_REV_PLUS_ONE reboot_required` 才报告持久化成功。任意错误/超时/ACK 不符都不报告成功。`CFG_ERROR rejected_or_uncertain` 需重启查询；不能假设修改未发生。
- 串口打开可能因驱动/板上 DTR/RTS 电路导致复位；工具关闭流控并拉低 DTR/RTS，但不保证所有硬件无瞬态。复位/boot log 不算成功 ACK。
- 更新后重启、再次 `status` 核验 revision，并执行服务健康检查；工具**不会自动重启**，不声称运行中身份已变更。
- 旋转维护 token 时，用旧 token 授权，patch 设置新 token；预先安全保存新 token。成功并重启后必须用新 token。工具不打印 token，不打印串口原始回显。
- **重要限制**：stock ESP-IDF REPL/linenoise 可能回显完整命令并在 RAM 历史保存它；本 API 清零自身 argv 副本不能抹除 REPL 的所有副本。无持久 history 文件仍不等于无 RAM 历史。当前不是保密串口通道，只适合可信物理维护。不得经明文网络转发 console，不得在不可信共享终端上操作；要求更高时需在产品集成使用 raw 无回显 challenge/response 控制台，再调用同一 `config_store_apply_patch()`。不要宣传为端到端加密认证或隐藏输入。

## Wire / 集成 API

wire：ASCII `CFG2` + entry count(u8)，每条为稳定 field-id(u8)、type(u8)、length(u16 LE)、payload。str=1（包含末尾 NUL），u8=2、u16=3、u32=4、i32=5，整数 LE。字段顺序/ID 见 `tools/make_local_nvs.py` 的 FIELDS，与 C fields 表固定一致；未知/重复 ID 拒绝。无删除/远端 key 更新。

- `config_store_init()`：只在任务启动前调用一次；失败停止依赖服务。
- `config_store_get_str(ns,key,out,&size)`：与 `nvs_get_str` 的长度约定一致；数值有 u8/u16/u32/i32 对应接口，未知/缺失不返回假默认凭据。
- `config_store_private_lab_enabled()`：显式 lab flag + 禁止已启用 cellular。
- `config_store_revision()`：正常非零；uncertain/未初始化为零。
- `config_store_apply_patch(local_token, expected_revision, wire, size, &new_revision)`：本地身份验证、完整事务、互斥序列化，无热重配。
- `config_store_register_console()`：注册 `config-status` / `config-update`。禁止持久化 console 历史，不经日志输出 token。

## 可复现测试 / 证据

```text
python3 tests/test_config_store.py
```

Windows 缺 host gcc 时可在 WSL Ubuntu 中运行。Python 标准库，无设备依赖；用 gcc `-std=c11 -Wall -Wextra -Werror` 编译**真实 config_store.c**，仅 mock NVS 边界。9 个 Python test case 全部通过，其中 C 集成用例覆盖 legacy/未知 namespace 与凭据保留、幂等加载、安全默认、token/CAS、TLV 截断/非法/重复字段、多字段验证全有全无、维护 token 轮换、HTTP/cellular 排斥、写入前失败、commit 前失败、durable commit 后丢 ACK、CRC/future schema fail closed。另有非空 APN 生成拒绝/空 APN 默认策略测试、Python/C wire ID 一致性检查及 mock serial 测试：只有准确 ACK 成功，错 revision/boot log/设备错误/超时均不能伪报成功。模拟支持证明事务控制流，不替代真机 NVS flash 断电测试；本任务未在真机执行 init-image 烧录、串口 apply 或物理断电。
