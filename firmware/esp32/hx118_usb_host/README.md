# HX118 USB Host — YN038 bring-up / ESP32-001

## Scope
复用现有 HX118，独立只读链路验收原型；不含锁具动作、网络服务或 ADH 固件修改。

## Hardware
YN038 Rev1.0: USB1 CH340C 用于 UART0 日志及烧录；USB2 原生 USB 的 GPIO19=D−、GPIO20=D+。USB2 的 CC1/CC2 为 4.7k 下拉，VBUS 经 D2 进入 VCC5.0，并非完整 Host Source 电路。不要假定普通 Type-C 转接头能提供主机角色与供电。
台架备选：短 USB-A 母座 breakout，D−→G19，D+→G20，USB GND 与 ESP32 GND 共地；VBUS 由独立稳压、限流、过流保护的 5V 电源供给。USB2 插座保持空置；USB1 正常供电；禁止将 VBUS 接 GPIO，禁止短接 D2 或并联电源。D+/D− 短且成对，排针与原 USB2 支路可能影响信号完整性，实测枚举确认；正式部署使用符合 USB 主机角色及 VBUS 控制要求的接口。HX118 至 ADH 维持既有 A/B 接线与适配器原有隔离结构，ADH 独立供电，断开 J12 TTL 及 PC 主站，初次只读测试隔离锁具负载。断电接线；上电后直流20V挡黑笔 USB GND、红笔外设 VBUS，确认约5V，注意相邻针脚勿短接。

## Build
先将 HX118 接 PC：macOS system_profiler SPUSBDataType；Linux lsusb；Windows 设备管理器硬件 ID。记录实际 VID/PID；本型号桥接芯片未确认。参考 ESP-IDF v5.4.1 官方 VCP 示例，注册 CH34x、CP210x、FT23x 驱动，自动选择唯一接入的兼容 VCP；不得同时连接其他 VCP。未支持的芯片、变体或需手工 RTS 的转换器不在此原型的资格范围内。USB Serial/JTAG 与 OTG 共享 PHY，使用 USB1/CH340C 监视。依赖范围取官方示例；首次成功构建后锁定 dependencies.lock 与 IDF 版本。

    idf.py set-target esp32s3
    idf.py build
    idf.py -p <USB1_SERIAL_PORT> flash monitor

## Test contract
9600 8N1，从站地址1，单事务，FC03 只读 FW_VERSION/MODEL_CODE/CAPABILITY。USB 分片累计到完整帧，验证地址、功能、长度、CRC；读超时500ms（USB TX 返回后），额外字节观察30ms，100ms轮询间隔。上述均为台架工程参数，不代表精确测量 RTU 线间隔。最多20次读取，首个失败结束该轮，拔插 HX118 重测。LINK PASS 与历史基线 MATCH 分开输出：固件字0105、型号0814、能力079F；版本变化不等于链路错误。当前仅注册兼容驱动，未绑定实测 VID/PID，生产实现应绑定并添加明确设备身份与链路诊断。USB 与 UART 只作为不同 Transport，后续业务复用同一协议。

## Evidence
本机 g++ -std=c++17 -Wall -Wextra -Werror -I main tests/probe_test.cpp -o /tmp/probe_test && /tmp/probe_test：11项主机侧协议测试 PASS（历史CRC向量、合成响应、长度、地址、功能、字节数、CRC、异常和版本变化）。未验证 FreeRTOS 流缓冲与实际 USB 驱动行为，未安装 ESP-IDF，交叉编译和实板枚举/通信均 NOT RUN；不提供已验证烧录产物。

## References
- YN038 原理图 Rev1.0 p1（原始私有资料，不重新分发）。
- https://github.com/espressif/esp-idf/tree/v5.4.1/examples/peripherals/usb/host/cdc/cdc_acm_vcp （CC0 示例结构）
- https://docs.espressif.com/projects/esp-idf/en/v5.4.1/esp32s3/api-reference/peripherals/usb_host.html
- https://github.com/HoshiriAki/adh-esp32/blob/main/firmware/adh814e/PROTOCOL.md
- #6 与 #1 E100（历史实机证据）
