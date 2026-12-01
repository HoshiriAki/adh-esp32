ADH814E 固定 5 芯蓝线 / 8 芯线组内扫描

安装：
1. 将 adh814e_group_sweep.py 放到 ADH814E-V1.0/tools/ 目录。
2. 确认同目录已有 adh814e_lab.py。
3. 在 ADH814E-V1.0 项目根目录运行：

   python tools\adh814e_group_sweep.py --port COM4 --plan-only
   python tools\adh814e_group_sweep.py --port COM4

实验行为：
- 使用 P02 的原子 Profile+坐标命令；固定 5 芯蓝线候选，改变 8 芯线。
- 先测试 8 芯绿色候选，然后红、黑、灰、黄、棕、紫。
- 默认跳过已报告成功的 P02 (10,2) 锚点，并把它追加到 measurements.jsonl。
- 每次命令只发送一次固件默认脉冲（现场状态为 300 ms），等待控制器回到 IDLE。
- 每次测试后输入 y/n/u/q；若开门，可填写实际位置和观察到的线色。
- 每次结果立即追加到 tools/measurements.jsonl，同时保存命令帧、响应帧、坐标、候选 bit、脉宽和观察结果。
- 已完成的候选会在下次运行时跳过；使用 --repeat-recorded 可重测。
- 使用 --repeat-anchor 可把已知成功的 P02 (10,2) 也纳入重测。

本轮不修改任何通道极性。P02 与连接器线→bit 映射仍是候选。未开门结果不单独证明线路映射错误；bit10 的 E01 实测尤其表明默认高电平会使对应 N-MOS 趋向关断。

依赖：项目现有 pyserial 环境。
