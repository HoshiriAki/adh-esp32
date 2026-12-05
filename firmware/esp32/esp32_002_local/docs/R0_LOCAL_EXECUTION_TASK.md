# R0 本地执行任务 — Host 回归与现场 profile 构建

**执行分支：** `esp32-integrated-development`  
**目标基线：** PR #23 现场业务源码，精确来源提交 `d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc`  
**当前开发分支预期提交（任务创建时）：** `418e0385b2c765ff28a5cb42f876f7e821b1b226ac962a5a180b7bea8fc2b419`  
**执行类型：** 只读验证，不修改生产源码。

## 1. 目标

在用户本地 Windows / WSL 工程环境中，对精确 PR #23 业务基线执行：

1. 基线和工作区身份核对。
2. 现场镜像 SHA-256 归档校验。
3. 完整 25 项 Host 回归 runner。
4. ESP-IDF v5.5.6 黄浦现场 profile 构建。
5. 构建前后工作区洁净性核对。
6. 形成包含命令、环境、退出码、日志路径、摘要和限制的执行报告。

本任务不实现修复。发现失败时停止对失败项作出 PASS 声明，保留原始日志，报告精确错误和复现命令；不要顺手修改测试或生产源码。

## 2. 严格禁止

- 不修改、格式化、自动修复或重写任何生产源码、测试、配置或协议文件。
- 不执行 `git merge`、`git rebase`、`git reset`、`git clean`、force push。
- 不触发 GitHub Actions。
- 不烧录 ESP32，不打开 COM/串口，不执行 esptool flash/write/erase。
- 不连接真实 ERP 服务器，不领取真实任务，不发送真实物理控制命令。
- 不操作 W5500、ML307R、HX118、ADH 控制器或门锁。
- 不操作 NVS、Flash 分区、eFuse、Secure Boot 或 Flash Encryption。
- 不把 Host PASS、编译 PASS 或模拟结果标记为硬件 PASS。
- 不把历史 fd9459d 的资格记录转写为 PR #23 当前提交的资格。

## 3. 阶段 A：基线身份核对

在仓库根目录执行并保存输出：

```sh
git status --short
git branch --show-current
git rev-parse HEAD
git rev-parse HEAD^{tree}
git show -s --format=fuller HEAD
git merge-base HEAD d8702c84f9bea24498f418735869d737e5cb89770b50b7e244e157cefa54affc
```

确认：

- 当前分支为 `esp32-integrated-development`。
- HEAD 是本任务预期提交或其后续、且没有丢失 PR #23 来源提交。
- PR #23 来源 commit 是当前分支祖先。
- 工作区没有用户未提交改动。若有任何未提交改动，立即停止，不 stash、不覆盖、不清理；原样报告。
- `DEVELOPMENT.md`、`FIELD_BASELINE_R0.md`、`ADH_FULL_DUPLEX_COMMUNICATION_CONTRACT.md`、`FIRMWARE_STATUS.md` 均存在。

若本地分支落后，先报告，不擅自拉取或切换分支。

## 4. 阶段 B：现场镜像归档校验

目录：

`firmware/esp32/esp32_002_local/release/huangpu-20261205/`

执行：

```sh
sha256sum -c SHA256SUMS
```

Windows PowerShell 可使用：

```powershell
Get-FileHash .\esp32_002_local.bin -Algorithm SHA256
```

期望 SHA-256：

```
f3a1c62c766ab764c4d65dec2bf64dadd600b8bf5a3e11e9f033a35d407ba4bc
```

同时记录镜像字节数、SHA256SUMS 校验结果和归档 README 中的现场信息。不要尝试烧录或解包后写回设备。

## 5. 阶段 C：完整 Host 回归

工作目录：

`firmware/esp32/esp32_002_local`

命令：

```sh
python tests/run_all.py
```

Runner 当前编排 25 个顶层命令，详见 `docs/FIELD_BASELINE_R0.md` §6。

要求：

- 运行完整 runner，不跳过失败项。
- 保存完整 stdout/stderr、每个子命令的退出码和总退出码。
- 记录 Python、C compiler、操作系统、sanitizer 和相关依赖版本。
- 某项失败后，允许 runner 按自身既定逻辑继续收集其他结果；最终必须汇总所有失败项。
- 不得将某一项 PASS 扩展为整个 Host suite PASS。
- 不修改任何测试来让 runner 变绿。

## 6. 阶段 D：ESP-IDF 现场 profile 构建

必须确认实际使用的 ESP-IDF 版本为 **v5.5.6**，目标为 ESP32-S3。

记录：

```sh
idf.py --version
python --version
cmake --version
ninja --version
```

构建工作目录必须独立，不能覆盖任何已有用户 build 目录或产物。

按现场归档 README 指定配置：

```sh
cd firmware/esp32/esp32_002_local
cp release/huangpu-20261205/sdkconfig sdkconfig.huangpu
idf.py -B build-r0-huangpu -D SDKCONFIG="$PWD/sdkconfig.huangpu" \
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.erp.defaults;sdkconfig.ota.defaults;release/huangpu-20261205/ethernet.defaults' build
```

注意：

- 如果 `sdkconfig.huangpu` 或 `build-r0-huangpu` 已存在，先停止并报告，不覆盖。
- 若仓库策略要求 build 输出放在仓库外，使用仓库外的等价路径，并确保 SDKCONFIG 与 DEFAULTS 路径指向精确同一份配置。
- 不运行 `idf.py flash`、`idf.py erase-flash` 或任何串口命令。
- 构建失败时保存完整 CMake/Ninja 日志、配置摘要和第一处真实失败；不要修改依赖、Kconfig 或源码后重试。
- 记录最终 ELF/BIN 大小，但不要声称新 BIN 与现场归档镜像 bit-for-bit 相同；README 已说明构建元数据可能变化。

## 7. 阶段 E：工作区与证据核对

验证前后执行：

```sh
git status --short
git diff --exit-code
git diff --cached --exit-code
```

若构建产生了未跟踪文件，确认它们全部位于指定的临时构建目录；不要删除或清理用户已有文件。

日志和产物摘要保存到仓库外的独立目录，目录名包含精确 HEAD SHA。不得把日志、NVS、实际凭据、临时密钥、设备身份秘密或含敏感信息的 build cache 提交到 Git。

## 8. 交付报告格式

报告至少包含：

| 字段 | 内容 |
|---|---|
| Branch / HEAD / Tree | 精确 Git 身份 |
| Worktree before / after | 洁净状态 |
| Source ancestry | PR #23 head 是否为祖先 |
| Field artifact SHA-256 | 期望值与实际值 |
| Host runner | 总状态、25 项逐项状态、退出码 |
| Compiler / Python / OS | 实际环境 |
| ESP-IDF | 必须显示 v5.5.6 或说明不匹配 |
| Field profile build | PASS / FAIL / NOT_RUN |
| Build artifacts | 路径、大小、SHA256 |
| Hardware qualification | 全部保持 NOT_RUN，除非本任务之外另有本轮实机证据 |
| Failures | 精确首错、完整日志路径、复现命令 |
| Scope deviations | 任何偏离及原因 |

结论只允许：

- `HOST_REGRESSION=PASS|FAIL|NOT_RUN`
- `FIELD_PROFILE_BUILD=PASS|FAIL|NOT_RUN`
- `ARTIFACT_CHECK=PASS|FAIL|NOT_RUN`
- `WORKTREE_INTEGRITY=PASS|FAIL`
- `FIELD_BASELINE_PARITY=BLOCKED`，直到真实硬件矩阵也满足 `FIELD_BASELINE_R0.md` §7 和 §9。

## 9. 完成后的行为

只提交本地执行报告给 Owner 审阅。不要自动修复、提交、推送、创建 PR、合并、部署或烧录。

Host / build 报告完成后，再由 Owner 决定是否安排目标柜机硬件回归。
