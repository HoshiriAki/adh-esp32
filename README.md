# adh-esp32

独立 ADH814E V1.0 控制板研究与 ESP32 上位机工程。与 TALOS / PROTORHEXIS 产品工程无依赖。

## 当前基线（2026-12-01）

- ADH 固件：v1.2.2 / FW_VERSION 0x0105，工程包 R1。
- 当前 13 路物理线束映射有历史连续性及动态响应支持；40 门业务坐标尚未标定。
- 本轮已复测 RAW24 逻辑锚点、W8-01 无负载端子及 W5 五路 Gate 响应。
- 继续 W8 复测；现场功率/空闲态/真实锁具及门号验收，与 ESP32 通信开发并行。
- RAW24 为实验诊断，不等于业务开门接口。

## 资料入口

- [硬件研究主线 #1](https://github.com/HoshiriAki/adh-esp32/issues/1)
- [当前研究与验收基线](research/2026-12-01-RAW24-BASELINE.md)
- [历史研究归档（保留历史判断）](research/archive/ADH814E_V1.0_CABINET_LOCK_MATRIX_RESEARCH.md)
- [最新 N-MOS 测量记录](evidence/2026-12-01/nmos_vgs_measurements.jsonl)
- [批量测量工具](firmware/adh814e/tools/adh814e_vgs_batch.py)：需配合 R1 包中的 adh814e_lab.py 和串口配置使用。

## 工程目录与导入进度

| 路径 | 状态 |
|---|---|
| research/ | 历史研究与当前基线已迁入 |
| evidence/ | 本轮 N-MOS JSONL 已迁入 |
| firmware/adh814e/ | 批量工具已迁入；R1 完整源码、原始协议、测试及映射数据待导入 |
| firmware/esp32/ | 计划，未实现 |

R1 原包中的 PROTOCOL.md、tools/adh814e_mapping.py、docs/HARDWARE_MAPPING.md 及测试为后续开发输入，完整导入时保持相对路径不变。历史图表/资料不自动晋升为业务映射。此迁移分支不改写固件、driver_map、极性表或现场配置。公开仓库不提交未审查的现场照片、私密配置和日志。
