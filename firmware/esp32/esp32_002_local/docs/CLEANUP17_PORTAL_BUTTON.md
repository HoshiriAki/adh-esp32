# Issue 17 §8/§9 — Portal / Button 限定清理证据

## 范围与基线

- 需求：[Issue 17](https://github.com/HoshiriAki/adh-esp32/issues/17)，仅第 8/9 节；共享任务 `task-32`。
- 开始时 Native Windows `git rev-parse HEAD` 实测为 `5875f8902419278040ea678d636b2a62e415ca81b40987992e4de0278d4418b6`，`git status --short` 无输出。
- 未引入框架、fallback、额外状态或替代验证器。未修改页面、CSP、HTTP routes、JSON decoder、超时、CMake、SDK、硬件映射。
- 本 worker 不执行完整 matrix / IDF 五 profile（由 Root 集成负责），不 commit/push，不操作设备/串口/flash/Actions。

## Before / After 与权威边界

### 1. write-only `p.client`

基线 [portal](<firmware/esp32/esp32_002_local/main/provision_portal.c>) 第 40 行声明 `atomic_int client`；第 52 行初始化为 -1；`worker()` 第 381/384 行分别写入 accepted fd / -1；`provision_portal_start()` 第 424 行重置为 -1。没有 `atomic_load` 或其他读取点。它不是 stop 的 fd 所有权或关闭依据。

After：删除字段、初始化和上述写入，不增加替代字段。accepted fd 仍是 [worker 局部变量](<firmware/esp32/esp32_002_local/main/provision_portal.c#L358-L375>)，worker 单独负责 client 的 shutdown/close。真正 stop 协调仍是 [stopping + listener shutdown + worker join/done](<firmware/esp32/esp32_002_local/main/provision_portal.c#L434-L452>)；`wait_fd()` 仍每至多 100ms 检查 stopping。没有复制 client fd 给 stopper，因此不会引入“worker 已关闭/复用后 stopper 再关闭旧 fd”的路径。请求 1800ms absolute deadline 未改。

### 2. EDNS OPT 子项遍历

基线 `dns_request()` 第 346–352 行遍历 option code/length envelope，但没有消费者使用 option code、value 或 envelope 结果；输出本来就只复制 question 到 `question_end`，ARCOUNT 归零。

After：只删除这段循环。唯一保留的报文外壳权威是 [dns_request](<firmware/esp32/esp32_002_local/main/provision_portal.c#L322-L356>)：

- 12..512 字节、既有 DNS header flags 约束、恰好一个 question、零 answer/authority、最多一个 additional；
- uncompressed bounded name，完整 question，OPT 必须 root owner / type 41、extended RCODE=0、EDNS version=0；
- 完整 11-byte OPT header，`question_end + 11 + RDLEN == packet_length` 精确相等；无 OPT 时 question 后必须无剩余字节；
- 不修改原先 flags 策略：普通 EDNS0 与 DO flag 可携带，既有 DNS header flags 拒绝规则不变；未新增 reserved-OPT-flags 规则；
- opaque RDATA 完全不解释、不反射。响应不含 OPT，A 返回本机地址，AAAA 为 NODATA。

有意变化：只要外壳精确合法，1/3-byte RDATA 或内部自称超长 option 的 RDATA 也被作为 opaque 字节忽略，而不是由已删除的内部 option envelope parser 拒绝。外层 RDLEN 越界/截断并未放宽。

### 3. Button `last_ms` / rollback 分支

基线 [FSM](<firmware/esp32/esp32_002_local/main/provision_button.c>) 第 13 行读取 `now_ms < fsm->last_ms`；第 20/23 行写入 `last_ms`，除此之外无消费者。该状态只服务于不属于生产时间源的回拨/wrap 重置分支。

唯一生产调用者 [button_task](<firmware/esp32/esp32_002_local/main/provision_button.c#L67-L79>) 使用非负 `esp_timer_get_time()` 转换毫秒，不使用墙上时钟。After：[header 契约](<firmware/esp32/esp32_002_local/main/provision_button.h#L13-L18>) 明确 now_ms 单调不回退、可相等、不 wrap；删除 `last_ms` 和回拨条件，保留首次初始化 memset。没有新增其他“时间异常”防御或状态。

[FSM 权威状态转换](<firmware/esp32/esp32_002_local/main/provision_button.c#L9-L46>) 保留 NULL 行为、boot-held/stuck-low 不触发、30ms debounce、100ms stable-release rearm、debounced press 后 5000ms hold、一次触发与释放后重触发。硬件 adapter 和默认禁用路径未改。

### 4. 明确保留的独立输入边界

[HTTP candidate_parse](<firmware/esp32/esp32_002_local/main/provision_portal.c#L183-L201>) 的 JSON/五字段/容量规则和 `config_store_setup_validate()` 调用原样保留；submit 仍发生在 parse/validate 成功之后。本任务未接触 worker 的候选验证或 Config Store 提交权威。

## Focused 测试增量

- [portal socket suite](<firmware/esp32/esp32_002_local/tests/test_provision_portal.py>)：真实生产 portal C + TCP/UDP，ASan/UBSan，原 7 项全部保留，新增 2 项。
  - 对 A / AAAA，empty OPT、无 DO / 有 DO、COOKIE、padding、unknown/多 option 均要求与无 EDNS 响应逐字节一致；1/3-byte opaque、内部长度不可解释的 opaque 同样不解析、不反射。
  - 拒绝截断 OPT、RDLEN 过大/过小/尾随数据、错误 owner/type/extended RCODE/version、错误 DNS flags、多 question、answer/authority/additional count、双 OPT。
  - 原 slow header/body、总 deadline 和 AP-address bind 用例保留。新增 12 轮 header/body stall → stop/restart → HTTP/DNS，以及 abrupt client disconnect，覆盖 close/rebind/descriptor reuse 生命周期。此测试是实际 socket 压力回归，不宣称穷尽全部线程调度。
  - 补充 well-formed 且未超 buffer 的非法候选字段，证明 validator 仍在 submit 前生效。fixture 的 Config Store validator 是边界 stub，不将它冒充完整 Config Store 规则资格测试。
- [button real-C FSM](<firmware/esp32/esp32_002_local/tests/test_provision_button.c>)：仅删除回拨/wrap 专项；所有原单调序列（包括既有近最大值但不 wrap 的序列）保留。新增非零 uptime/延迟采样、触发后 99ms release 不 rearm、100ms release rearm、重复 timestamp、29/30ms debounce 与 4999/5000ms hold 边界。
- [button runner](<firmware/esp32/esp32_002_local/tests/test_provision_button.py>) 未改；继续测试 FSM、GPIO adapter/notify/boot-held、缺省禁用、显式禁用、LED sole-worker，以及错误 SoC 编译拒绝。

## 实际环境、命令与结果

WSL `Ubuntu-24.04`，Python `3.12.3`，GCC `13.3.0`。以下是 Windows PowerShell 发起的实际 focused 命令；同一命令在修改前和修改后执行：

```powershell
wsl.exe -d Ubuntu-24.04 -- bash -lc 'cd /mnt/d/Socode/tmp/esp32/adh-esp32/.agents/worktrees/fixed-setup-password/.agents/worktrees/adh-redundancy-cleanup-17/firmware/esp32/esp32_002_local && python3 tests/test_provision_portal.py && CFLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1 -no-pie" ASAN_OPTIONS="detect_leaks=1:abort_on_error=1" UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" python3 tests/test_provision_button.py'
```

- 修改前：portal **7 tests, OK (13.444s)**；button FSM、enabled GPIO adapter、两种 disabled、LED、SoC guard 全部 PASS；组合命令 **exit 0**。
- 修改后首次：portal **9 tests, OK (17.274s)**；button 各项 PASS；组合命令 **exit 0**。
- 最后增补显式 DNS flags 用例后最终复跑：portal **9 tests, OK (18.493s)**；button FSM、enabled GPIO adapter、两种 disabled、LED、SoC guard 全部 PASS；ASan/UBSan 无报告；组合命令 **exit 0**。
- 最终 button 独立复跑（同 CFLAGS/ASAN_OPTIONS/UBSAN_OPTIONS，包含保留的非 wrapping 极值单调用例）：全部 PASS，**exit 0**。
- Native Windows `git diff --check`：无输出，**exit 0**。生产 diff 仅限本节列明的删除与时间契约注释，其他并行任务的文件不在本 worker 修改范围。

完整 host/sanitizer matrix、ESP-IDF 5.5.6 五 profile：**NOT_RUN by this worker，Root 负责**。硬件、真实 GPIO、实机慢客户端/网络、串口、烧录：**NOT_RUN**。
