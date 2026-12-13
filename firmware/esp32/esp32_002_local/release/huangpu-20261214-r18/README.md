# 黄浦 ESP32-S3 柜机 R18 现场镜像

版本为 `huangpu-20261214-r18`，OTA 更新序号为 18。设备为黄浦 YN038 V1.1（ESP32-S3、16 MiB Flash），通过 W5500 以太网连接 ERP，通过 HX118 USB-RS485 控制 ADH814E。R17 归档提交为 `0502e5e6bc6d4a43ef03deb4bfdf77795ae9eb7a5775784b24c86f78536b1020`。复核 R17 的源码指纹时请使用该提交。

R18 将现场有线 RESULT 的等待预算调整为 2 秒，带领取票的 POLL 保持 1.5 秒。新建连接在第一次读取 HTTP 响应时应用相应预算，已有绝对截止时间仍生效。READY 遥测可附带最近一次有线请求失败的类型、阶段、设备运行时间、耗时、连接复用状态和重试次数。

`release-18.bin` 为签名清单对应的原始应用镜像，大小为 **1,348,144 字节**，SHA-256 为 `32a37962ae54203d1aeb2fa040c850a938b2c707f03d608209c7e63f35fb2538`。`manifest-18.json` 的镜像长度、SHA-256、更新序号及 RSA 签名已通过 SDK 校验。`public.pem` 文件 SHA-256 为 `47d8f921c6e435ecc3bbfd93963342d04e750261486c18e772ee2c31b151600a`。设备凭据由现场 NVS 提供。

## 校验与构建

在本归档对应提交的 `firmware/esp32/esp32_002_local` 目录运行。源码清单覆盖完整的 238 个项目文件，归档校验清单覆盖镜像、签名清单、公钥、完整 SDK 配置及源码清单。

```sh
archive=release/huangpu-20261214-r18
shasum -a 256 -c "$archive/SOURCE_SHA256SUMS"
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
```

使用 ESP-IDF **v5.5.6**（`880a203ae603d08a94d06aa01e0d6761958e5e9e`）和该版本的 ESP32-S3 工具链。从项目目录执行以下命令，`dependencies.lock` 固定四个 USB Host 组件的版本与哈希。

```sh
. "$IDF_PATH/export.sh"
export IDF_COMPONENT_MANAGER=1
cp release/huangpu-20261214-r18/sdkconfig sdkconfig
idf.py -B build-r18 -DPROJECT_VER=huangpu-20261214-r18 reconfigure build
shasum -a 256 build-r18/esp32_002_local.bin
```

隔离重建得到同样长度的应用，SHA-256 为 `f6cf0c8e9d1c7f708db1e0ea7dd0ec7026f95a640bdeb666d5adbea96f821f66`。构建配置会写入编译时间及 ELF 摘要。本次逐字节比对发现 70 字节不同，均位于编译时间（偏移 113、115–116、118–119）、ELF SHA-256（176–207）和镜像校验字节及尾部 SHA-256（1,348,111–1,348,143）。偏移从 0 起算。两份镜像的尾部 SHA-256 各自校验通过。精确核对已签名的镜像时，以本目录原始应用为准。

## 主机验证

隔离源码目录中的以下五项验证通过，覆盖有线请求时间窗、网络会话、以太网链路、ERP 去重和 ADH 通信。在已导出 `IDF_PATH` 的环境运行。

```sh
HTTPS_TEST_OUTPUT="$(mktemp -d)" python3 tests/test_ethernet_https.py
python3 tests/test_ethernet_session.py --output-dir "$(mktemp -d)"
python3 tests/test_ethernet_link.py
python3 tests/test_erp_journal.py
bash tests/test_adh_runtime.sh
```

## 现场验收

上海时间 2026-12-14T02:03:49.586+08:00，实板通过有线认证和柜控身份核验，启动标识前 8 位为 `cb623955`。以下测试使用预留的空格口 40。

| 窗口 | 任务 | 成功回执 | 板端正常开锁应答累计增量 | 中位 / P95 / 最大耗时 |
| --- | ---: | ---: | ---: | --- |
| 02:04:20 至 02:05:50 | 124 | 124 | 124 | 0.684 / 1.063 / 1.799 秒 |
| 02:07:28 至 02:12:28 | 100 | 100 | 103 | 0.560 / 0.957 / 4.017 秒 |

五分钟窗口额外包含 3 笔正常例行测试。板端的 103 次应答与 100 笔专项、3 笔例行逐条对上。

在单独的首次领取回复丢失试验中，同一任务在 2.314 秒后重新领取，2.638 秒后 ERP 收到成功回执。板端同任务只有一次正常应答。90 秒密集测试按板端累计数核对，逐笔可选日志在队列满时会丢弃。柜机没有门磁。

另观察到无在途任务的一段 15.872 秒轮询间隔。原服务端认证尚有效，设备在 7 秒传输重试用尽后重建会话，第一次 TLS 连接又耗时 8.004 秒。这个窗口中没有客户订单。
