# 黄浦 ESP32-S3 柜机 R22

`huangpu-20261214-r22` 使用 TLS 1.2 会话恢复，缩短 W5500 有线网关重新连接 ERP 时的握手。硬件为 YN038 V1.1、ESP32-S3、16 MiB Flash、HX118 USB-RS485 和 ADH814E。

R21 五分钟测试最慢的一笔共 9.296 秒。ERP 建立任务后 8.948 秒才第一次派发，随后 0.348 秒收到正常回执。板端记录 ADH 用时 0.174 秒。该笔只派发一次。另三个 R21 自然重连样本测得 TCP 加 TLS 分别为 2.688、2.663、2.677 秒；这些样本无法单独解释前述任务的全部等待时间。

## 会话恢复

R22 在完成服务器证书验证后缓存一个 TLS 1.2 会话，最长五分钟。只有同一 ERP 主机与端口、同一有线网络世代和链路才能复用。时钟倒退、证书链有效期变化至界外、认证拒绝或冷握手失败会使缓存失效。服务器拒绝恢复时可以进行完整握手。重启后从完整握手开始。成功缩短多少时间取决于当时的网络和服务器是否接受恢复。

项目 CMake 根据两个 SDK 源文件的 SHA-256 校验 ESP-IDF v5.5.6，在构建目录生成 `esp_tls_mbedtls.c` 和 `transport_ssl.c`。构建所需的代码位于 [tools/tls-resume](../../tools/tls-resume)，包含 CMake、准备脚本和补丁。SDK 安装本身可只读使用。网络策略、缓存边界和原有 `coldRetry` 字段见[设备协议](../../docs/DEVICE_PROTOCOL_V1.md)。

## 发布物

| 项目 | 归档值 |
| --- | --- |
| 清单 | `manifest-22.json`，计数 22，目标 `YN038-V1.1`，型号 `0x0814` |
| 签名对应的应用 | `release-22.bin`，1,353,408 字节 |
| 应用 SHA-256 | `70c8712a9e038e773d3b1ee98f8ff29eb132a61c96587772903e70480dbcd81f` |
| 验签公钥文件 SHA-256 | `47d8f921c6e435ecc3bbfd93963342d04e750261486c18e772ee2c31b151600a` |
| 本次构建源码输入包 SHA-256 | `fd8f3fc7abd9dc5e3ede7f5f7dc016fd7817626910aceb38f041af0b7c6622bf` |
| 完整 sdkconfig SHA-256 | `85754ae7f825f47d7cdbfd24802b0c06be80274fb3f332f44ab216b851cdacfb` |
| 分区表二进制 SHA-256 | `df46353112f6b7c4b3fe26aa2212f5cf2682c775c362ad33f2fb610e9d95b6bb` |

归档的应用与签名时使用的构建产物逐字节相同，使用 R21 的同一公钥通过了仓库服务端 SDK 验签。源码清单列出 246 个项目文件，相对 R21 提交 `43fa89232314ee486fd3e16a758d2619f292686416391c444ea0418fd09dbfdc` 有 14 个文件新增或更新。完整 sdkconfig 开启 `CONFIG_ESP_TLS_CLIENT_SESSION_TICKETS`。OTA 应用写入大小为 2 MiB 的 OTA 分区。布局内的 1 MiB factory 分区无法容纳这个镜像。

## 独立构建与核验

检出本次归档所在提交，使用 ESP-IDF v5.5.6，提交 `880a203ae603d08a94d06aa01e0d6761958e5e9e`，含其子模块。准备 Python、CMake、Ninja、patch 与 IDF 工具链。组件管理器按项目的 `dependencies.lock` 获取 USB 驱动依赖。以下命令从仓库根目录开始。

```sh
. "$IDF_PATH/export.sh"
cd firmware/esp32/esp32_002_local
archive=release/huangpu-20261214-r22
shasum -a 256 -c "$archive/SOURCE_SHA256SUMS"
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
cp "$archive/sdkconfig" sdkconfig
export IDF_COMPONENT_MANAGER=1
idf.py -B build-r22 -DPROJECT_VER=huangpu-20261214-r22 reconfigure build
```

在空目录使用上述项目文件、完整 sdkconfig 和校验过的四个锁定 USB 组件重建成功。两次编译的分区表和实际编译的两份 SDK 补丁源文件完全相同。本次独立重建应用为 1,353,424 字节。ELF 只读数据段内的 SDK 补丁源路径随构建目录变化，同时本配置启用了编译日期和时间。须通过签名清单核对现场发布镜像的确切字节。

## 回归

| 验证范围 | 结果 |
| --- | --- |
| 本机真实 TLS 1.2 | 在独立目录编译 IDF 的原生 mbedTLS 并运行 `tests/test_tls_resume.py`。服务端依次观察到完整握手、会话恢复、服务器清空状态后的完整握手及错证书在 HTTP 前被拒。全部 11 个分配的会话得到释放。 |
| 生产 HTTPS 代码 | ASan/UBSan 回归覆盖主机及认证范围、证书失败清理、W5500 路由和 R20/R21 的有效回复边界。 |
| 主机回归 | 研发沿用 R21 的宿主夹具适配，25 个测试入口完成。其中 E100 的 40 格逐帧比对、非法坐标、身份核验、FC10 应答和幂等回归通过。 |

独立 TLS 测试只需要本仓库、同版 IDF、主机 C 编译器及 OpenSSL。激活 IDF 后，在上面的项目目录执行以下命令。该测试使用回环地址和临时生成的证书。

```sh
export ML307_MBED_BUILD="$(mktemp -d)"
cmake -S "$IDF_PATH/components/mbedtls/mbedtls" -B "$ML307_MBED_BUILD" \
  -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF -DUSE_SHARED_MBEDTLS_LIBRARY=OFF
cmake --build "$ML307_MBED_BUILD" -j4
python3 tests/test_tls_resume.py
```

## 黄浦现场验证

12 月 14 日 08:57:49.199，黄浦实板首次上报已认证的 R22、有线网络和合格的 ADH814E。签名包由在线柜机自动领取。升级前后 ERP 是同一进程，启动时间相同。下列诊断使用预留的 40 号格，耗时从 ERP 创建任务到 ERP 收到柜控板执行回执。

| 场景 | ERP 正常执行回执 | 中位数 | P95 | 最慢 |
| --- | --- | --- | --- | --- |
| 90 秒，上一笔收到回执后立即发下一笔 | 107/107 | 0.686 秒 | 1.976 秒 | 2.403 秒 |
| 5 分钟，相邻指令至少 3 秒 | 96/96 | 0.893 秒 | 3.838 秒 | 6.498 秒 |
| 首次领取回复在服务端丢弃一次 | 1/1 | 重发同一任务耗时 2.003 秒 | 最终回执 2.338 秒 | 柜控动作 1 次 |

90 秒内同启动板端正常 ACK 总数增加 107，有 23 笔另存有逐笔板端事件。5 分钟内 96 笔专项和 1 笔后台常规诊断均找到了各自的单一板端 ACK。2 笔专项重复上报 RESULT，逐笔仍各只有 1 个电控板 ACK。柜机没有门磁，数据能确认的是控制板应答。

截至五分钟测试结束，香港服务器在 29 条以黄浦轮询或回执为首个请求的新连接中确认恢复 28 条。26 条恢复的轮询连接从服务器接受 TCP 连接到 HTTP 入站的中位为 80 毫秒。R21 九分钟对照中的 9 条同口径完整握手连接中位为 2.650 秒。首两笔 R22 恢复，柜机独立报告 TCP 加 TLS 分别耗时 107 和 93 毫秒。期间一次完整握手需 2.634 秒，之后一次恢复需 77 毫秒。5 分钟开柜压力窗口最慢仍有 6.498 秒；开柜到回执还受领取回复的送达和回执上报影响。
