# 黄浦 ESP32-S3 柜机 R17 现场镜像

版本为 `huangpu-20261214-r17`，OTA 更新序号为 17。目标硬件是 YN038 V1.1（ESP32-S3、16 MiB Flash），使用 W5500 有线网络和 HX118 USB-RS485。源码位于本项目根目录，历史现场归档基线为 [PR #23](https://github.com/HoshiriAki/adh-esp32/pull/23) 的提交 `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc`。

`release-17.bin` 是生成签名清单时使用的原始应用镜像，大小为 **1,347,632 字节**，SHA-256 为 `16959c3fa21b073f4f71883962b51cff7ad22aba895df49cf21590fff53d9cc7`。设备身份、联网凭据与维护配置保存在设备 NVS。签名清单 `manifest-17.json` 和验证公钥 `public.pem` 可供离线核验。用可信渠道保存的公钥指纹核对验签公钥，其 SHA-256 文件摘要为 `47d8f921c6e435ecc3bbfd93963342d04e750261486c18e772ee2c31b151600a`。

## 校验文件与源码

从 `firmware/esp32/esp32_002_local` 目录运行。第一条检查项目文件，第二条检查归档中的镜像、签名清单、公钥、构建配置及源码校验清单。

```sh
archive=release/huangpu-20261214-r17
shasum -a 256 -c "$archive/SOURCE_SHA256SUMS"
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
```

## 重新构建

工具链为 ESP-IDF **v5.5.6**，对应提交 `880a203ae603d08a94d06aa01e0d6761958e5e9e`。使用已安装该版本及 ESP32-S3 工具链的环境，在项目根目录运行以下命令。组件管理器依据 `dependencies.lock` 获取固定版本的 USB Host 组件。归档的 `sdkconfig` 包含本次完整配置。

```sh
. "$IDF_PATH/export.sh"
export IDF_COMPONENT_MANAGER=1
cp release/huangpu-20261214-r17/sdkconfig sdkconfig
idf.py -B build-r17 -DPROJECT_VER=huangpu-20261214-r17 reconfigure build
shasum -a 256 build-r17/esp32_002_local.bin
```

本次用隔离目录重建，得到同样长度的应用，SHA-256 为 `c179d186cf0b628345ff6ab00a77a614118a2eab5b17c8cdee87528ac37d2d66`。该配置把编译时间与 ELF 摘要写入应用。逐字节比较的 67 个差异全部位于编译时间（偏移 115–116）、ELF SHA-256（176–207）、镜像校验字节及尾部 SHA-256（1,347,599–1,347,631）。偏移从 0 起算。两份镜像各自的尾部 SHA-256 均与其内容匹配。要复核已签名的交付件，请使用本目录原始镜像的摘要。

## 主机验证

在项目根目录运行以下命令。宿主机需备有 Python 3、C 编译器和支持地址与未定义行为检查的工具链。验证覆盖 ADH 总线等待与 FC10、ERP 命令跨重投和重启的去重、有线恢复以及 HTTPS 传输；四项均已在隔离源码目录跑通。

```sh
bash tests/test_adh_runtime.sh
python3 tests/test_erp_journal.py
python3 tests/test_erp_recovery.py
HTTPS_TEST_OUTPUT="$(mktemp -d)" python3 tests/test_ethernet_https.py
```

## 现场验收

上海时间 2026-12-14T01:52:17.273+08:00，现场设备通过有线重新认证，柜控身份核验通过。启动标识前 8 位为 `d034603e`。测试使用预留的 40 号空格。

| 实测窗口 | 任务数 | ERP 成功回执 | 本次启动板端正常 FC10 应答增量 | 中位 / P95 / 最大耗时 |
| --- | ---: | ---: | ---: | --- |
| 01:52:48 至 01:54:18 | 109 | 109 | 109 | 0.687 / 1.108 / 10.638 秒 |
| 01:56:10 至 02:01:10 | 94 | 94 | 94 | 0.621 / 4.875 / 11.229 秒 |

首次领取回复刻意丢弃后，柜机在 2.357 秒后重新领到同一任务。ERP 在任务创建后 2.677 秒收到成功回执，板端只记录一次正常开锁应答。

90 秒压力测试仍有一笔等了 10.638 秒，其中 10.337 秒发生在领任务前。五分钟测试有三笔超过五秒。柜控总线短暂被占用导致的“未发送”在这两轮均未出现。柜机未安装门磁，物理门位置须现场确认。
