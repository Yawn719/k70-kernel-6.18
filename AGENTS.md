# Vermeer 内核维护规则

本文件适用于整个仓库。每次开始修复、移植、重构或代码审查时，先读本文件，再读 [中文构建指南](README.zh-CN.md) 的相关段落。改动外部模块、HAL 或 EROFS 时同时读 [板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)。其他 AI 入口统一引用本文件。

## AI 查阅与维护变更历史

1. 阅读当前指南后，排查回归、修改已有行为或回答历史问题时，按子系统、错误原文或路径查阅 [变更历史](HISTORY.zh-CN.md)。先看最近的相关记录，再核对引入问题和后续修复的提交。
2. 用 `git show <提交> -- README.zh-CN.md` 查看当时的说明，用 `git show <提交> -- <源码路径>` 核实实现。缺少记录时用 `git log -G '<关键词>' -p -- <路径>` 查找。缺少对象时说明证据缺口，不推断旧版本行为。
3. 当前行为以工作树源码、生效配置和本次验证为准。历史日志只说明对应 ROM、槽位和镜像的结果，不能延续设备操作授权。
4. README 只写当前用法、限制和排障步骤。把变更原因、旧行为和有版本依据的验证结论写入历史文档。已提交项写实际提交号，尚未提交的修改单列，后续整理时补齐提交号。不要为补写编号改写已有提交，也不要收录设备标识、凭据或原始日志。

## 先确认问题与基线

1. 检查 `git status -sb`、`git diff` 和 `git diff --cached`。区分已有工作与本次变更，按路径暂存。保留用户修改、原始日志和可恢复的版本。未经明确授权，不覆盖已有提交、不推送或强推。
2. 使用 [ACK android17-6.18-lts @ 9a2b741e3933](https://android.googlesource.com/kernel/common/+/9a2b741e393318774a1b39b2dbc293e0415e9219) 对照实际修改。发布分支使用压缩快照提交 `ec47b3fc43412c3b70cda649d2e5b2d3fde1439b`，两者的 Git 树均为 `0467591cee4abc2fdb4f37422b1cf014243ed2f4`。按中文指南第 5 节验证基线后，用 `git diff <基线> -- <路径>` 包含未提交差异。升级时在独立分支重放并比较文件树和生效配置，同步更新文档和 `check_tree.py` 中的上游提交、压缩提交和树哈希。
3. 根据复现条件、首个错误和对应代码定位问题。核对 ROM 版本、构建模式、`OUT_DIR/.config`、内核版本和模块来源。历史实机记录只对应当时的镜像。缺少证据时标明假设，先做能独立完成的检查。

## 跟踪 LTS 与缩小公共差异

1. 跟踪 [android17-6.18-lts](https://android.googlesource.com/kernel/common/+/refs/heads/android17-6.18-lts)。升级前用 `git ls-remote` 核实分支，再获取对象并固定完整提交和树哈希。记录 Makefile 版本及 KMI，合入中的快照不能标为下一正式版。日常检查只读本地固定对象。
2. 在独立分支保留原 HEAD。分别用 `git diff --no-renames --name-status` 列出旧基线到新基线、旧基线到工作树的路径，另查 `git ls-files --others --exclude-standard`。核对新增、删除、重命名和模式变化。仅上游修改的路径直接保留新树，重叠路径以新接口、锁序和引用所有权为准移植板级差异，逐处复核自动合并结果。
3. 压缩快照必须直接引用固定 ACK 树，保留上轮快照为父提交，合入后确认祖先关系。用 `git diff <新基线> --` 回查全树，并对照升级前的配置请求、生效项及模块符号。同步维护本文件、根目录中英文指南、板级和工具 README、历史及检查常量。保留上游和第三方原始说明。
4. 迁移前查 `include/trace/hooks/`、`include/trace/events/` 及驱动本地事件的定义和实际调用点。记录输入、可写返回值、失败分支、注册阶段及最后一次使用。只读观察优先使用已有 tracepoint，决策只能用明确允许修改对应参数的 Android hook 或原生回调。不得从不完整的事件反推对象身份。
5. 回调不得保存短生命周期指针，在原子上下文不得睡眠。检查重复注册、部分失败回滚和卸载同步。限时观察结束后注销并在允许睡眠处同步，受限 hook 按实际注销能力安排生命周期。缺少等价接口时在公共路径保留最小调用并说明原因，关闭板级或调试配置时验证行为及符号依赖。
6. 用 `git diff --check` 和 `git diff --cached --check` 核对补丁。新增公共对象同步扩展 `check_board_off.sh` 或单独补编。对导出函数所在文件新增 trace 头时，核对 genksyms 是否引入额外类型。等最终构建退出后再比较 Module.symvers 的增删和 CRC，分别记录重编模块和预编译模块的校验范围。报告基线、冲突处理、仍需保留的公共差异、构建模式及未验证项。

## 让板级逻辑留在板级目录

- 优先使用已有 Android Vendor Hooks、tracepoints、设备树匹配和驱动原生回调。先确认锁、调用上下文、时序和对象生命周期。观察事件用 tracepoint，需要睡眠或再次挂载时使用允许该操作的回调。早期启动确有必要才用弱符号。
- 板级策略放在 `drivers/platform/xiaomi/vermeer/`，专用外设驱动按所属子系统组织。公共代码只留必要接口并说明原因。关闭 `CONFIG_XIAOMI_VERMEER` 时保留 ACK 行为，适合运行时识别的驱动还要检查设备匹配。禁止内核 Inline Hook、运行时改写内核指令或系统调用表。
- 保持 ACK 的根 `Makefile`、`gki_defconfig`、Bazel 定义及其他厂商 ABI 符号表。设备入口是 `build.mk`。只在 `arch/arm64/configs/vermeer/` 的所属片段维护配置，在 `vendor/xiaomi/vermeer/build/config.mk` 显式列出片段。禁止重复定义、编辑生成的 `.config` 作为修复或绕过配置校验。
- 不用全局放宽 DAC、SELinux、AVB、CFI 或读写权限来掩盖故障。禁止内核免授权提权、硬编码密钥和裸分区诊断写入。调试入口默认关闭，`su` 和 `adb root` 使用配套 Android 调试系统已有的授权机制。
- 保留许可证、来源、必要的 ABI 约定和 SELinux 标签。不得把 ROM、设备备份、日志、私钥、编译目录或临时副本加入提交。修改镜像布局、参数或兼容性时，同步维护对应 README 和测试。

## 保护设备与数据

- 日常构建和测试离线进行。操作设备前核对本次授权与目标设备。未获对应授权时不刷写、切槽、重启、清除数据、格式化或更改设备设置。不要根据上一次日志推断另一槽可用。A/B 共用用户数据。
- 官方 OTA 保留 ABL 选槽、`slotselect`、Boot Control、动态分区校验和加密策略。三份启动镜像必须来自同一轮构建并对应同一槽的系统。不得默认开启 `ALLOW_USERDATA_FORMAT`，不得用格式化解决解密或挂载故障。
- 复现启动故障前准备同一 ROM 的可恢复备份，核对哈希。记录测试槽、启动计数、内核版本和故障阶段，避免无界重启。分享日志前去除序列号、账号和密钥材料。

## 按改动范围验证

除非用户另有指定，交付内核时默认构建 debug 版（`VERMEER_DEBUG=1`、`VERMEER_BOOT_LOG=1`、`VERMEER_KASAN=1`）并提供集成 SukiSU 的 AnyKernel3 包。使用 `./build.sh --debug --sukisu` 或在 `make -f build.mk` 中指定 `VERMEER_DEBUG_SU=1`，校验时沿用相同参数。普通版用 `--release` 或把三项调试开关设为 0。

| 修改范围 | 最低验证内容 |
| --- | --- |
| 全部 | 在仓库根运行 `make -f build.mk check-vermeer`、`git diff --check`，提交前运行 `git diff --cached --check` |
| 配置、驱动、公共接口 | 对目标模式执行 `config` 和相关构建，检查 `vermeer.requested` 与 `.config`。公共路径再执行同一 `OUT_DIR` 的 `check-board-off`，补编超出抽样清单的对象 |
| 模块、HAL、DT、启动或挂载 | 用同一 ROM 和参数构建完整镜像，构建结束后运行 `verify-boot`，默认 DDK 模式同时运行 `verify-modules` |
| 调试或其他条件编译 | 分开输出普通版和受影响的可选模式，核对默认值和失败分支。无设备的测试使用模拟 ADB |

交付时报告修改原因、验证命令和未覆盖风险。明确区分主机测试、编译、镜像校验和本次实机结果。无法运行的检查写明原因，不以旧记录替代。具体命令见 [README.zh-CN.md](README.zh-CN.md)。
