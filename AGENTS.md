# Vermeer 内核维护规则

本文件适用于整个仓库。每次开始修复、移植、重构或代码审查时，先读本文件，再读 [中文构建指南](README.zh-CN.md) 的相关段落。改动外部模块、HAL 或 EROFS 时同时读 [板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)。其他 AI 入口统一引用本文件。

## AI 查阅与维护变更历史

1. 阅读当前指南后，排查回归、修改已有行为或回答历史问题时，按子系统、错误原文或路径查阅 [变更历史](HISTORY.zh-CN.md)。先看最近的相关记录，再核对引入问题和后续修复的提交。
2. 用 `git show <提交> -- README.zh-CN.md` 查看当时的说明，用 `git show <提交> -- <源码路径>` 核实实现。缺少记录时用 `git log -G '<关键词>' -p -- <路径>` 查找。缺少对象时说明证据缺口，不推断旧版本行为。
3. 当前行为以工作树源码、生效配置和本次验证为准。历史日志只说明对应 ROM、槽位和镜像的结果，不能延续设备操作授权。
4. README 只写当前用法、限制和排障步骤。把变更原因、旧行为和有版本依据的验证结论写入历史文档。已提交项写实际提交号，尚未提交的修改单列，后续整理时补齐提交号。不要为补写编号改写已有提交，也不要收录设备标识、凭据或原始日志。

## 先确认问题与基线

1. 检查 `git status -sb`、`git diff` 和 `git diff --cached`。区分已有工作与本次变更，按路径暂存。保留用户修改、原始日志和可恢复的版本。未经明确授权，不覆盖已有提交、不推送或强推。
2. 使用 [ACK 6.18.70](https://android.googlesource.com/kernel/common/+/8591b9b10dc02509971fa67932853ada7342e29a) 对照实际修改。发布分支使用压缩快照提交 `5286e61c8c8e87c6ba1116c7b70bfe55185b71e4`（ACK 完整历史压缩为 `squash ACK history up to android17-6.18-70`，旧根提交 `89a55ea1297392059a1e93c2c92aa19cb8edb4c2` 对应 6.18.68），两者的 Git 树均为 `5b5ecc4ae439bc2a49cdcebcc586d317bd661ec8`。按中文指南第 5 节验证基线后，用 `git diff <基线> -- <路径>` 包含未提交差异。升级时在独立分支重放并比较文件树和生效配置，同步更新文档和 `check_tree.py` 中的上游提交、压缩提交和树哈希。
3. 根据复现条件、首个错误和对应代码定位问题。核对 ROM 版本、构建模式、`OUT_DIR/.config`、内核版本和模块来源。历史实机记录只对应当时的镜像。缺少证据时标明假设，先做能独立完成的检查。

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
