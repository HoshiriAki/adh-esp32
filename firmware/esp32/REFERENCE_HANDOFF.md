# ESP32 上位机资料交接（2026-12-01）

## 研究交接状态

ADH814E 柜体独立寻址研究已完成，后续 ESP32 开发交还原团队。以 [E99](https://github.com/HoshiriAki/adh-esp32/issues/1#issuecomment-7314879553) 与 [E100](https://github.com/HoshiriAki/adh-esp32/issues/1#issuecomment-7315306032) 为最终现场证据：本柜 40/40 位置正确、五组顺序一致、未报告额外开门。固件版本字 0x0105；实板 HEX 同一性、长期运行及 ESP32 硬件通信未验收。旧 P02 研究记录作为历史保留，CAL-001 (#4) 暂停耦合补偿工作。

ADH 既有源码与协议位于 `firmware/adh814e/`；迁移 PR #3 已合并。不要把其中历史候选映射或旧验收数字误认为 E100 的最新研究状态。

## 原始资料清单

以下文件均已在原研究资料库 LEARN anything 中查到文件记录。原始字节导出未获授权，本次仅提交文件索引，尚未提交 PDF/ZIP 原件。大小为资料库元数据，不是本次重新计算的校验值。

| 原文件名 | 字节数 | 建议存放位置 |
|---|---:|---|
| 01-YN038-esp32S3Dev-原理图.pdf | 148476 | hardware/esp32/YN038/ |
| 02-YN038-esp32S3Dev-尺寸图.pdf | 120215 | hardware/esp32/YN038/ |
| esp32-s3_datasheet_cn.pdf | 1718310 | hardware/esp32/espressif/ |
| esp32-s3-wroom-1_wroom-1u_datasheet_cn.pdf | 1683468 | hardware/esp32/espressif/ |
| 野牛-YN028-ML307R-AT.zip | 93943786 | hardware/esp32/YN028/（原包，先核查公开再分发权限） |
| esp32-cabinet-start.zip | 19467 | firmware/esp32/（此前生成的起步工程，未验收；建议解包检查后再导入源码） |

硬件选型历史：YN038 开发板 / ESP32-S3-WROOM-1；YN028-ML307R CAT1 核心板。具体引脚、电气条件、AT 指令与模组规格请以原始资料及后续实测为准，不在索引中补造缺失的内容。

## 开发目标交接

- 主目标是设备与服务器之间的通信；保持上位机轻量。
- 附加能力：离线事件记录、本地调试与受认证的无线连接；公共 Wi-Fi 环境避免影响其他网络服务。
- 维持设备独立性，不与 TALOS / PROTORHEXIS 耦合。
- 交接后的具体 ESP32 实现、接口选择及现场验收由原团队负责。

## 归档状态

REFERENCE_INDEX_COMMITTED / ORIGINAL_BINARY_IMPORT_PENDING / ADH_ADDRESSING_RESEARCH_COMPLETE / ESP32_DEVELOPMENT_HANDED_OFF

本交接不修改 ADH 固件或设备，不生成新的控制指令，也不宣告 ESP32 已完成。
