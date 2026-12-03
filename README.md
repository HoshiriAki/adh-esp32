# adh-esp32

独立 ADH814E V1.0 控制板研究与 ESP32 通信控制终端工程，不依赖其他产品运行时或内部服务。

## ESP32 当前运行时工作包

[ESP32 工程](firmware/esp32/esp32_002_local/README.md)以已验证 HX118 / E100 / ERP 业务为基础，增加统一服务器会话、事件持久化、配置迁移及签名升级模块。实现状态、协议与实物阻塞详见工程文档，不将模拟或编译结果称为硬件验收。未部署设备，也未执行不可逆硬件配置。

[Issue #13 软件收敛说明](firmware/esp32/esp32_002_local/docs/ISSUE13_STABILIZATION.md)覆盖只读 PDP 资格、UART2 分配及 Wi-Fi 独立退避。[Node.js / TypeScript 服务端 SDK](sdk/server/README.md)提供当前设备协议、耐久存储契约、ERP 回执与签名 OTA 服务接口，可嵌入现有业务服务器；不绑定数据库或 Web 框架。

### Credits

Firmware Architecture & Engineering Contribution — PROTORHEXIS

贡献署名不表示 ADH 硬件或他人产品所有权，不参与任何认证或硬件控制。

## 当前基线（2026-12-01）

- ADH 固件：v1.2.2 / FW_VERSION 0x0105，工程包 R1.1（R1.1 仅修订文档与元数据，固件源码冻结）。
- 当前 13 路物理线束映射有历史连续性及动态响应支持；40 门业务坐标尚未标定。
- 本轮已复测 RAW24 逻辑锚点、W8-01 无负载端子及 W5 五路 Gate 响应。
- 继续 W8 复测；现场功率/空闲态/真实锁具及门号验收，与 ESP32 通信开发并行。
- RAW24 为实验诊断，不等于业务开门接口。

## 资料入口

- [硬件研究主线 #1](https://github.com/HoshiriAki/adh-esp32/issues/1)
- [当前研究与验收基线](research/2026-12-01-RAW24-BASELINE.md)
- [历史研究归档（保留历史判断）](research/archive/ADH814E_V1.0_CABINET_LOCK_MATRIX_RESEARCH.md)
- [最新 N-MOS 测量记录](evidence/2026-12-01/nmos_vgs_measurements.jsonl)
- [批量测量工具](firmware/adh814e/tools/adh814e_vgs_batch.py)：需配合 R1.1 包中的 adh814e_lab.py 和串口配置使用。
- [E81 物理线路关联表](hardware/mapping/e81_physical_lines.csv)
- **ESP32-S3 开发板资料**：[YN038-ESP32S3Dev](hardware/yn038-esp32s3dev/README.md)（原理图、尺寸图、S3 与 WROOM-1 手册）
- **4G Cat.1 模块资料**：[YN028-ML307R](hardware/yn028-ml307r/README.md)（厂商完整资料包 + 逐文件清单 + SHA-256）

## 工程目录与导入进度

| 路径 | 状态 |
|---|---|
| research/ | 历史研究与当前基线已迁入 |
| evidence/ | 本轮 N-MOS JSONL 已迁入 |
| firmware/adh814e/ | R1.1 完整源码、PROTOCOL.md、测试及映射数据已导入（见 `firmware/adh814e/IMPORT_NOTES.md`） |
| [ESP32 runtime](firmware/esp32/esp32_002_local/README.md) | HX118/E100/ERP 原业务及运行时扩展；硬件验收边界见工程文档 |
| hardware/mapping/ | E81 物理线路关联表已迁入 |
| hardware/yn038-esp32s3dev/ | ESP32-S3 开发板资料已迁入（4 份 PDF，约 3.5 MB） |
| hardware/yn028-ml307r/ | ML307R 4G Cat.1 模块厂商资料包已迁入（原件 zip 89.6 MB + 清单） |

`firmware/adh814e/` 为 R1.1 交付包的镜像，保持原相对路径不变，含 `build/adh814e.hex`（46,268 B，SHA-256 `09255B5A…`）与 `build/mapping.json`。构建与测试命令、以及硬件验收边界（哪些已实测、哪些仍未验证）见 `firmware/adh814e/IMPORT_NOTES.md`。历史图表/资料不自动晋升为业务映射。本仓库不改写固件、driver_map、极性表或现场配置。公开仓库不提交未审查的现场照片、私密配置和运行日志。

`hardware/` 下除映射数据外均为**厂商原始资料**（芯片手册、开发板原理图、模块资料包），只作设计输入，不构成本项目已验证的设计。其中 `hardware/yn028-ml307r/vendor/` 的 89.6 MB 厂商资料包是本仓库唯一的体积大头（仓库因此约 95 MB）；`*.pdf` / `*.zip` / `*.rar` / `*.hex` 已在 `.gitattributes` 标记为 binary，避免任何换行转换。
