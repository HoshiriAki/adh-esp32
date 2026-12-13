# 黄浦 ESP32-S3 柜机 R19 现场镜像

版本为 `huangpu-20261214-r19`，OTA 更新序号为 19。目标设备是黄浦 YN038 V1.1（ESP32-S3、16 MiB Flash），通过 W5500 以太网连接 ERP，通过 HX118 USB-RS485 控制 ADH814E。R18 的归档提交为 `ad961d04f25a35f6f34f6165f403d5a9c3e4ad32ab9c6c28b5b098f40cefec40`，复核 R18 源码时可从该提交取回完整项目。

R19 允许已认证会话在有线读写超时、原租约仍有效且满足近期通信等条件时，为原 RESULT 或带领取票的 POLL 开启有界的第二轮重试。设备沿用原请求标识与正文；第二轮的截止时间取当前时间加 4 秒与原租约到期时间中的较早值。业务响应验证参与恢复判定。READY 可上报本次启动累计的 `leaseRetry.used`、`recovered`、`escalated`，用于区分使用第二轮、验证恢复与升级处理。三个计数均为设备级。

`release-19.bin` 是签名清单对应的原始应用镜像，大小为 **1,349,232 字节**，SHA-256 为 `62e5ec603dbb2d5f353d030cbf7570173cd2c8f2874efce495c20339af74e9b9`。签名清单的更新序号、长度、镜像摘要和 RSA 签名已通过 SDK 独立验证。验证公钥 `public.pem` 文件 SHA-256 为 `47d8f921c6e435ecc3bbfd93963342d04e750261486c18e772ee2c31b151600a`。设备凭据由现场 NVS 提供。

## 校验与构建

在本归档对应提交的 `firmware/esp32/esp32_002_local` 目录运行。源码清单覆盖完整的 239 个项目文件，归档校验清单覆盖镜像、签名清单、公钥、完整 SDK 配置及源码清单。

```sh
archive=release/huangpu-20261214-r19
shasum -a 256 -c "$archive/SOURCE_SHA256SUMS"
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
```

使用 ESP-IDF **v5.5.6**（`880a203ae603d08a94d06aa01e0d6761958e5e9e`）和该版本的 ESP32-S3 工具链。从项目目录执行以下命令，`dependencies.lock` 固定四个 USB Host 组件的版本与哈希。

```sh
. "$IDF_PATH/export.sh"
export IDF_COMPONENT_MANAGER=1
cp release/huangpu-20261214-r19/sdkconfig sdkconfig
idf.py -B build-r19 -DPROJECT_VER=huangpu-20261214-r19 reconfigure build
shasum -a 256 build-r19/esp32_002_local.bin
```

隔离目录重建得到同样长度的应用，SHA-256 为 `b92acba50dbbfc5a798d6773142fdd05a8bb6243b4358b61752870c26738f190`。配置会写入编译时间及 ELF 摘要。本次比较的 68 个差异字节全部位于编译时间（偏移 116、118–119）、ELF SHA-256（176–207）及镜像校验字节和尾部 SHA-256（1,349,199–1,349,231）。偏移从 0 起算。两份镜像均已通过其内置尾部 SHA-256 校验。精确核对现场分发候选时，请使用本目录的签名原始镜像。

## 主机验证

隔离源码目录中的以下五项验证通过，覆盖有线请求时间窗、网络会话及二轮重试、以太网链路、ERP 去重和 ADH 通信。在已导出 `IDF_PATH` 的环境运行。

```sh
HTTPS_TEST_OUTPUT="$(mktemp -d)" python3 tests/test_ethernet_https.py
python3 tests/test_ethernet_session.py --output-dir "$(mktemp -d)"
python3 tests/test_ethernet_link.py
python3 tests/test_erp_journal.py
bash tests/test_adh_runtime.sh
```

## 现场验收

2026 年 12 月 14 日北京时间 02:16:59.102，黄浦柜机使用 R19 完成有线认证并报告 ADH 已就绪。以下测试在同一台柜机的空置 40 号格口上进行。

| 现场时间 | 唯一开锁任务 | ERP 成功回执 | 同次启动内板端累计 FC10 应答增量 | 中位 / P95 / 最慢 |
| --- | ---: | ---: | ---: | --- |
| 02:17:29.768 至 02:18:59.768 | 102 | 102 | 102 | 0.678 / 2.104 / 4.869 秒 |
| 02:21:32.876 至 02:26:32.876 | 100 | 100 | 101 | 0.559 / 0.743 / 1.910 秒 |

90 秒压力窗口有 24 笔保留了独立板端事件，其余按同一启动的累计计数核对。五分钟窗口有 100 笔专项任务逐笔匹配到板端应答，累计计数还包括落入取样边界的例行任务。测试未涉及客户订单。现场没有门磁，成功次数以 ERP 收到板端正常应答为准。

在单独的领取回复丢失演练中，测试工具保留第一次领取记录并扣住回复。真机在 2.418 秒后重新领回同一任务，创建至 ERP 收到结果为 2.757 秒。按任务核对，板端有 1 个独立操作和 1 次正常 FC10 应答。
