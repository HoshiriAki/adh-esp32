# 黄浦 ESP32-S3 柜机 R20

固件版本 `huangpu-20261214-r20`，OTA 序号 20。目标为 YN038 V1.1、ESP32-S3、16 MiB Flash。黄浦柜机通过 W5500 有线访问 ERP，通过 HX118 USB-RS485 连接 ADH814E。比对基线为 R19 现场记录提交 `35d842675de2f0e9db16d7119c65d5b21ee7c49f3608391ad20aaf090900ffc9`。

## 改动依据

有线请求的一次读操作可能在局部超时边界前取得数据，等 SDK 返回时刚刚越过该边界。按一次现场观测的形状（HTTP 200、16 字节、1,511 毫秒）制作主机用例。R19 在用例中丢弃了已完整收取的响应。现场那次调用的 SDK 返回码和正文完整标志没有留存，因此只能确认软件中可重现的行为。

R20 在本次读操作已结束、SDK 成功、HTTP 200、存在完整正文、底层未超时、总截止时间仍有效，且越过局部截止时间最多 20 毫秒时，交给业务层核对。领取回复还要通过原会话与租约校验，开门回执还要匹配原任务。验证成功才增加本次启动的 `edgeReply.poll` 或 `edgeReply.result`。这两个计数是已采纳的边界响应次数，柜控板有效 FC10 应答另由 `operation.fc10AckCountBoot` 记录。

## 镜像和复核

| 项目 | 归档值 |
| --- | --- |
| 签名清单 | `manifest-20.json`，目标 `YN038-V1.1`，型号 `0x0814` |
| 应用 | `release-20.bin`，1,349,728 字节 |
| 应用 SHA-256 | `c5b0fdff3a2c4d2f0f002405f2a7130d56b6227b428831b09416c9f08cf71d52` |
| OTA 验签公钥文件 SHA-256 | `47d8f921c6e435ecc3bbfd93963342d04e750261486c18e772ee2c31b151600a` |
| 归档时核对的源码输入包 SHA-256 | `a95ef4d5bd811184d1bc0e2292d9036f5d7e8847e7a4e7cd6c37999d721f565b` |

归档镜像与此次 ESP-IDF 构建的应用逐字节一致，服务器 SDK 已复核 RSA 签名、内容摘要、长度、目标、型号和序号。应用适用现有两个 2 MiB OTA 分区。旧分区表的 factory 分区为 1 MiB，只用于该布局既有的恢复用途，此镜像应按 OTA 应用分发。

在此提交的 `firmware/esp32/esp32_002_local` 目录校验完整的 239 项项目源文件和 5 项发布文件。源码清单中有 9 项相对 R19 发生变化。完整 SDK 配置与 R19 一致，USB 依赖由项目中的 `dependencies.lock` 固定。

```sh
archive=release/huangpu-20261214-r20
shasum -a 256 -c "$archive/SOURCE_SHA256SUMS"
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
```

在独立工作区用 ESP-IDF v5.5.6（`880a203ae603d08a94d06aa01e0d6761958e5e9e`）构建。此配置把编译日期和 ELF 摘要写入应用，现场分发文件的确切身份以签名清单为准。

```sh
. "$IDF_PATH/export.sh"
export IDF_COMPONENT_MANAGER=1
cp release/huangpu-20261214-r20/sdkconfig sdkconfig
idf.py -B build-r20 -DPROJECT_VER=huangpu-20261214-r20 reconfigure build
```

## 已通过的主机分项

| 实验 | 观察结果 |
| --- | --- |
| 边界响应与负对照 | R20 在 1,511 毫秒接纳完整有效响应，同条件 R19 拒绝。未收全、SDK 要求继续读、超过 20 毫秒、超过请求总时限、HTTP 401 五项负对照全部拒绝。每项只发生一次原请求。 |
| 业务验证与原会话重试 | 以太网会话脚本中的 30 条命令全部成功。有效 POLL 和 RESULT 分别只增加相应计数一次。错误 JSON、错任务回执和过期租约均为零。常规 RESULT 1,800 毫秒成功，RESULT 2,100 毫秒和 POLL 1,800 毫秒超时。 |
| READY 长度与协议 | 服务器 SDK 接受生产 C 代码生成的最大计数示例，状态 1,182 字节，外层消息 1,550 字节。另一个最大字段宽度用例分别为 1,430/1,535 和 1,921/2,047 字节。 |
| 柜控与重复派发 | E100 的 40 组坐标逐组比对已有字节记录。ADH 单次 FC10、有效 ACK 计数、总线忙、重启后同任务去重和 ERP 任务日志分项通过。主机用例还覆盖同一任务额外派发 12 次、模拟重启两次，底层单次调用。 |
| 独立协议用例 | 单独运行的模拟设备 HTTPS 套件 10 项通过。单独运行的 ML307 TLS 分项通过，可核对证书链、主机名、有效期、截断和边界报文。 |

复查边界与业务用例可从项目目录执行以下命令。

```sh
HTTPS_TEST_OUTPUT="$(mktemp -d)" python3 tests/test_ethernet_https.py
python3 tests/test_ethernet_session.py --output-dir "$(mktemp -d)"
python3 tests/test_erp_journal.py
bash tests/test_adh_runtime.sh
```

## 全量主机套件

在同一台 macOS 主机执行全部 25 个测试入口，首次运行时 R19 与 R20 各通过 14 个，均遇到下表所列的 11 项宿主环境及夹具问题。随后分别在两版的独立副本适配链接参数、依赖路径和测试夹具，再次从总入口完整执行，**R19 25/25、R20 25/25 通过**。逐一核对了每一版的 72 个生产源码文件，测试副本与各自生成镜像的源码逐字节相同。

| 入口 | 本次全套日志中的表现 |
| --- | --- |
| `test_network_session.sh` | Apple 链接器不接受 GNU 的 `--wrap=time`。 |
| `test_ml307.py` | 默认编译命令缺少 OpenSSL 的 `openssl/rand.h` 路径。 |
| `test_ota_isp.py`、`test_runtime_random.py` | 下载测试依赖时遇到 TLS EOF。 |
| `test_mock_device_server.py` | Python 3.13 的验证器拒绝缺少 key usage 扩展的测试 CA。 |
| `test_mutations.py` | 变异脚本用来定位 `may_send(context)` 保护表达式的断言失败。 |
| `test_provision_wifi.py` | 编译测试替身时多项枚举及类型重复定义。 |
| `test_provision_portal.py` | Apple 链接器无法执行该脚本使用的 GNU 二进制嵌入命令。 |
| `test_provisioning_local_http.py` | Apple 编译器将未使用的 `-no-pie` 参数视作错误。 |
| `test_ethernet_link.py` | 当前全套给出的输出位置在仓库范围内，被脚本的路径检查拒绝。 |
| `test_wifi_linearization.py` | 测试链接时缺少 `https_release_idle_connection` 符号。 |

适配后实际执行了 W5500 的四种配置、网络会话切换、同任务重复送达、TLS 证书核对、OTA 的 RSA 验签和回环 HTTPS。Portal 的地址与未定义行为检查（ASan、UBSan）开启；Apple 平台未提供该测试使用的泄漏检查。固件本身另经 ESP-IDF 的 ESP32-S3 目标工具链编译。

## 现场验收

2026 年 12 月 14 日北京时间 08:11:13.394，黄浦实板用 R20 通过有线认证，报告柜控板身份匹配、可执行任务。测试使用空置 40 号格，沿黄浦 W5500 至香港 ERP 的正常生产路径。

| 专项窗口 | ERP 成功回执 | 创建至回执中位数 | P95 | 最慢 | 板端正常 FC10 应答累计增量 |
| --- | ---: | ---: | ---: | ---: | ---: |
| 08:11:43 至 08:13:13，回执到达即发下一笔 | 131/131 | 0.676 秒 | 0.718 秒 | 0.772 秒 | 131 |
| 08:15:23 至 08:20:23，间隔至少 3 秒 | 100/100 | 0.580 秒 | 1.935 秒 | 4.893 秒 | 102，其中有 2 笔同时段的例行测试 |

第一组有 24 笔保留了逐笔板端应答事件。高压期间诊断日志暂存丢弃计数增加 107，另以同一次启动的硬件应答累计增量核对全部 131 笔。第二组的 100 笔专项和 2 笔例行均可逐笔对应到独立板端应答。最慢一笔等待柜机领任务 4.567 秒，柜控板用时 0.175 秒。现场没有门磁，以上时间以 ERP 收到电控板执行结果为终点。

另一次实机演练中，服务端保留第一次领取记录并丢弃发给柜机的回复。柜机于 2.096 秒后重新领到同一笔任务，从创建到 ERP 收到回执为 2.425 秒。板端计数及独立事件共同确认仅有一次操作和一次正常 FC10 应答。

08:21:56.438 至 08:22:26.750 两条同次启动的 READY 之间，`edgeReply.poll` 首次由 0 增至 1，`edgeReply.result` 保持 0。实板因此留住了一次已经完整到达、通过协议和业务校验的轮询回复。该计数没有携带订单或格口标识。
