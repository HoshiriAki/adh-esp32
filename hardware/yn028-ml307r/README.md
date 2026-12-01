# YN028-ML307R — ML307R 4G Cat.1 蜂窝模块资料包

野牛物联网提供的 YN028-ML307R 核心板**完整原始资料包**，落库日期 2026-12-01。
包内 ML307R 属中移物联 OneMO 系列 4G Cat.1 模组。

原件未解压、未改动，作为单一可信来源保存在 `vendor/` 下；本 README 是它的清单与索引。

## 原件

| 项 | 值 |
|---|---|
| 文件 | [`vendor/野牛-YN028-ML307R-AT.zip`](vendor/野牛-YN028-ML307R-AT.zip) |
| 大小 | 93 943 786 B（89.6 MB） |
| SHA-256 | `7F41601795F59182E399A923A72EA10AF58D927B6007CE12104F33F77F5BE4B6` |
| 内容 | 35 个文件，解压后 109 310 476 B（104.25 MB） |
| 内部文件名编码 | **GBK**（未设置 UTF-8 标志） |

校验：

```powershell
Get-FileHash vendor\野牛-YN028-ML307R-AT.zip -Algorithm SHA256
# 应为 7F41601795F59182E399A923A72EA10AF58D927B6007CE12104F33F77F5BE4B6
```

## 解压注意（重要）

zip 内的中文文件名是 **GBK 编码**，且未置位 UTF-8 标志：

- Windows 资源管理器 / 7-Zip / Bandizip / WinRAR：直接解压，文件名正常。
- Linux / macOS `unzip`：会得到乱码文件名。用 `unzip -O gbk`（Info-ZIP ≥ 6.0）
  或 `7z x 野牛-YN028-ML307R-AT.zip`。
- Python：`zipfile` 取到的名字需 `.encode('cp437').decode('gbk')` 还原。

## 先读这三份

1. `野牛-YN028-ML307R产品说明文档.pdf` — 核心板如何使用、基本通信流程（厂商 readme 要求第一时间读）。
2. `野牛-YN028-ML307R-AT指令示例.pdf` — 通过 TCP/UDP/MQTT 连云（野牛服务器 / OneNET / 阿里云）并传输数据。
3. `2.模块数据手册及资料/AT_Commands_Reference_Guide_4G_Series_V1.7.0.pdf` — 完整 AT 命令参考。

## 包内清单

按 zip 内顶层目录组织，共 35 个文件 / 104.25 MB。

### 1.硬件原理图 — 0.24 MB

| 文件 | 大小 |
|---|---:|
| `YN028-307RM.pdf` | 123.3 KB |
| `YN028-ML307R.PcbLib` | 108.5 KB |
| `YN028-ML307R.SchLib` | 5.5 KB |
| `尺寸图.png` | 10.6 KB |

### 2.模块数据手册及资料 — 23.82 MB（18 个文件）

| 文件 | 大小 |
|---|---:|
| `AT_Commands_Reference_Guide_4G_Series_V1.7.0.pdf` | 4.22 MB |
| `硬件兼容性手册_ML307系列适用_V3.1.0.pdf` | 2.52 MB |
| `LwM2M用户手册_V4.2.0.pdf` | 1.82 MB |
| `扩展AT用户手册_4G系列_V1.4.0.pdf` | 1.69 MB |
| `TCP_IP用户手册_V4.8.0.pdf` | 1.60 MB |
| `ML307R_维护诊断工具用户手册_V1.0.1.pdf` | 1.59 MB |
| `HTTP_HTTPS用户手册_V6.0.5.pdf` | 1.35 MB |
| `FTP用户手册_V3.1.0.pdf` | 1.23 MB |
| `SSL用户手册_V5.1.0.pdf` | 1.19 MB |
| `MQTT用户手册_V6.5.0.pdf` | 1.14 MB |
| `ML307R_拨号上网用户手册_V1.0.0.pdf` | 1.04 MB |
| `ML307R_通信流程示例_V1.0.0.pdf` | 961.4 KB |
| `固件升级用户手册_V6.4.0.pdf` | 920.8 KB |
| `文件系统用户手册_4G系列_V3.3.0.pdf` | 908.5 KB |
| `LBS用户手册_4G系列_V1.4.0.pdf` | 708.0 KB |
| `ML307R_Android_RIL_驱动开发指导手册_V1.0.0.pdf` | 548.8 KB |
| `ML307R_参考设计_V001_20231012.pdf` | 418.6 KB |
| `ML307R硬件封装资料.rar` | 51.9 KB |

### 3.工具及驱动 — 54.76 MB（4 个文件）

| 文件 | 大小 |
|---|---:|
| `USB-CH340驱动/SETUP.EXE` | 234.5 KB |
| `串口工具/XCOM（正点原子 推荐使用）/XCOM V2.0.exe` | 396.5 KB |
| `串口工具/XCOM（正点原子 推荐使用）/dotNetFx40_Full_x86_x64.exe` | 48.11 MB |
| `网络调试软件/PortHelper.exe` | 6.03 MB |

> 这 54.76 MB 是 Windows 安装程序，跟固件/接线无关。其中 `dotNetFx40_Full_x86_x64.exe`
> 是 XCOM 需要的 .NET Framework 4.0 运行库安装包（厂商打包所致，不是模块资料）。

### 4.云平台对接资料 — 0.3 KB

| 文件 | 大小 |
|---|---:|
| `云平台配置文档.txt` | 0.3 KB |

### 5.源码例程 — 23.74 MB（5 个文件）

| 文件 | 大小 |
|---|---:|
| `111-ML307-F1-LTE-HAL.zip` | 1.97 MB |
| `121-ML307-F1-LTE-LiteOS.zip` | 8.05 MB |
| `131-ML307-F1-LTE-RTT.zip` | 12.61 MB |
| `源码例程说明文档.pdf` | 1.11 MB |
| `readme.txt` | 0.5 KB |

### 根目录 — 1.68 MB

| 文件 | 大小 |
|---|---:|
| `野牛-YN028-ML307R产品说明文档.pdf` | 1.28 MB |
| `野牛-YN028-ML307R-AT指令示例.pdf` | 408.3 KB |
| `readme必读.txt` | 0.5 KB |

## 已知注意点

- `5.源码例程` 的三个 SDK 示例面向 **STM32F1（STM32F103ZET6 / 正点原子 ELITE 开发板）**，
  不是 ESP32。跨平台使用时只能参考它的 **AT 命令交互流程**，不能直接搬代码。
  厂商 readme 给的串口接法：核心板 TX → MCU PA3，RX → MCU PA2，DEBUG 打印 PA9/PA10。
- 包内多处 CSDN 链接（OneNET / 阿里云配置教程）是厂商教程，非本项目文档。
- 全部内容为厂商原始文件，本项目**未**改动、未验证。

## 与 ADH814E 工程的关系

- 定位：给规划中的 ESP32-S3 网关（`firmware/esp32/`）当 4G 上行管道，走 UART + AT 命令。
- **目前尚未接入**：本目录是资料，不是已验证的集成方案；仓库里没有 ML307R 相关代码。
- 与锁控板（`firmware/adh814e/`）无直接关系，两者通过 ESP32 网关在逻辑上解耦。
