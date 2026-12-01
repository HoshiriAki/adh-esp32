# adh-esp32

独立 ADH814E V1.0 控制板研究与 ESP32 上位机工程。与 TALOS / PROTORHEXIS 产品工程无依赖。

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

## 工程目录与导入进度

| 路径 | 状态 |
|---|---|
| research/ | 历史研究与当前基线已迁入 |
| evidence/ | 本轮 N-MOS JSONL 已迁入 |
| firmware/adh814e/ | R1.1 完整源码、PROTOCOL.md、测试及映射数据已导入（见 `firmware/adh814e/IMPORT_NOTES.md`） |
| firmware/esp32/ | 计划，未实现 |

`firmware/adh814e/` 为 R1.1 交付包的镜像，保持原相对路径不变，含 `build/adh814e.hex`（46,268 B，SHA-256 `09255B5A…`）与 `build/mapping.json`。构建与测试命令、以及硬件验收边界（哪些已实测、哪些仍未验证）见 `firmware/adh814e/IMPORT_NOTES.md`。历史图表/资料不自动晋升为业务映射。本仓库不改写固件、driver_map、极性表或现场配置。公开仓库不提交未审查的现场照片、私密配置和运行日志。
