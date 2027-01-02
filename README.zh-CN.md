# Redmi K70（Vermeer）Android 17 内核

[English](README.md) · [维护规则](AGENTS.md) · [变更历史](HISTORY.zh-CN.md) · [外部模块与 HAL](vendor/xiaomi/vermeer/README.zh-CN.md) · [板级配置](arch/arm64/configs/vermeer/) · [平台驱动](drivers/platform/xiaomi/vermeer/)

本仓库为 Redmi K70（SM8550，Kalama）提供 Android 17 的 4 KiB 内核和配套厂商覆盖层。基线为 [ACK android17-6.18-lts @ 9a2b741e3933](https://android.googlesource.com/kernel/common/+/9a2b741e393318774a1b39b2dbc293e0415e9219)，KMI 代数 6。参考输入为国行官方全量 OTA `OS4.0.2.0.XNKCNXM`。

**先核对 ROM、目标槽和备份。** 每轮构建的三份启动镜像、模块与系统必须匹配。主机校验覆盖布局与内容，启动、解密、OTA 合并和功耗需分别实测。

| 目的 | 入口 |
| --- | --- |
| 生成可安装包 | 第 1 节选择构建模式，第 2 节核对输入，第 3 节检查 A/B 和恢复条件 |
| 查启动和模块问题 | 第 4 节检查日志权限，第 5 节核验源码和生效配置 |
| 查息屏、联网或显示异常 | 第 6 节按设备功能排查，另见 [Kiwi 休眠诊断](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md)和[脚本用法](vendor/xiaomi/vermeer/scripts/README.zh-CN.md) |

## 1. 从官方全量 OTA 构建

在 Linux 或 WSL 的 Linux 文件系统中操作，路径避免空格。ZIP 可以位于 Windows 挂载盘。源码、临时目录和 `OUT_DIR` 需要支持符号链接、可执行位、文件属主和 SELinux 扩展属性。普通构建和离线校验不会连接手机。

- 安装 GNU Make、Git、主机 C 编译器、`bc`、`bison`、`flex`、OpenSSL 与 ELF 开发库、`pahole`、`dtc`、`libfdt.so.1`、`lz4` 和 `kmod`。内核通用依赖见 [Linux 构建要求](Documentation/process/changes.rst)。
- 官方全量 OTA 需要 Python 3.11 或更新版本。线刷 ZIP 需要带 `compression.zstd` 的 Python 3.14 或更新版本。打包与验证依赖 [EROFS 工具](tools/erofs/README.md)。
- [工具链配置](vendor/xiaomi/vermeer/build/toolchain.mk) 通过 `build.config.constants` 读取 [ACK 版本定义](bazel/constants.scl)。优先使用 `$HOME/toolchains/clang-r596125/bin`。可指定 `TOOLCHAIN_ROOT`。若找不到受支持的 Clang，构建会尝试从 AOSP 下载。缺少 EROFS 工具时可能调用 `apt-get`。

在仓库根目录执行。设备入口是 [build.mk](build.mk)。示例使用默认构建号 `v2`。自定义构建号时把 `KBUILD_BUILD_VERSION` 放进同一组参数，并为每个 ROM、版本和模式分配独立目录。

```bash
ROM=/mnt/d/Download/vermeer-ota_full-OS4.0.2.0.XNKCNXM-user-17.0-089177a947.zip
OUT=out/os402-debug
args=(ROM_ZIP="$ROM" OUT_DIR="$OUT")
make -f build.mk check-vermeer
make -f build.mk -j"$(nproc)" "${args[@]}"
make -f build.mk "${args[@]}" verify-boot verify-modules
make -f build.mk -j"$(nproc)" "${args[@]}" check-board-off
(cd "$OUT" && sha256sum boot.img vendor_boot.img init_boot.img)
```

[build.mk](build.mk) 是设备入口。根 `Makefile` 保持 ACK 的 Kbuild 行为。`./build.sh "${args[@]}"` 可替代完整构建命令，默认把日志写入 `build.log`，可设置 `BUILD_LOG` 和 `JOBS`。

普通版和调试版默认使用 Clang ThinLTO（`LTO=thin`）。需要关闭时使用 `./build.sh --release LTO=none OUT_DIR=out/release-none ROM_ZIP="$ROM"`，校验时沿用这些参数。两种模式使用独立输出目录，分别重建内核、模块和三份启动镜像。ThinLTO 会让模块符号版本工具从 `gendwarfksyms` 切换为 `genksyms`，不要混用两轮的模块或覆盖层。

在终端执行 `./build.sh` 或 `./build.sh ROM_ZIP="$ROM"`，回车或输入 `1` 默认选择调试版（`out/debug`），输入 `2` 选择普通版（`out/release`），这两项各生成无模块和带 SukiSU 的两个 AK3 包。输入 `3` 或 `4` 分别只构建带 SukiSU 的调试版和普通版，输入 `q` 取消。调试版开启 `VERMEER_DEBUG`、`VERMEER_KASAN=1`，拆分模式还开启 `VERMEER_BOOT_LOG`；普通版将三项设为 0。显式指定的 `OUT_DIR` 和调试开关优先。直接调用 `make -f build.mk` 时默认也为调试版：`VERMEER_DEBUG=1`、拆分模式 `VERMEER_BOOT_LOG=1`、`VERMEER_KASAN=1`；独立布局（`ROM_DIR= VENDOR_BOOT_BASE=`）默认 `VERMEER_BOOT_LOG=0`。

可把 `--release` 或 `--debug` 放在第一个参数直接选版，例如 `./build.sh --debug config ROM_ZIP="$ROM"`。非交互运行、已指定调试开关或仅执行帮助、检查和校验时跳过菜单，未选版时沿用 `build.mk` 默认值。校验时使用相同版本和输入，例如 `./build.sh --debug verify-boot verify-modules ROM_ZIP="$ROM"`。

| 目标 | 生成或检查的内容 |
| --- | --- |
| `extract-rom` | 只提取并校验 ZIP 输入。完整构建会自动执行 |
| `config` | 合并 GKI 和板级配置，运行 `olddefconfig` 并验证请求值 |
| `kernel`、`vendor-modules` | 编译内核和符号表，再按依赖编译外部模块 |
| `overlay`、`image` | 制作 EROFS 或生成最终内核载荷。单独执行 `image` 不会生成三份启动镜像 |
| `images`、`all` | 生成镜像。默认 `all` 还输出 SHA-256，拆分模式同时生成 AnyKernel3 ZIP。`BUILD_MODULES=1` 同时编译、安装树内模块到输出目录 |
| `anykernel` | 从本轮拆分镜像生成当前槽三分区刷机包。仅需裸镜像可用 `images` |
| `check-vermeer` | 主机单元测试、WALT 算术边界、配置清单、规则入口、Git 基线及选定 ACK 文件。源码归档会跳过 Git 检查 |
| `check-board-off` | 复制已有 `.config` 到临时目录，关闭 Vermeer，编译抽样公共对象并检查板级符号引用 |
| `verify-boot`、`verify-modules` | 从已完成的构建回读校验镜像和 EROFS 模块。校验时沿用构建参数，避免与构建并行运行 |

### AnyKernel3 双包与 SukiSU

```bash
./build.sh --release ROM_ZIP="$ROM"
./build.sh --debug ROM_ZIP="$ROM"
./build.sh --release --no-ksu ROM_ZIP="$ROM"
./build.sh --debug --sukisu ROM_ZIP="$ROM"
```

拆分构建默认只编译一次内核，在同一输出目录生成 `AnyKernel3-vermeer-<模式>.zip` 和 `AnyKernel3-vermeer-<模式>-sukisu.zip`，模式为 `release` 或 `debug`。两包共用 `boot.img` 和 `vendor_boot.img`，分别对应 `init_boot.img` 和 `init_boot-sukisu.img`。`verify-boot` 默认校验两份。无模块包保留设备已有的同 KMI 模块，移除不同或未知 KMI 的旧模块。

`--sukisu`（兼容 `--ksu`）只生成带模块的包，默认目录为 `out/release-sukisu` 或 `out/debug-sukisu`。`--no-ksu` 只生成无模块包。`OUT_DIR` 可覆盖输出目录。双包和带模块的构建需要 `ksu/ksuinit` 与 `ksu/kernelsu.ko`，也可指定 `KSU_INIT` 与 `KSU_MODULE`。缺少文件时可用 `--no-ksu`。直接调用 `make -f build.mk` 时，`VERMEER_DEBUG_SU=both`、`1`、`0` 分别对应双包、仅带模块、仅无模块。

构建保留模块文件、架构、版本系列和载荷校验。SukiSU 预编译模块的导入符号与 CRC 审计默认跳过，打包成功不能证明模块可以加载，必须在目标内核上验证。校验时沿用原有开关，例如 `./build.sh --release --sukisu verify-boot verify-modules ROM_ZIP="$ROM"`。

构建 ZIP 需要 `aarch64-linux-gnu-gcc` 和静态 libc，可通过 `AK3_CC` 选择交叉编译器。ZIP 以 XZ 最高预设（`-9e`）分别压缩 `Image`、`overlay.lz4` 和 `vermeer.dtb`，直接存放三份 XZ 文件，并携带两份 fstab 和修补工具，不携带完整分区镜像。`images` 目标仍可单独生成裸镜像。

在支持 AnyKernel3 的 arm64 Recovery 中选择一个 ZIP 即可安装。安装器检查 `vermeer`、当前槽、三个分区的实际名称、容量和载荷 SHA-256，先临时备份，使用当前槽镜像完成全部修补，再依次写入 `vendor_boot`、`init_boot`、`boot` 并回读比对。只处理当前槽，不切槽，不支持 OTA postinstall。独立模式没有配套的 `vendor_boot.img`，因此不生成 ZIP。

**手动核对目标槽的 ROM 和固件版本，提前另存可恢复的三份原始镜像。** 安装器无法确认 ROM 版本。`boot` 保留 v4 头并更换内核。`vendor_boot` 保留原厂片段和 bootconfig，更新各选板树中的 Vermeer 属性和末尾覆盖层。`init_boot` 保留现有 init 和其他文件，更新首阶段 fstab 并清空旧模块列表。签名失效，第三方补丁兼容性未验证。Skyward Recovery 中安装器保留原有挂载，支持 96 MiB 的 OTA boot 镜像对应 192 MiB 物理分区，按实际分区大小备份和回读。设置 `VERMEER_DRY_RUN=1` 执行安装器可仅修补并输出哈希。Recovery 逐个解压三份载荷，按 `payloads.sha256` 校验原始内容后再修补，覆盖层仍为原始 legacy LZ4。XZ 解码字典最大 64 MiB。安装器读取旧 `kernelsu.ko` 的 ELF `.modinfo` 段中的 `vermagic`。KMI 与目标一致时保留现有 init、模块和配置，忽略内核补丁号。不同或无法识别的 KMI 均先核对 `init.real` 与构建 ROM 中 init 的 SHA-256，校验通过后恢复原厂 init 并移除旧模块及其配置。SukiSU 包随后安装随包的模块与 init，校验失败时写入前终止。临时备份与新镜像约占 400 至 592 MiB，另需载荷解包空间和修补程序内存。写入或回读失败会尝试恢复已写分区，断电或恢复失败仍可能导致无法启动。临时备份随安装目录清理。ZIP 未签名，校验和只用于检测损坏。

## 2. 输入格式与输出目录

**官方全量 OTA** 包含 `payload.bin` 和设备元数据。提取器支持 4096 字节块的 v2 全量载荷及原始、BZ2、XZ 替换操作，校验每个操作和目标分区的 SHA-256。临时解出 `system` 以保存 `system-init.rc`，保留原厂 APEX 激活顺序。增量包不适用。

**线刷 ZIP** 需要 `images/init_boot.img`、`images/vendor_boot.img` 和根目录 `super.img.zst`。解压后的 super 必须是非稀疏单设备 LP。脚本流式提取 `vendor_a` 或 `vendor` 的线性区段，要求原始 EROFS。分卷与 Android sparse super 暂不支持。

两种输入都使用 `ROM_ZIP`。缓存目录 `OUT_DIR/rom-inputs/` 保存 `init_boot.img`、`vendor_boot.img`、`vendor.img` 和 `manifest.json`。重复构建核对 ZIP 成员大小、CRC 和缓存文件 SHA-256。输入不一致时改用新输出目录。校验只能发现损坏或混用，ROM 来源需另行确认。

OS4.0.2.0.XNKCNXM 全量 OTA 首次构建或复用旧缓存时会临时解出 `odm.img`（额外约 2.1 GiB），缓存原厂 `libarcsoft_qnnhtp.so`、`mivivendorstreamconfig.json`、`com.xiaomi.plugin.offlinepostproc.so` 和 `com.qti.chiusecaseselector.so`，用于[后置拍照和 4K HDR10+ 录像](vendor/xiaomi/vermeer/README.zh-CN.md)。手动构建时将同版 `odm.img` 或从该镜像提取的四个原始文件放到 `vendor.img` 同目录。缺少输入时构建会提示并跳过对应修复。若出现 `OS4 4K HDR10+ chiusecaseselector fix omitted`，需补齐原厂选择器并重新构建，才能验证 4K HDR10+。

**已提取的镜像** 可用 `ROM_DIR=/path/to/images`，默认是仓库下的 `rom-images/`。使用同一 ROM 的原始 `vendor_boot.img`、`init_boot.img`，建议同时提供 `vendor.img`。配套提供两份启动镜像就会启用原厂首阶段挂载布局和 A/B 校验。复用全量 OTA 缓存时保留与 `vendor.img` 同目录的 `system-init.rc`，用于沿用该版本的系统 init 和 APEX 激活顺序。缺少此文件时使用随仓库提供的系统启动脚本。`ROM_ZIP` 与 `ROM_DIR`、`VENDOR_IMAGE`、`VENDOR_BOOT_BASE`、`INIT_BOOT_BASE` 互斥。

```bash
make -f build.mk ROM_DIR=/path/to/images OUT_DIR=out/manual
make -f build.mk ROM_DIR=/path/to/images OUT_DIR=out/manual verify-boot verify-modules
```

**独立模式** 通过二次链接把 DTB 和 EROFS 嵌入内核。它生成 `boot.img` 和 `init_boot.img`，沿用外部 vendor_boot。该路径使用独立的启动布局，官方全量 OTA 的 A/B 校验结论仅适用于配套拆分模式。

```bash
make -f build.mk ROM_DIR= VENDOR_BOOT_BASE= OUT_DIR=out/standalone
make -f build.mk ROM_DIR= VENDOR_BOOT_BASE= OUT_DIR=out/standalone verify-boot verify-modules
```

## 3. 官方 OTA 的三份启动镜像与 A/B

| 镜像 | 默认文件大小 | 载荷与处理方式 |
| --- | --- | --- |
| `boot.img` | 96 MiB | Android v4 头、ARM64 Image 和末尾补零。自定义 `BOOT_IMAGE_SIZE` 时校验也须传入同值 |
| `vendor_boot.img` | 96 MiB | 保留原选板树、ramdisk、表项和 bootconfig。通过 `xiaomi,vermeer-kernel-dtb` 携带新 DTB，新增 LZ4 platform ramdisk 承载 EROFS |
| `init_boot.img` | 8 MiB | 沿用 ROM 的 init 和 snapuserd，生成两份一致的首阶段 fstab，清空不适合 6.18 的原厂早期模块列表 |

**使用同一次构建的三份未签名镜像，并确保它们与同一槽的系统及固件匹配。** 仅替换拆分版 `boot.img` 会缺少新 DTB 和覆盖层。构建不会复制系统或固件到另一槽。A/B 共享 `/data`，测试前备份并校验匹配的原版启动镜像。不要假定备用槽有可启动系统。

- ABL 提供当前槽位、initrd 地址和启动参数，Android 通过 `slotselect` 选择分区。官方拆分版保留 Boot Control 和 MiMD 的服务入口。蓝牙由只读覆盖层中的 `/vendor/vm-system/vermeer-btlinux` 提供。`verify-boot` 检查固定槽位参数、两阶段 fstab 和服务布局。
- 从原厂 vendor_boot 的 `first_stage_ramdisk/fstab.qcom` 生成挂载表，保留逻辑分区的 AVB 标志。打包时去掉板级树中会覆盖 ramdisk 的 DT fstab，官方模式不强制 `androidboot.fstab_suffix`。`persist` 与 `qmcs` 留到第二阶段挂载。
- `verify-boot` 回读两份首阶段 fstab 并与原厂挂载策略逐字节比对。首阶段移除 `/metadata`、`/data` 和 `qmcs` 的 `formattable`。第二阶段沿用匹配的 F2FS 加密、密钥目录和 `inlinecrypt` 策略。构建拒绝 `ALLOW_USERDATA_FORMAT=1`，不允许普通挂载失败触发格式化。
- 配套的 OS4.0.2.0 DDK 覆盖层提供两份第二阶段挂载表，均使用同一条 F2FS 用户卷记录，保留 `discard,gc_merge,atgc`。普通表不含用户卷格式化权限。`verify-boot` 检查备用表仅在这条记录上增加 `formattable`。
- Android 首次挂载 vendor 时，只有已正确挂载可写的 F2FS metadata 分区、`/metadata/vold/metadata_encryption` 为空或确实不存在，且 userdata 的前 1 MiB、2 MiB 处的 4 KiB 和末尾 4 KiB 均读回为零，才能使用备用表。扫描结束后再次检查密钥目录，由 Android 创建密钥和卷。共读 1056 KiB，不扫描其余数据区。已有密钥时跳过扫描。
- 密钥目录中有任何条目、检查范围内含非零字节、读取失败或 metadata 挂载异常时均保留普通表。局部检查无法排除其他区域的残留数据。Recovery 也不触发此逻辑。排查时检查启动日志中 `VERMEER FSTAB: checking userdata wipe signature`、`userdata wipe signature and no keys` 和后续 vold 结果。
- 用 `/proc/mounts` 核对 `/data` 的实际选项。若请求 `discard` 后仍显示 `nodiscard`，检查映射设备的 `/sys/class/block/<设备>/queue/discard_max_bytes` 和内核日志。请求 `atgc` 后还需达到 F2FS 的文件系统累计时间阈值（默认 7 天）。检查压缩时查看 `/sys/fs/f2fs/<设备>/features`，设备名取自本次挂载。若未列出 `compression`，仅开启内核压缩支持或添加压缩挂载参数无法启用卷压缩。
- 如需让 Android 在新建 F2FS 用户卷时请求压缩特性，构建和 `verify-boot` 都传 `USERDATA_FSCOMPRESS=1`（默认 `0`，要求拆分 DDK 和同版 `vendor.img`）。第二阶段两份表中 `/data` 的第五列都会加上 `fscompress`，不改首阶段或自动格式化权限。安装 ZIP 不会转换旧卷。
- `getprop vold.has_compress` 用于检查 Android 是否识别创建请求。只有 `/sys/fs/f2fs/<设备>/features` 中的 `compression` 能确认当前挂载卷具备该特性。Recovery 可能使用自己的挂载表和建卷参数，清除数据前要确认实际工具会请求 `-O compression`。建卷后还需单独为目标文件或目录设置压缩策略。
- [F2FS 压缩离线演练](vendor/xiaomi/vermeer/scripts/README.zh-CN.md#f2fs-压缩离线演练)仅在主机上生成并核对镜像副本。现有文件不会自动压缩。原厂 `fsck.f2fs -O compression` 返回成功也不能证明卷特性已改变。不要对已挂载的 `/data` 运行修复、写回副本或直接修改超级块。
- Skyward Recovery 通过 `enable_touch_raw` 写入 `0` 选择 Goodix 已使用的直接坐标上报模式，驱动拒绝开启原始帧。`msm_drm.dsi_display0` 只读参数保留引导程序传入的面板名。`verify-boot` 检查 N11 面板在 `/soc/qcom,mdss_mdp@ae00000/` 下的原厂路径和背光上限。
- [首屏](drivers/platform/xiaomi/vermeer/bootscreen.c) 显示内核版本和最近 44 条日志摘要。蓝、绿、黄、红分别表示信息、就绪、警告和错误。启动画面在用户空间接管显示、挂起或满 30 秒后停止更新。关机日志需要 init 关机标记和可用的显示设备，最多刷新 15 秒。
- 首屏黑屏时，对照调试版日志中的 `K70DISP: N11`，检查复位、点亮命令和首次亮度更新。分别观察冷启动、热重启和进入 Recovery 的首帧及画面交接。
- [storage.c](drivers/platform/xiaomi/vermeer/storage.c) 在验证 vendor fstab 前保护 `userdata`，Android 通过校验并解除 `userdata` 写保护后，允许向 `misc` 起点写入单段 4 KiB 的 `boot-recovery` 消息。普通进入 Recovery 可不带参数。系统恢复出厂设置可在 `recovery\n` 后指定 `--wipe_data`、`--format_data` 或 `--prompt_and_wipe_data` 之一，可附带原因、语言、关机和保留 memtag 模式选项。仍拒绝混合清除命令、更新参数及非零 A/B 尾部。若初始 ramdisk 同时包含可执行的 `/system/bin/recovery` 和常规文件 `/system/etc/recovery.fstab`（路径不经过符号链接），允许 Recovery 从 `misc` 分区起点写入最多 4 KiB，以便 Skyward 同步启动控制消息（BCB）。整盘路径仍受保护。实机仍需检查 Boot Control 成功标记、恢复流程和加密数据读写。

### Recovery

未通过 Skyward 配置核验的 Recovery 保持 userdata 写保护，挂载 vendor 不会解除保护。通过核验的 Skyward 可对 userdata 分区执行 `BLKDISCARD` 和普通写入，用于「不保留」时擦除并清零分区头。该授权按本次启动的 Recovery 环境生效，仍需具备设备写权限，不适用于整盘路径或显式只读设备。板级保护标记仍在，`blockdev --getro` 可返回 1。Android 在 vendor fstab 校验通过后按原流程解除板级保护。

### Skyward 0.7.0 · Vermeer

使用 OS4.0.2.0.XNKCNXM 的原厂 recovery 构建。内核同时核对 `/skyward/device.toml`、`/skyward/vermeer.rc`、`/system/etc/recovery.fstab`，确认 recovery 带有配套脚本并链接 init 规则后，才启用该配置。检查内核日志中的 `Skyward 0.7 profile verified`。0.7 自行发现并启动安全服务及 Boot HAL，独立的 init 规则只处理板级初始化、WLAN 和 pd-mapper。不要同时加载旧版服务清单。

在系统可正常解锁且没有 OTA 合并的测试机上，检查触摸、锁屏凭据解密和用户文件可读性，再测试 WLAN 扫描、连接、DHCP 和重连。不要在失败后格式化或移除写保护。

vendor_boot 仅携带板级覆盖层。请使用自带 `/skyward/vermeer-skyward.sh` 的新版 Skyward 0.7 镜像。依赖 vendor_boot 注入服务的旧镜像不再支持。

## 4. 调试权限和开机日志

构建目标不会自动启用 Root。以下设备命令需要已授权的 ADB 连接。Linux 默认使用 `adb`，WSL 使用 Windows 工具时传 `ADB=adb.exe`，多设备可用 `ADB='adb -s SERIAL'`。

```bash
make -f build.mk debug-status ADB=adb.exe
make -f build.mk debug-report ADB=adb.exe
```

`debug-status` 显示系统类型、`ro.debuggable`、ADB UID 和 `su` 位置。`debug-report` 读取内核版本、槽位、完成标记、可见挂载点和部分固件/GPU 消息。权限受限或没有诊断节点时，挂载信息来自 `/proc/mounts`。

排查 qcrosvm 时，分别核对管理服务 `qvirtmgr`、当前权限下的进程可见性 `qcrosvm` 和本次启动的 `guest_boot`。调试版在权限允许时读取一次 `/sys/kernel/load_guestvm_cpusys_vm/boot_status`。没有节点或无权读取时显示 `unavailable`，不会主动提权。管理服务运行不代表来宾已启动，`start_accepted` 仅表示启动请求已获接受。若显示 `auth_validation_failed`，说明 RM 在镜像认证时返回校验错误 8。用 `rpc`、`rm_error` 核对启动失败，用 `cleanup_rpc`、`cleanup_error` 单独核对清理结果。交接前的 `readback=match` 不能证明认证通过。

若 `qcrosvm` 在 `set fw name ioctl` 后出现 `SIGABRT`，优先核对同一次开机的 `done=1`、`writer_timeout=0`、`stage` 和 `rc`。OS4 在记录错误后可能重新读取 errno，崩溃消息中的 `No such device` 不能单独证明设备节点缺失。旧版 RM 在 `stage=auth` 失败时，先看 `shm_bridge_rc` 和 `mem_prot_rc` 两项认证前快照，再结合 `auth_log`、`hyp_log` 和 `rm_log` 排查，详见[板级说明](vendor/xiaomi/vermeer/README.zh-CN.md#os4020xnkcnxm-小米服务)。

### 原生 su 与 adb root

[调试脚本](vendor/xiaomi/vermeer/scripts/android_debug.py) 检查 Vermeer 设备、序列号、`userdebug` 或 `eng` 系统及 `ro.debuggable=1`，不依赖 KernelSU。`su` 需要系统自带 `/system/xbin/su` 或 `/system/bin/su`。`adb-root` 和 `adb-unroot` 请求 Android 重启 adbd，重连同一序列号并核对 UID。连接会短暂中断。

```bash
make -f build.mk su ADB=adb.exe
make -f build.mk adb-root ADB=adb.exe
make -f build.mk adb-unroot ADB=adb.exe
```

官方 `user` 系统的 `ro.debuggable=0`，普通镜像和诊断镜像都不会为它安装 `su` 或改变 adbd 的授权策略。可对照 [AOSP 的调试包清单](https://android.googlesource.com/platform/build/+/refs/heads/main/target/product/base_system.mk) 与 [adbd 权限说明](https://android.googlesource.com/platform/packages/modules/adb/+/refs/heads/main/docs/dev/root.md)。SukiSU 作为单独的 LKM 版本打包，与诊断开关独立。只需原生调试包时用 `./build.sh --debug --no-ksu`。

### 启动阶段诊断

`VERMEER_DEBUG`、`VERMEER_BOOT_LOG`（拆分版）和 `VERMEER_KASAN` 默认均为 `1`，直接构建即诊断版；需要普通版时显式设为 `0`（`./build.sh --release` 会全部设为 0）。诊断版与普通版分目录保存，避免错配。通过上面的 `ROM` 变量构建诊断版。

```bash
args=(ROM_ZIP="$ROM" OUT_DIR=out/os402-debug VERMEER_DEBUG=1 VERMEER_BOOT_LOG=1)
make -f build.mk -j"$(nproc)" "${args[@]}"
make -f build.mk "${args[@]}" verify-boot verify-modules
```

- `VERMEER_DEBUG=1` 提供 `/sys/kernel/vermeer_debug/`。`mounts` 记录预设挂载点的尝试次数、失败次数、最后返回码和时间，重启即丢失。`firmware` 显示就绪标志。`capture` 默认开启，有 `CAP_SYS_ADMIN` 和系统授权时可暂停或继续统计。
- `VERMEER_BOOT_LOG=1` 仅适用于拆分版。PID 1 成功读写挂载 F2FS `/metadata` 后，尝试以 `0600` 创建 `/metadata/vermeer-boot-<序号>.log`，按编号轮转，通常保留最近八份。筛选记录最长约 60 秒、最多 1 MiB。前 60 秒对 PID 1 的 `/dev/kmsg` 默认限流有诊断例外，显式禁用仍生效。
- 画面停在绿色 `firmware_mnt ready` 表示固件挂载已完成。首屏只显示部分事件，约 30 秒停止刷新。在已授权的 Recovery 中先保存编号最大的启动日志，核对挂载时间与照片是否吻合。文件可能早于画面截断。若有后续日志，依次检查 [模块加载](vendor/xiaomi/vermeer/README.zh-CN.md#os4-启动时序)、`late-fs`、`/data` 挂载和 `apexd`。不要据此格式化数据。
- 默认调试版同时使用 `VERMEER_KASAN=1`（`GKI_DDK_COMPAT=1` 时把内置命令行从 `kasan=off` 改为 `kasan=on kasan.mode=sync`），并在 [board.config](arch/arm64/configs/vermeer/board.config) 显式开启 `CONFIG_DEBUG_INFO`、`CONFIG_DEBUG_INFO_DWARF5`、`CONFIG_KALLSYMS`、`CONFIG_KALLSYMS_ALL`、`CONFIG_MAGIC_SYSRQ`、`CONFIG_PSTORE`、`CONFIG_PSTORE_RAM`、`CONFIG_PSTORE_CONSOLE`、`CONFIG_PSTORE_PMSG`、`CONFIG_DEBUG_KERNEL`、`CONFIG_FRAME_POINTER` 和 `CONFIG_STACKTRACE`。普通版关闭 `VERMEER_KASAN` 和两项诊断，但保留静态调试信息配置。
- `CONFIG_CMDLINE` 在 arm64 上先于 ABL 传入的 chosen `bootargs` 拼接，而原厂 ABL 参数尾部带 `kasan=off`，会自动覆盖内置的 `kasan=on kasan.mode=sync`。[boot.c](drivers/platform/xiaomi/vermeer/boot.c) 的 `vermeer_filter_bootargs()` 在合并 ABL 参数时过滤全部 `kasan=` / `kasan.*` 令牌，使 KASAN 开关只由内置命令行决定（默认 debug 为 `kasan=on kasan.mode=sync`，普通版为 `kasan=off`）。
- 板级 DT 为日志动态预留 4 MiB。启动后检查 `dmesg` 的 `Registered ramoops`、`ramoops: using` 和 `Vermeer: metadata boot log opened`。出现故障后，优先保存 `/sys/fs/pstore/` 中的 `dmesg-ramoops-*`、`console-ramoops-*` 和 `pmsg-ramoops-*`。首次启动可能没有旧记录。冷复位、固件清内存、动态地址变化或启动后用户空间清理均可能造成缺失。
- `CONFIG_XIAOMI_VERMEER_ALT_PSTORE=y` 在 panic 时先把日志尾部写入独立的 256 KiB 区域。普通任务在设备休眠流程之外仍尝试直接写文件。硬中断、原子上下文或设备休眠期间跳过文件写入。panic 尾部直接追加到本次启动的 `/metadata/vermeer-boot-<编号>.log`。未写入磁盘的保留记录在下次启动打开新日志时校验长度和 CRC，成功后追加到新文件开头，并打印 `Vermeer alt_pstore: recovered previous panic`。两种写入均使用 init 打开日志时的凭据，文件权限为 0600。
- 无 panic 的复位可在下次启动后读取 `/sys/module/alt_pstore/parameters/previous_pm_phase`（0 表示没有有效记录），也可从 `dmesg` 查找 `Vermeer: previous PM phase=`。1 表示启动，2 表示开始准备休眠，3 表示 CNSS 尝试进入 M3，4 表示 noirq 复查通过，5 表示开始向 LPASS 交接时钟，6 表示开始回收时钟，7 表示 RC0 链路检查通过并解除访问限制，8 表示 CNSS 尝试恢复总线，9 表示 WLAN 驱动恢复成功，10 表示收到休眠结束通知（包括中止）。部分阶段按条件跳过。阶段号仅表示最后一次写入的位置。
- 当前板级命令行使用 `console=ttynull earlycon loglevel=3`，保留 GENI 驱动与早期控制台。常规日志请读取内核环形缓冲。控制台输出受日志等级和休眠状态限制，阶段记录直接写入预留内存。
- 停在 Redmi 标志时，滚动日志尚未显示，无法仅凭画面确定内核是否已启动。对比同一 ROM、源码和调试选项下的 `LTO=thin` 与 `LTO=none`，优先保留可读取的 `/sys/fs/pstore/console-ramoops-*` 和 `dmesg-ramoops-*`。
- 首屏重启时先核对三份镜像来源、启动间隔和可见的 pstore 记录，再检查日志中的 init、fstab、AVB、F2FS 和固件错误。只有在具备读取权限时才收集受限日志，分享前脱敏。失败早于 `/metadata` 挂载或突然掉电时，文件可能缺失或不完整。

## 5. 配置与板级代码如何组织

### Droidspaces 6.18

默认 Vermeer 配置包含 Droidspaces 在 GKI 6.18 上所需的 IPC、PID 命名空间、IPv6 NAT、macvlan、用户命名空间、iptables 集合和 tmpfs ACL 选项，见 `arch/arm64/configs/vermeer/droidspace.config`。`CONFIG_CFS_BANDWIDTH` 与 `CONFIG_CGROUP_PIDS` 已由 GKI 基线提供，因此保留 CPU 和进程限制能力。`include/linux/sched.h` 将 SysV IPC 任务字段放入 Android kABI 预留区，避免启用 `CONFIG_SYSVIPC` 与 `CONFIG_POSIX_MQUEUE` 后改变厂商模块布局。

此支持只覆盖内核能力和 ABI 兼容性。完整镜像仍需按本指南使用同一 ROM 构建并运行 `verify-boot`、`verify-modules`。刷入后在 Droidspaces 的「设置 → 要求 → 检查要求」确认运行时探测结果。未进行实机刷写或容器启动回归，不能据此证明网络隔离、挂载和发行版用户空间均已工作。

### 固定 LTS 比对点

[跟踪分支](https://android.googlesource.com/kernel/common/+/refs/heads/android17-6.18-lts) 会继续移动。当前快照的 Makefile 仍报告 6.18.70，已包含部分面向 6.18.71 的修复。日常检查无需联网。

[基线检查](vendor/xiaomi/vermeer/scripts/check_tree.py) 接受 `9a2b741e3933` 原始提交或本仓库的压缩快照提交。两者必须匹配同一个固定源码树，所选提交必须是当前分支的祖先。浅克隆缺少基线时先补全当前分支历史。发布分支可直接使用以下命令查看差异，包含本地修改。

```bash
make -f build.mk check-vermeer
ACK=ec47b3fc43412c3b70cda649d2e5b2d3fde1439b
git diff --stat "$ACK" --
git diff --name-status --diff-filter=M "$ACK" --
git ls-files --others --exclude-standard
```

核对驱动时，先用 `git diff 5286e61c8c8e "$ACK" -- drivers` 查看 ACK 自身更新，再用 `git diff "$ACK" --diff-filter=M -- drivers` 检查已有驱动，用 `--diff-filter=A` 单列新增文件。RC0 的复位、重训和挂起恢复策略见 [pcie-rc0.c](drivers/platform/xiaomi/vermeer/pcie-rc0.c)，显示和安全堆的注册及页面回收见 [dma-heap.c](drivers/platform/xiaomi/vermeer/dma-heap.c)。核对 PCIe 配置时同时检查生效配置、设备匹配和域号。

在[板级菜单](drivers/platform/xiaomi/vermeer/Kconfig)维护 ADC5 Gen3、触觉反馈、闪光灯、相机 LDO、BCM 睡眠投票、SMP2P 休眠通知和 TME HWKM。配置值仍由原片段指定。选项未生效时先核对板级开关和各子系统依赖。早期帧缓冲控制台另需 VT 和 FONT_8x16，默认关闭。相机和网络排障先区分树内驱动与 DDK，见[板级回归检查](vendor/xiaomi/vermeer/README.zh-CN.md#驱动回调与回归检查)。

安全显示和 USB 会话策略依赖内建的 ARM SMMU、QCOM SMMU、SCM、MSM KMS 和 DWC3 QCOM。切换为模块前需补齐板级连接并验证安全页表、显示解绑和 USB 唤醒。默认 DDK 配置关闭内核树内的 IPA 与 RMNET，单独验证见[可选 IPA 编译检查](vendor/xiaomi/vermeer/scripts/README.zh-CN.md#可选-ipa-编译检查)。安全显示、USB 与网络的复测条件见下方板级指南。

排查 GPU 提交时，先在 tracefs 的 `available_events` 中确认 `drm_msm_gpu:msm_gpu_submit` 和 `drm_msm_gpu:msm_gpu_submit_retired`。按 ring 与提交 ID 关联，并检查 ioctl 返回值。提交事件本身不能证明执行完成。安全相机预览失败时，先检查各平面是否同属相机安全域、地址区间是否完整落在 32 位范围内以及安全 VM 是否就绪。

触控、相机与视频时钟、RPMh 和 FastRPC 的入口与复测步骤见[驱动回调与回归检查](vendor/xiaomi/vermeer/README.zh-CN.md#驱动回调与回归检查)。对比不同版本时分开查看 `--diff-filter=M` 与 `--diff-filter=A` 的行数。头文件拆分和板级迁移会同时改变两组统计。用同一模式的最终 `Module.symvers` 核对导出符号及 CRC。

排查 DSP 时保留原生 watchdog、fatal、固件认证与启动超时记录。调试版 `Vermeer recovery callback` 给出回调时的崩溃计数和状态，离线路径也可能触发。GPU 早期启动可对照 `msm_bind`、`gpu_hw` 与 PIL 事件，PIL 结果无法单独说明 MDT 文件解析或 GPU 初始化成功。

完整差异包含已暂存和未暂存的跟踪文件。最后一条单列未跟踪文件。优先检查已有 ACK 文件的行为变化，再核对新增驱动和配置。启动日志通过 `scm_smc_done` 收集早期 ICE 和 PIL 状态，注册前的调用不在摘要中。调试版的 `vermeer_uevent_tp` 在广播前同步采集挂起期事件，`K70UEV` 最多打印 32 条，遇到非挂起期事件后清零。普通版不注册该回调。挂载回调仍需允许睡眠，唤醒源跟踪仍需实例 ID，不能只按名称归因。

[config.mk](vendor/xiaomi/vermeer/build/config.mk) 从原版 [gki_defconfig](arch/arm64/configs/gki_defconfig) 开始，只合并下表列出的 [十个片段](arch/arm64/configs/vermeer/)。[config.py](vendor/xiaomi/vermeer/scripts/config.py) 拒绝片段间的重复设置，并检查 `olddefconfig` 是否兑现请求。排查时比较 `OUT_DIR/vermeer.requested` 与 `OUT_DIR/.config`。调试、启动布局和 DDK 参数由构建模式决定。

| 片段 | 负责的配置 |
| --- | --- |
| `board.config` | 平台总开关、LTO、命令行、GENI 串口、故障处理和版本基础值 |
| `soc.config` | SM8550 时钟、SMMU、互连、远端处理器和 GLINK |
| `power.config` | PMIC、电池、充电、热控、Mi Thermal、RPMh、WALT |
| `storage.config` | UFS、Boot Control 所需的 SCSI 通用字符设备、HWKM、TZMem 共享内存桥、SMCInvoke、MiMD 所用的内存 cgroup v1、zram 和承载 EROFS 的 64 MiB RAM 盘 |
| `connectivity.config` | PCIe、WCN7850、MHI、QRTR、蓝牙和 NFC |
| `usb.config` | USB PHY、UCSI、RNDIS 和 USB 网卡 |
| `input.config` | Goodix 触控和指纹、按键、红外发射和触觉反馈 |
| `audio.config` | LPASS、SoundWire、WCD938x、AW88261 和声卡 |
| `media.config` | DRM、N11 面板、GPU、DMA-BUF、CAMSS 和相机传感器 |
| `droidspace.config` | 容器命名空间、IPC、虚拟网络及 netfilter 扩展 |

内建 MSM 驱动通过 `board.config` 中的 `msm.dpu_use_virtual_planes=1` 启用虚拟平面。1080 × 2400 合成目标放大到 1440 × 3200 时需要两个 VIG 管线分担缩放。排障时对照 `vermeer.requested`、生效配置和 `/proc/cmdline`，确认没有后续同名参数覆盖。模块化 MSM 需另行核对加载参数。色彩恢复、显示时钟和 PCIe 参考时钟见[板级检查](vendor/xiaomi/vermeer/README.zh-CN.md#显示颜色与启动时钟)。

早期 Adreno 固件通过 `board.config` 的 `firmware_class.path=/odm/firmware,/vendor/firmware` 交给 ACK 自带的参数回调。依次查找签名 ZAP、SQE 和 GMU 所需文件。若加载失败，核对生效命令行、`/sys/module/firmware_class/parameters/path` 和挂载时序。后续同名启动参数或用户态写入可能覆盖搜索路径。

设备专用选项集中在 [平台 Kconfig](drivers/platform/xiaomi/vermeer/Kconfig)。电池和 NFC 各有独立开关。C 版 ashmem 与 WALT 受板级配置约束。默认 `GKI_DDK_COMPAT=1` 使用 `6.18.70-android17-6-4k-vermeer-<构建号>`，编译开启硬件标签 KASAN 和 KCFI 整数归一化；运行时 KASAN 由构建模式决定，默认调试版内置命令行附加 `kasan=on kasan.mode=sync`，普通版附加 `kasan=off`，ABL 传入的 `kasan=*` 参数会被 `boot.c` 过滤。默认 `LOG_BUF_SHIFT=21`，增大日志环可能超出 boot 大小限制。`GKI_DDK_COMPAT=0` 沿用旧覆盖层和历史版本后缀，跳过发布模块重建，不能用于验证本轮 22 个模块的兼容性。

| 关键路径 | 接口与维护约束 |
| --- | --- |
| [boot.c](drivers/platform/xiaomi/vermeer/boot.c) | 在扫描 FDT 前通过 `arm64_override_fdt()` 弱符号合并 ABL 参数，保留低地址 DMA 和启动所需内存信息，并过滤冲突的 ABL DMA、KASAN 和性能 governor 参数（保留 `qcom_geni_serial.con_enabled=0`） |
| [VFS 接口](fs/vermeer_mount.c) 和 [mount.c](drivers/platform/xiaomi/vermeer/mount.c) | `do_mount()` 返回后同步执行板级回调。回调可能再次挂载，需要在挂载锁外运行。覆盖层在切根前打开，随后复制到 `ram15` |
| [pwrctrl.c](drivers/platform/xiaomi/vermeer/pwrctrl.c) 和 [wifi.c](drivers/platform/xiaomi/vermeer/wifi.c) | 控制器 `post_init` 配合延迟探测，协调 WLAN 上电。RC0 的 GPIO96 作为 WCN7850 的 WAKE#，由端点管理设备唤醒 |
| [suspend.c](drivers/platform/xiaomi/vermeer/suspend.c) 和 [clock.c](drivers/platform/xiaomi/vermeer/clock.c) | `power:suspend_resume` 标记每次 s2idle 的 MC0 窗口，平台回调采样 XO 和 DSP。时钟锁内只复制快照，`incomplete` 表示采样不完整 |
| [compat.c](drivers/platform/xiaomi/vermeer/compat.c) | 兼容旧 `netmgrd` 的内核版本识别，防止其跳过 rmnet 初始化。其他进程仍读取正常版本 |
| [bootlog.c](drivers/platform/xiaomi/vermeer/bootlog.c) 和 [reboot.c](drivers/platform/xiaomi/vermeer/reboot.c) | 调试版通过 `sched_process_exec` 观察 init，平台重启通知器保留正常重启超时保护 |
| [bootlog.c](drivers/platform/xiaomi/vermeer/bootlog.c) | 注册 ramoops，记录待机阶段，将 panic 转储追加到同一份启动日志 |

## 6. 实机回归清单

保留日志时同时记录 ROM、镜像 SHA-256、冷启动或软重启、槽位与启动 ID。未经授权不改变槽位或擦除数据。以下项目需要在新构建上逐项验证。

| 场景 | 观察点 |
| --- | --- |
| 冷启动与数据 | `uname -r`、`ro.boot.slot_suffix`、`sys.boot_completed`、Boot Control 成功标记，解锁后确认 `/metadata` 和 `/data` 可读写，原有加密数据可访问 |
| 无线与蜂窝 | WLAN 冷启动枚举、双 STA、热点、WPA3 长待机重连、蓝牙通话与 A2DP，移动数据和 rmnet 接口 |
| 崩溃日志 | 调试版用 Magic SysRq 的 crash 功能触发 panic，重启后检查本次和上次的 `/metadata/vermeer-boot-<编号>.log`，核对 panic 原因、CPU 栈和启动记录 |
| 显示与输入 | 60、90、120 Hz 来回切换、熄屏恢复、触控、指纹、亮度及 WQHD+ 重启后的尺寸 |
| 媒体与供电 | 首次及再次打开相机、视频录制与播放、扬声器、充电状态、温度和 NFC |
| USB 与存储 | OTG 挂载和安全移除、重插 ADB、`/proc/swaps` 与 `/sys/block/zram0/comp_algorithm`。不要重置正在使用的交换盘 |

### 小米服务与红外

OS4.0.2.0 的服务接口和限制见[板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)。在已授权的调试机上分开检查服务、内核计数和实际效果。

- 用 `getprop init.svc.mimd-service2_0`、`getprop init.svc.minetd`、`getprop init.svc.mi_thermald` 和 `getprop init.svc.vendor.bluetooth-btlinux` 检查服务状态。至少间隔 25 秒重复记录对应的 `init.svc_debug_pid.*`，排除服务崩溃后由 init 自动拉起。MiMD 的 PID 变化时检查日志中的 `Error writing /proc/global_reclaim` 和 `SIGABRT`。确认 `/dev/memcg` 实际挂载了 memory 控制器，检查 `mimd/critical0` 至 `critical2`、后台切换、内存压力和应用重载次数。
- 对照 `/sys/class/thermal/thermal_message/` 下的 `screen_state`、`usb_online`、`board_sensor_temp` 与亮灭屏、插拔线和充电过程。国行 OS4.0.2.0 可用 `python3 vendor/xiaomi/vermeer/scripts/check_board_temp.py --adb adb.exe -t <transport_id>` 只读检查温控服务、七路输入和板温输出。六路热敏电阻由 ADC5 Gen3 提供，电池温度由电源驱动提供，虚拟板温由 ROM 的 mi_thermald 计算。若板温为空或 PMIC 的 `thermal_board_temp` 为零，用 `dumpsys thermalservice` 检查 HAL 是否返回温度，不能仅看 `HAL Ready`。检查 `cpu_limits` 和各簇 `scaling_max_freq`，同时保留其他温控策略。游戏中结合 `/sys/module/migt/parameters/frame_stats`、帧时间和 CPU 频率核实 MIGT 是否被系统启用，退出后检查频率下限能否恢复。
- [小米服务接口与限制](vendor/xiaomi/vermeer/README.zh-CN.md#os4020xnkcnxm-小米服务)列出触控、UFS 健康诊断和异常日志。GT9916 默认只启用直接坐标上报，关闭实验性掌压和游戏固件命令。排查触控时先用 `getevent -pl` 定位 `goodix_ts`，再用 `getevent -l /dev/input/eventN` 检查滑动时是否持续产生位置和同步事件。UFS 的支持位和进度只反映设备状态，不能据此认定整理操作已执行。
- 检查 `/dev/ir_spi` 的权限和标签，用万能遥控测试短按、长按及待机恢复后真实家电响应。触控回归同时检查十指、屏下指纹和 Recovery。不要根据设备节点存在就判定硬件可用。

### 蓝牙网络共享

提供网络的一端打开蓝牙网络共享，另一端连接已配对的设备并启用互联网访问。只配对时没有持续的网络服务，不能以设置页的连接标志判断共享是否可用。测试时让客户端暂时只使用蓝牙上网，连续加载网页并下载文件，再恢复原网络设置。

在已授权的调试机上用 `adb shell dumpsys tethering` 检查 `bt-pan` 是否处于 `TetheredState`，用 `adb shell ip -s link show bt-pan` 比较传输前后的收发计数。若发送停止而接收仍增长，检查 `adb logcat -d -s vermeer-btlinux` 是否有满长 ACL 包写入错误，同时记录是否还能重连、耳机能否正常播放。不要公开包含设备地址的原始日志。

Vermeer 仅在现有 TCPMSS 路径 MTU 钳制规则处理从 `bt-pan` 进入的 IPv4 转发握手时，将客户端通告的 MSS 上限设为 960 字节，已有更小值保持不变。此项只影响新连接的 TCP 回程分段，IPv6、UDP 和 QUIC 不受影响。验证时先确认共享转发链中有 `--clamp-mss-to-pmtu`，再新建 IPv4 TCP 连接，对比持续下载速度和满载往返延迟。

### 文件选择器等待冻结应用

在已授权的调试机上检查 `getprop init.svc.millet_monitor` 和 `cat /proc/millet/millet_stat`。服务运行且 `binder_registered 1` 时，记录打开文件选择器前后的 `reports`、`sent`、`dropped` 增量。握手不计入这三项。另看 `signal_registered`、`packet_registered` 和 `signals`、`watches`、`packets`，分别确认信号通知和指定 UID 的一次性 TCP 监听。发送成功只说明内核已交给 Netlink，还需核对目标应用的 cgroup 是否解冻、对应 Binder 等待是否结束。解锁后桌面卡住时也需单独核对等待链。

### WQHD+ 和刷新率

[N11 面板](drivers/gpu/drm/panel/panel-xiaomi-vermeer-n11.c) 用 DDIC 命令调整扫描频率。60、90、120 Hz 共用原厂四通道 DSI 链路参数。在已授权的调试机上先用 `adb shell uname -r` 核对构建号，再从 `K70DISP` 日志核对 `phy0 bitclk=1200000000` 和 PHY 时序 `[00 27 0a 0a 1b 25 0a 0b 0a 02 04 00 20 0f]`。这些是驱动请求值。分别检查冷启动、息屏更新和唤醒后的画面。

[display.c](drivers/platform/xiaomi/vermeer/display.c) 同步 DPU tearcheck，恢复时重新应用保存值。DSI0 在面板同步信号（TE）缺失时的计数周期下限为 25 毫秒。正常 TE 仍按面板节奏触发。重点检查 60 Hz 下是否出现重复 vblank。

若重启后界面元素放大，先用 `adb shell wm size`、`adb shell wm density` 检查。选择 `1440,3200,560` 且物理尺寸为 1440×3200 时，系统可能残留 1080×2400 的强制尺寸。[启动规则](vendor/xiaomi/vermeer/init/restore-wqhd.rc) 仅在启动完成且保存值与生效值均匹配时重置尺寸。手工目标 `make -f build.mk repair-wqhd` 会检查机型、启动状态、分辨率和保存值，再执行 `wm size reset`。它会改变设备设置，保留密度和刷新率。

### 相册播放杜比视界和 HDR10+

国行 OS4.0.2.0.XNKCNXM 使用默认 DDK 构建时需提供同版 `vendor.img`，以便启用 QTI 杜比视界和 HEVC 解码器，并沿用原厂 HDR 显示声明。用相册分别打开未加密的杜比视界、HEVC HDR10+ 和普通 HEVC 文件，检查首帧、拖动进度条和音画同步。返回桌面后检查动态壁纸和控制中心背景模糊。播放报错时，在已授权的调试机上保存复现时的 `adb logcat -d`，按时间查看 `MediaCodec`、`CCodec`、`QC2` 和 `gralloc` 的首条错误。视频和动态壁纸的兼容路径将线性 P010 转为 RGBA1010102，保留视频图层的 10 位精度。默认使用系统原有主屏合成格式。要测试 PQ 视频的 10 位合成，请在 `vendor.img` 同目录提供同版原厂 `/system_ext/lib64/libsurfaceflinger.so`，使用 DDK 模式重新构建。未提供时不会切换主屏格式。检查天空等渐变区域的色块、画面是否连续更新和返回桌面后的显示。首次开机解锁和再次亮屏时都要检查壁纸。杜比视界直接输出 P010 时仍可能绿屏。解码与屏幕 HDR 输出需分开验证，详见[板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)。

### 哔哩哔哩有声但画面停在首帧

在国行 OS4.0.2.0.XNKCNXM 的 DDK 版本上分别播放横屏和竖屏 HEVC 视频，检查连续画面、颜色、音画同步和拖动进度条后的恢复。若仍卡住，在已授权设备上用 `adb logcat -d | grep -E 'Output Format at frame|Failed to create image|updateTexImage|ijk_ext_render'` 核对同一次播放。解码器输出 Venus NV12 属于预期行为。若应用仍在创建 EGLImage 时报告 `fmt=2141391876`，检查 QC2 过滤器和转换库是否同时生效。

### OpenCL GPU 计算与 Vulkan

OS4.0.2.0 的拆分 DDK 构建可用 `VERMEER_CLVK_DIR` 加入 arm64 clvk 和在线编译器。输入版本、相机隔离及限制见[板级说明](vendor/xiaomi/vermeer/README.zh-CN.md#可选的-clvk-后端)。省略时沿用相机适配层，无 KGSL 的普通进程枚举到零平台。用[探针](vendor/xiaomi/vermeer/scripts/README.zh-CN.md#gpu-探测和回归)配合 `--require-opencl` 验证计算回读。另用[离屏测试](vendor/xiaomi/vermeer/scripts/README.zh-CN.md#vulkan-离屏渲染)核对普通像素回读、Android 安全堆与 Vulkan 受保护提交，再查同次启动的 SurfaceFlinger。可用 `VERMEER_TURNIP_DIR` 集成[自编译的 Android arm64 Turnip](vendor/xiaomi/vermeer/hal/turnip/README.zh-CN.md)。该 HAL 提供 A740 的实验性双精度着色器路径，用同一目录的 `hal_fp64` 检查实际回读。SID 2 调试模式可接受一次用户态填充请求，命令和地址由内核生成。通用 Vulkan 受保护队列和 SurfaceFlinger 受保护合成仍不可用。

### 图形界面随机卡住

画面停住但声音仍正常时，记录操作和时间，检查 SystemUI 与前台应用的 ANR。已授权的调试设备可以用 `ps -AT -o PID,TID,STAT,WCHAN,COMM` 和 `cat /proc/<线程号>/stack` 对照同一时段的线程。关注 PRIME 导入在 `dma_buf_map_attachment` 等待 fence、`msm-vm-bind` 在 `dma_buf_unmap_attachment_unlocked` 等锁，以及其他进程在 GEM 句柄创建或释放时阻塞。单次短暂的 fence 等待不足以判断死锁。另查内核日志中的 `GMU OOB`、`hangcheck` 和地址转换故障。

在 Vermeer 上，导入的共享缓冲区使用 `BOOKKEEP` 跟踪 VM_BIND 页表任务，回收路径仍等待任务完成。VM_BIND 执行完页表更新并释放 MMU 锁后，再释放导入对象的操作引用。复测时反复滑动含 WebView 的页面、进入多任务界面、下拉通知栏并切换应用，观察是否仍发生输入超时、花屏或进程重启。

若短视频返回首页后应用不响应，检查同一时刻的播放器输出线程、纹理渲染线程和主线程。OS4.0.2.0 的 DDK 覆盖层将帧历史与纹理更新分开加锁。复测时连续切换竖屏视频、返回首页播放另一段视频，再切换前后台。检查触摸响应、音画同步、黑帧及拖动进度条后的恢复。若出现 `Can't create AidlComposerClient`，先核对 tombstone 的 UID、父进程与系统 SurfaceFlinger 的启动时间。用 `adb logcat -d | grep -iE 'SurfaceFlinger|ANGLE|ANR'` 在主机端筛选，避免设备 shell 将筛选词当成命令。

### N11 熄屏显示与屏下指纹

GT9916 根据 ROM 的指纹、图标、AOD 和双击开关选择手势。面板进入息屏或低功耗显示、系统尚未休眠时，驱动在指纹区外识别单指短按，要求 300 毫秒内抬起，横纵偏移各不超过 48 个面板像素。滑动超限、多指或校验失败会取消本次识别。指纹区保留按压上报，系统休眠后由触控固件识别手势。指纹模式 1 至 3 且图标开关开启时，单击任意位置可请求显示指纹图标。非交互模式 1 屏蔽单击，模式 2 屏蔽全部手势。关闭设备唤醒或没有启用的手势时，触控按原流程下电。手势唤醒仅短时保护事件上报，不保持面板常亮。

开启双击亮屏后，Doze 下第一次抬起到第二次按下间隔不超过 300 毫秒，两次落点横纵偏移各不超过 144 个面板像素，第二次短按抬起时上报 `KEY_WAKEUP`。允许单击时，第一下抬起立即上报 `KEY_GOTO` 请求显示指纹图标。关闭单击仍可双击亮屏。

分别在图标消失后和拔线待机数分钟后测试。先在指纹区外单击确认图标出现，再双击确认亮屏。复测指纹按压、遮挡、关闭双击和关闭图标的情况。对照 `goodix-berlin` 中断计数和按键事件，启用启动日志时可用 `single tap`、`double tap` 及其后缀 `via Doze`、`via firmware` 区分手势与来源。

在已授权的调试机上，分别在亮屏、熄屏显示（AOD）期间和唤醒后读取状态。短时 AOD 结束后面板可能已彻底下电。不要用持续 ADB 轮询测量待机功耗。

```bash
adb shell cat /sys/class/mi_display/disp-DSI-0/doze_state
adb shell cat /sys/class/mi_display/disp-DSI-0/rail_state
adb shell cat /sys/class/mi_display/disp-DSI-0/doze_brightness
```

- `active` 表示面板可发送 DSI 命令。`requested` 是请求档位，`applied` 是驱动用于指纹和退出息屏的模式。0 为普通模式，1、2 分别对应高亮和低亮配置，3 为遮挡。查看连续亮度请读 `aod_dbv`，它记录最近成功下发的 AOD 亮度码。指纹动画临时退出 AOD 时，`fod_normal` 或 `lhbm` 可为 1。回到普通亮屏后检查亮度、色彩、刷新率和指纹光斑是否恢复。
- OS4.0.2.0.XNKCNXM 使用匹配的官方 ROM 和 DDK 覆盖层时，检查 `adb shell getprop init.svc.vendor.vermeer-aod` 是否为 `running`。`session` 为奇数时接收环境光请求，`ambient=0` 表示沿用系统请求。缓慢改变光照，检查 `aod_dbv` 在 341 到 4095 之间变化，300 lux 及以上达到上限。快速掠过顶部不应关屏。距离传感器报告近距并保持至少 500 毫秒后应看到 `ambient=3`、`applied=3` 和 `aod_dbv=0`，时钟完全不可见。移开后应恢复到当前光照对应的值，再测试指纹。
- 在时钟出现后约 10 秒保持无遮挡，分别测试照度从 60 lux 直接降到 10 lux、直接关灯到 0 lux、缓慢调暗和暗处启动，确认时钟仍显示。再在时钟出现后 3 秒、15 秒和 1 分钟分别用手掌贴住顶部。至少一次持续遮挡超过 1 分钟，确认时钟在遮挡期间始终熄灭，移开后才恢复。
- 若距离始终报远，光感可根据多级快速下降至近全暗，或手掌漏光时的密集下降过程补判遮挡。两种情况都需保持低照度 800 毫秒。收到新远距事件立即恢复，否则需要照度明显回升并稳定 350 毫秒。单个明暗跳变只调亮度。分别测试快速贴住、缓慢调暗、直接关灯、长时间遮挡后移开，以及移开后光照保持稳定。光感补判有误判和漏判风险，具体条件见[板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)。
- 开启全天显示，保持光照不变，观察至少三次防烧屏自动换位。确认时钟仍会移动，换位瞬间没有白线。再在连续调亮、调暗和自然休眠后复测。遮挡期间触发指纹高亮后取消，检查时钟是否仍熄灭，移开遮挡后再检查亮度。
- 分别在 60、90、120 Hz 下检查亮屏切换刷新率、息屏动画、时钟和通知图标更新、遮挡恢复与唤醒。用外部相机记录白条出现的时间、方向、位置和持续帧数，尽量同时保留系统录屏或截图，比较同一画面是否有条纹。
- 白条复现时比较前后的 `power`、`changes`、`errors`、`aod_resumes` 和 `aod_tx_waits`。最后一项累计统计可见 AOD 提交从等待控制器启动改为等待整帧传输完成的次数。已经传完或原本就等待整帧的提交不计入。计数增加不代表传输成功，需同时检查内核日志中的 `frame done timeout`、`pp kickoff timeout` 和 `dpu_underrun`。
- [板级绑定回调](drivers/platform/xiaomi/vermeer/probe.c)在 SMP2P 注册唤醒 IRQ 后启用带 `wakeup-source` 的通道。出现 `failed to enable SMP2P wakeup` 时，即使设备已绑定，也需核对 ADSP 的唤醒状态、DT 属性和 IRQ。挂起中止与正常恢复的统计见[板级说明](vendor/xiaomi/vermeer/README.zh-CN.md#唤醒与休眠统计)。

- 休眠后亮度不变或移开后亮度不恢复时，检查 `/sys/bus/platform/devices/smp2p-adsp/power/wakeup` 和 `smp2p-sleepstate` 的同名属性，两者应为 `enabled`。检查 `dumpsys sensorservice` 的距离和 `TCS3720ALSPRX Ambient Light Sensor Wakeup` 订阅。若多条采样时间戳间隔数秒，送达时间却挤在几毫秒内，检查传感器唤醒链路。另测待机耗电和唤醒次数。
- 对比自然休眠前后的 `/sys/power/suspend_stats/success`、`doze_state` 和 `rail_state`，避免持续 ADB 轮询干扰休眠。稳定 AOD 在 s2idle 往返时应保持同一奇数 `session` 和原有显示或遮挡状态。`aod_resumes` 统计沿用面板状态的恢复次数，此时 `prepare_us=0`。若系统仍在 DOZE_SUSPEND 而会话转为偶数，核对 `power`、`errors` 和面板复位情况。
- 全天显示测试时，保持无遮挡超过 5 分钟，再分别测试暗处、口袋和短时显示。国行 OS4.0.2.0 的匹配覆盖层将专用 AOD 传感器的 3 档转为低亮 5 档，暗处也不再由此档触发自动暂停，需实测待机耗电。黑屏时先看 `adb shell dumpsys activity service MiuiDozeService`，若显示 `OFF` 且 `active=0`，检查系统定时、省电和口袋状态。若 `active=1 applied=3`，检查距离事件。用 `adb shell dumpsys sensorservice` 区分 `Aod  Wakeup`、`NonUi  Wakeup` 和标准距离传感器。
- 比较一次熄屏和唤醒前后的 `power`（OS4 电源通知次数）、`changes`（低功耗切换计数）和 `errors`（发送失败次数）。若 `power` 不增长，先核对 ROM 的 SurfaceFlinger 扩展和显示通知接口。若 `errors` 增长，检查内核日志中的 `N11 doze` 和 DSI 错误。发送成功不能证明面板画面或功耗正常。
- 覆盖 60/90/120 Hz、短时 AOD、直接亮屏、指纹按下后移开、认证成功和失败。遇到闪屏、残影或唤醒黑屏时记录触发顺序及状态。
- 普通亮屏转 OFF 后，面板可从进入睡眠起保留供电 350 ms。比较 `rail_state` 的累计计数，`deferred` 表示延后下电，`reused` 表示成功复用供电，`fallbacks` 表示复用失败后断电重试。`held` 仅表示读取时仍在保留供电。快速亮屏也可能复用，需结合 `doze_state` 和时间线判断是否进入 AOD。超时后按正常流程下电，需另测待机功耗。评估跳帧时对齐 `setDisplayPowerMode`、`Choreographer` 和 `FrameTracker` 的时间。
- 在 AOD 时钟仍显示时读取 `rail_state`。`reset_overlap_us` 是最近一次准备面板时已满足的复位保持时长，最多 12000 µs。即使 `reused` 增长，提前唤醒或后台工作尚未运行也可能使该值为 0。`prepare_us` 是最近一次成功准备面板的耗时，包含等待、命令发送和可能的断电重试，准备失败时为 0。下一次亮屏准备会覆盖这两个值。以 SurfaceFlinger 的同步调用起止时间衡量完整的 OFF 和 DOZE 耗时。

### 休眠、USB 唤醒与串口

采样前先核对正在运行的内核和已加载模块。ZIP 文件名、安装回执和当前启动版本可能不同。调试系统授权后只读检查以下项目。

```sh
uname -r
getprop ro.build.version.incremental
getprop ro.boot.slot_suffix
cat /sys/power/suspend_stats/success /sys/power/suspend_stats/fail
grep ' debugfs ' /proc/mounts
cat /sys/kernel/debug/qcom_stats/vermeer_sleep
```

调试版仅在 AOP 目录公布 Kalama 监视区且映射成功时提供只读的 `qcom_stats/aoss_blockers`。内核不提供 `aoss_sample` 写入口。请勿通过其他接口主动启动监视。读取不发送 QMP 命令。空头、DDR 转储和其他格式分别显示 `state=idle`、`state=ddr_dump`、`state=busy`，均为 `samples=0`。仅解析已有的三次、每次间隔 5 秒的稳定 RBSC 记录。结果不能证明属于本次待机，空头也不能证明固件定时器可用。读数变化或记录未完成返回 EAGAIN，计数越界返回 EPROTO。

`wlan_rf` 和 `wlan_bb` 只表示就绪位，不能区分蓝牙与 WLAN，也不提供 XO 请求次数或 ARC 实时聚合等级。对照 WLAN 固件时仅在测试边界读取 `/sys/kernel/kiwi_v2/power_stats`，读取会主动发出 WMI 请求。比较同次启动的 `deep_sleep_enter_counter` 和累计睡眠时间增量，避免把 WLAN 睡眠次数当作整个 SoC 的切换次数。

需要核对 DDR 投票时，在清醒状态单独读取调试版的 `/sys/kernel/debug/qcom_stats/drvs_ddr_votes`。当前仅支持 19 行 DDR 表，其他行数不发送投票查询。读取会向 AOP 请求一次即时快照，恢复后的值无法证明睡眠期间是否撤票。不要在挂起过程中轮询。见[20 个 DRV 槽位的采集和比较](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md#ddr-投票快照)。

Vermeer 调试版在 s2idle 的 suspend_late 被动采样睡眠计数与 CDSP 资源请求，resume_early 仅在内核累计睡眠时间增加后向 AOP 请求 DDR 投票。保留完整的 `PM: suspend entry` 到 `PM: suspend exit` 内核日志。用 [suspend_votes.py](vendor/xiaomi/vermeer/scripts/suspend_votes.py) 配对 `K70DRV`。未记录到睡眠增量时显示 `skipped=no_sleep`，边界计数仍保留。见[采集和解释方法](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md#挂起与恢复的-ddr-投票)。

启用 `CONFIG_XIAOMI_VERMEER_ADSPRPC_COMPAT=y` 时同时接入 `cdsprmglink-apps-dsp`。调试版的 `K70CDSPRM` 中 feature=12 表示协议版本，feature=2 的 value=1/2 表示请求或撤销 CPU 延迟限制。该限制与 DDR 带宽投票分开记录。

挂起边界的 `K70CDSPRPC` 在 ret=0 时有效。waiting 是仍待回包的兼容请求数，clients 是对应会话位图（位 0 对应会话 1），release 是其中释放进程的请求数，first 是按上下文编号遇到的首个请求的 handle/sc。监听线程长期等待反向调用属于正常情况。关闭设备时查 `vermeer-adsprpc: CDSP release failed`，并结合挂起前后的 waiting 判断是否仍有未完成调用。日志有限流，释放成功也不能单独证明固件已撤票。

调试版按相同的 `seq` 和 `phase=late/early` 对照 `K70CDSPSleep`、`K70CDSPVote` 和 `K70CDSPPM`。若 entered 大于 exited，CDSP 正处于睡眠投票区间，比较驻留时间时需将 now 减 entered 加到 ticks 上。Q6 的 ab、ib 为原始字节带宽值，不能直接与 BCM 的 14 位编码比较。latency_raw 是原始延迟字段，Q6 的零值表示未请求限制。active 按固件五个保护域槽位列出客户端数量。缺失或 err 表示无法取得该项，不能按零票处理。两次边界采样都不代表睡眠全过程。

v34 调试版可在同一启动的清醒测试窗口前后各读取一次 `ddr_stats`，随后保存同目录的 `vermeer_sleep`。保留开机至回插后的完整内核日志。以下命令在仓库根执行，文件名代表同一启动的采集结果。

```bash
S=vendor/xiaomi/vermeer/scripts
python3 "$S/vermeer_v34.py" --records before.sleep after.sleep < kernel.log
python3 "$S/suspend_votes.py" < kernel.log
python3 "$S/qcril_identity.py" < threadtime.log > request.meta
python3 "$S/qcril_locks.py" --metadata request.meta radio.log power.log
```

`K70LPM` 给出 freqsync 前后逐行变化，`K70LPMEdge` 给出未主动同步的边界值。独立 DDR 记录和四行统计都不能单独确认自刷新。USB 状态按最近一次 K70Time 变化归类，缺少初始事件时为 unknown。核对 K70MCAvg、K70MCSource 和 K70MCScale 的更新代次，再比较 MC0 与 DRV 2。K70RSCBind 来自探测期，K70RSCExec 的控制、等待和消息字段只说明配置。issued_complete 的三组发出位与完成位对应进入、退出和恢复后。全零不能排除硬件已清位。KiwiRXPrior 的延迟起点是检测到积压的时刻，前批次执行时间来自调度器累计值。

QCRIL 构造日志使用带日期、PID 和 TID 的 logcat threadtime 格式，保留 MirilMsgTunnelIfaceManager 和 QcrilOemhookMsgTunnel。仅本地处理原日志。`ex_candidate` 按同线程构造、同槽和 100 ms 窗口筛选，依次为 requestId 和 msgId。只有带同一 serial 的明确消息字段才列入 serial_msg_id。deadline_fit_1s 比较释放与首次、末次获取后 60 秒的偏差，需另查超时标记和实际属性值。

调试版的 `K70PCIeClk` 在 s2idle 的 prepare_late 和 restore_early 分别读取 GCC。每对值按进入、退出排列，`vote=1` 为本地使能票，`off=1` 为分支 CBCR 的 CLK_OFF 置位。方括号按「设备/连接名=进入前 prepare 余额」列出消费者。余额仅覆盖当前句柄的公开 prepare/unprepare 调用，内部持有和子钟引用另计。`refs_ret` 非零时列表可能缺失或截断。边界读数无法证明整个睡眠期间的门控状态。

`K70TCSExec` 的 `wake=0/1` 分别对应睡眠和唤醒命令。两段依次为 flush 到 machine_suspend 退出、退出到恢复采样。只在对应段 `valid=1` 时读 `issued_new` 和 `complete_new`，表示命令状态寄存器出现新的发出位或完成位。全零或保持置位都无法判定本轮是否执行。MC4、SH5 在这里跟踪的是普通睡眠和唤醒槽，不能据此推断主动快速投票或 DDR 实际驻留。

调试版可在同轮日志中检查以下记录，配合 `vendor/xiaomi/vermeer/scripts/suspend_votes.py` 解析。

- `K70PSCI` 在集群 PSCI 调用返回后、genpd 恢复前读取同次 flush 的槽。状态 `0x41000044` 和 `0x4100c344` 对应 DT 中的两级集群请求。按 CN0、SH0、SN0、MC0、MC4、SH5 顺序，每项占两位，低位睡眠、高位唤醒。仅解读 valid 中有效位的 issued、complete 新变化。锁繁忙、无新 flush 或时序不匹配时可以没有记录。调用时长不能当作硬件驻留。
- `K70PSCIStats` 按 CPU 统计 s2idle 域空闲调用返回次数，core 为单核请求，shallow 和 deep 为两级集群请求，runtime_cluster 单列同期非 s2idle 的集群返回。跟踪点不提供固件返回码。`K70PSCIRetry` 保留最近八次 flush 中成功配对的样本，最后一次可能与 `K70PSCI` 重复。
- `K70PSCIResult` 在设备恢复后汇总每个 CPU 的最深状态请求。calls、failed 为调用和失败次数，last_ret 和 last_error 为最近返回值和最近非零错误。`K70PSCIError` 记录每核最近一次失败调用的起止计数。用 suspend_votes.py 的 timer_vs_call 核对同一窗口内恢复通知的先后顺序，unknown 或 unpaired 表示无法判定。采集点位于 `psci_cpu_suspend_enter()` 返回后，数值是 Linux 返回码，不能直接换算硬件驻留时间。
- `K70RSCMode` 核对启动时的 solver、hw_channel 和 genpd 路径。Vermeer APPS DRV2 使用单通道 0，由集群 genpd 触发。调试版 `K70RSCGenpd` 的 busy 和 flush_failed 分别表示控制器忙或 flush 失败导致的否决，off/on 统计通知次数，可能包含回滚。fresh=0 时 seq 沿用上次值。旧日志的 `K70RSCComplete` 仅保留原始位变化，不能判定 APPS 休眠成功或失败。
- `K70PDC` 的 spi_mirror=1 表示映射了原厂中断触发类型表。调试版 `K70PDCWake` 在 noirq 挂起后和恢复前回读 PMIC 级联引脚 1。核对 enabled=1、type=4 和 SPI 481 的 level=1，分别表示已使能、高电平触发和固件表中对应的电平类型。另测 RTC 定时唤醒、电源键及 Wi-Fi 保活。
- `K70WakeRoute` 记录首次唤醒 IRQ 及 PDC 引脚。spmi=1 表示沿 PMIC 仲裁器的 periph_irq 解析级联路由，-1 表示未找到引脚。路由存在不能证明 PDC 睡眠序列完成。
- `K70TimerPending` 将仍活跃的 [timerfd] 唤醒源 ID、激活代次与同步 epoll 通知关联。用 cookie 对照 `K70Timer`，用同次启动的进程表查 setter。age_ms 是激活至采样的时长，canceled=1 表示时钟变更通知，resume_work=1 表示由 timerfd_resume_work 发出。将激活时刻 tick 与同轮 K70TCSClock 对照，区分入睡前阻塞与恢复期间的通知。碰撞、非同步激活或过期记录显示 unknown。日志限速，缺行不能排除定时器参与。
- `K70AOP` 的 valid 为 1 时，count_up 和 reset_or_wrap 的位 0、1、2 分别对应 AOSD、CXSD 和 DDR。ddr_changed 是 DDR 表变化的行掩码。调试版在累计挂起时间至少一秒且 DRV 查询成功的恢复周期，于 PM_POST_SUSPEND 尝试一次 DDR freqsync。收到应答后至少等待 500 微秒并复核表布局。成功后至少间隔 30 秒，失败后退避 300 秒，debugfs 同步忙时跳过。没有定时唤醒。用 `K70DDRSync` 的 counts、durations 行掩码和 `K70DDRSyncLPM` 观察同步前后变化，empty 标出计数为零的有效频率行。用 `K70AOPSync` 与同轮 early 和 post_suspend 比较独立的三条记录。ret=0 不能证明统计更新。被动快照无变化时，在清醒状态核对原有 `K70FreqSync` 的 QMP 结果和同步后驻留，避免将未更新的统计判成未休眠。

分析 RPMh 执行证据时，保留 K70TCSClock、K70SlotExit、K70DDRTable、K70Slot、K70TCS、K70Vote、K70Boundary 和 K70XO。用 suspend_votes.py 核对命令槽状态是否变化。定位熄屏唤醒还需 K70Timer、K70Alarm、K70Touch、K70LinkFail 及完整的 PM 入口和出口。

分析显示域关断时，保留同次挂起的 K70MDSS、K70SyncPD 和 K70GDSC。按[电源域与收包关联](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md#s2idle-电源域与收包关联)区分软件状态与硬件完成位。

调试版的 `K70CPUSS` 按 `seq` 配对 late 和 early。debugfs 根目录的 `vermeer_cpuss` 中 0–7 为 CPU，8 为集群。count 四列按 C1/C2D/C3/C4 或 D1/D2D/D3/D4 排列，ticks 为 C2/C3/C4 或 D2/占位/D4。仅解释 cfg_rc 成功且 cfg 对应位启用的列，c4_sum 只汇总 cpu_mask 中的核。D4 增长只证明集群进入过该状态。`K70DDRPublish` 的三类掩码分别标明 freqsync 前后 LPM、频率及其他行的变化，decreased 表示可能清零或回绕。统计发布时刻由固件决定。

`suspend_votes.py` 用硬件时间窗口配对独立编号的 CPUSS、AOSS 和 RSC 记录。查看 `collapse` 中的 D4 增量、PDC pending、统计变化掩码和 TCS 证据。`no_new_evidence` 表示采样未捕获新执行边沿，无法排除两次读取之间已完成的命令。`ddr_interval` 对比相邻有效 freqsync 的经过时间、频点累计时间和 LPM 时间。频点累计正常也不能证明 LPM 已启用。

调试版按以下顺序核对深睡证据。

- 当 `cfg_rc=-22` 时，检查 `K70CPUSSSCM` 和 debugfs 的 `scm_idx`。两列依次为计数和驻留配置。仅在 seen=1 时解释固件 status，-2 表示参数无效，-3 表示地址无效。驱动仅在启动时跟踪本任务的配置读取。
- 对计数配置返回 -EINVAL 的行，`K70CPUSSRaw` 与 `raw_idx` 单列 v1 计数区的原始值。mask 位 0–7 对应各 CPU C4，位 8 对应集群 D4。仅比较同一启动、同一 seq、相同掩码和有序时间戳的 late/early。未增长可能是计数器没开，下降可能是复位或回绕。配置失败时无法判定使能或驻留时间。首次实机验证应保留可恢复的旧镜像，确认计数窗口可读。
- `K70DDRBetween` 比较上一次成功同步后和本次同步前的同布局表。对照 `K70DDRPublish` 和 `K70AOPSync`。前者可跨多个挂起周期。频率驻留增长只证明频点统计在刷新。
- `K70Banks` 记录 DRV2 的 sleep/wake 使能掩码。每个值的低、高 16 位依次对应该组的两个 TCS。调试版在 genpd 提交后回读，若已分配的命令缺失则返回错误并标记下次重写。on=0 时忽略 post。用 `suspend_votes.py` 检查 missing、extra 和 changed；busy 表示采样瞬间忙的 TCS 编号位图。
- `K70XOEdge` 的位 0/1 对应 XO 睡眠和唤醒命令，valid 只覆盖两端使能且地址、数据、消息类型一致的槽。issued 和 complete 只统计新置位。检查 `K70PDCRoutes` 的 mismatch 和 first_pin 定位已启用且有 Linux 映射的 PDC 路由与 SPI 镜像不一致的情况。
- `resume_cancel` 将实时钟取消通知与同轮最近一次已配对的 genpd ON 对齐，on_seq 标识重试轮次。wall_step_ns 为实时时钟与启动时钟偏移增量之差。same_attempt_abort 只说明同轮随后有 timerfd 中止记录，不能单独证明该描述符唤醒了硬件或导致下一轮失败。
- `K70RSCOn` 在同一次 genpd 关闭请求后的首次 ON 采样。solver_cfg 为刷新与恢复时的原始配置，位 24 表示 solver 配置。valid、issued、complete 按 CN0、SH0、SN0、MC0、MC4、SH5 排列，每组低位 sleep、高位 wake。只把相同命令上的状态位上升作为新证据。通知可能来自回滚，缺行可能因锁竞争。`K70PDCWake` 的 pending 是上级中断瞬时状态，负数为查询错误，零也可能是中断已处理。
- `K70TimerPending` 中 offsets=1 时对比 real_delta_ns 和 boot_delta_ns。相等表示实时时钟相对单调时钟的偏移增量可由累计睡眠解释。差值还可能包含校时或采样误差。repeat=1 表示上次取消仍待消费，不计算实时时钟偏移差。结合激活 tick 和最后一次 flush 判断时序。

Vermeer 恢复时对未设到期时间的 `CLOCK_REALTIME` 校时监听器比较两种偏移。只有启动时钟和实时时钟相对单调时钟增加相同的正值时，才更新基准并跳过本次取消通知。实际校时、已设到期时间的定时器和闹钟仍走原路径。

分析挂起失败时先看 `/sys/power/suspend_stats/` 的增量。调试版在下次 s2idle 尝试开始时输出前一次失败的 `K70Early`。按 `previous_ns` 对齐前一条 `K70Time` 的启动时钟时间。`phase` 表示首次激活时所处阶段，`first=unknown` 表示从进入到冻结结束的观察范围内未捕获激活，此时阶段仅为最后观察位置。`epoll_tgid` 是观察到的第一个 eventpoll 激活进程，0 表示未记录，不能单凭它确定原始事件。最终一轮若未重试则没有这条汇总。

若最后活动源为 `eventpoll`，结合 `K70Early`、对应进程的 epoll fdinfo、`/proc/net/netlink` 和设备事件时间排查。Vermeer 的 SM8550 UFS 必须从设备和链路均为 ACTIVE 的状态进入系统电源等级 5 挂起，恢复前须同时记录设备为 POWERDOWN、链路为 OFF、主机为 OPERATIONAL。从挂起开始，PHY 通道错误、数据链路错误、链路启动失败、已检测的供电切换失败或电源管理回调失败都会撤销本轮过滤资格。仅在首次复位成功且无错误恢复时，每个普通磁盘仅跟踪本轮恢复后首个完成回调前已派发的命令。同批正常响应可以先返回。恢复后 5 秒内，普通块请求的当前错误 `UNIT_ATTENTION 29/01` 与本轮标记匹配时，最多跳过一次用户空间复位通知。直通请求、延迟错误和后续批次的复位通知照常上报。若最终判断时主机锁忙，或匹配前已发现本轮命令超时、冲突错误、重复复位响应、UFS 恢复排队、链路恢复或新复位，保留通知。还须成功监听 VCC（ldob17）、VCCQ（ldog1）、VDD-HBA（ldog3），并在 UFS 自身的降功耗调用期间同步收到 VCC 的 PRE_DISABLE、DISABLE，在恢复调用期间同步收到 ENABLE。共享轨仍有用户或已经开启时可能缺少事件，其他消费者的通知不能补齐。缺少通知、顺序异常、强制关断或收到故障告警时保留通知。RPMh 返回投票缓存，当前驱动不提供逐轨欠压历史，不能排除无可见异常的瞬时掉电。保留 SCSI 计数、重试及 RPMB 处理。可在独立 tracefs 实例内对照 `ufs:ufshcd_wl_resume`、`scsi:scsi_dispatch_cmd_done` 的 sense_key、asc、ascq 和 `power:wakeup_source_activate`，只看 uevent 无法确定 ASCQ。复测时分别比较插线和拔线的挂起失败增量、冻结失败次数及 UFS 错误。

Vermeer 上 RPMh 活动投票等待可用 TCS 的单次上限为 10 秒，发出后同步等待完成另计。若出现 `RPMh transfer timed out` 或 `RPMh batch timed out`，检查 RSC 完成中断和占用的 TCS。等待槽位或同步完成超时时会复查硬件中断状态，已触发且已置位的槽位可回收。同步等待已超时的调用仍返回 `-ETIMEDOUT`。深睡检查只判断槽位占用。每台控制器使用一个可延后的定时器，活动请求触发满 10 秒后才具备后台复查资格，计时包含系统休眠。系统挂起准备时停表并取消待执行的回收工作。挂起后期、恢复早期及设备 PM 完成阶段只回收已触发且完成位置位的槽位。恢复或挂起中止后按原期限为剩余请求重建后台检查。空闲 CPU 不会为该定时器单独唤醒，实际检查可晚于 10 秒。若看到 `RPMh stalled TCS`，对照槽位号、控制器 idle 及 enabled、issued、complete 命令位图排查。命令位图仅供诊断。未出现 TCS 完成位时继续保留槽位和资源冲突保护，可能导致同资源请求超时并阻止深睡。完成位迟到后可由中断、请求超时检查或可延后的后台检查触发回收。VCC 的 DISABLE 仅表示稳压器驱动接受了撤票，异步请求可能尚未执行完毕。

若出现 `RPMh TCS ... cleanup deferred`，检查对应槽位的 CONTROL、CMD_ENABLE、IRQ_STATUS 和 IRQ_ENABLE。活动槽位控制写入先做最多 10 次 1 微秒延迟复查。活动投票要求可睡眠的任务上下文，检测到中断、关中断或禁止抢占时返回 `-EWOULDBLOCK`。只有发送准备可在锁外继续睡眠轮询，每次写入额外等待最多约 1 秒。Vermeer 内建驱动在系统冻结或挂起时跳过慢速轮询，已开始的轮询在下一次复查时退出。中断、后台清理、PM 复查和锁内中断位校验只做短等待。触发前准备失败返回 `-EIO`，不发布该次活动投票。已完成或确认未触发的请求若清理失败，槽位继续占用，后台从下一节拍起可在自然运行机会重试清理，挂起和恢复回调也能接手首次重试。系统准备冻结时，已经阻塞的发送方会重新检查待清理槽位。冻结期间若同一资源被待清理请求占用，或整组槽位都在等待清理，发送方会主动复查。复查后仍受清理阻塞时返回 `-EBUSY`。正常在途请求仍按原期限等待。后台重试失败后间隔 10 秒再查，期间不重发投票。若出现 `RPMh TCS ... IRQ mask failed`，核对中断使能位是否延迟更新。持续失败可能阻止深睡。

Vermeer 上若互连提交失败，ICC 会尝试恢复原带宽。回滚时某个提供方失败，仍会继续恢复其余提供方，并记录 `ICC bandwidth rollback failed`。BCM 活动批次失败或 WAKE、SLEEP 任一批次准备失败时保留上一对缓存。两批均就绪后一起替换，唤醒与睡眠需求相同时清除旧批次。

时钟活动请求遇到 `-EBUSY` 时会恢复已改动的睡眠和唤醒值。时钟关闭回调无法返回错误，RSC 在恢复或挂起中止的 PM 后置通知中解除冻结并派发补试。时钟重新启用会取消旧撤票，共享时钟按当前两端需求重新计算。同一轮不会循环补试。若看到 `retry disabling ... failed`，检查同一时段的 RSC 清理和超时错误，持续失败可能使时钟保持开启。

分析 CX、MX、EBI、XO 和 MMCX 引用时请保留 K70Links、K70Domain、K70ARCInput、K70ARCSource、K70ARC 和 K70Extra。用 [suspend_votes.py](vendor/xiaomi/vermeer/scripts/suspend_votes.py) 读取同轮子域状态、缓存写入者、MC0 命令候选槽和各子系统驻留。K70ARCInput 记录最近一次聚合尝试的发起域及对端输入。peer=none 时只提交活动请求，sleep_input 不代表已发送睡眠票。K70ARCSource 的 equal 表示缓存两端相同，partial 表示缺少一端。槽位匹配本身无法确认硬件执行。报告的 `apss_cache` 行只配对同轮成功刷新的 K70TCS、K70TCSClock、K70ARCSource 和 K70ARC。来源存在但值缺失、重复、冲突或不完整时显示 `unverified`。该行表示 APSS 缓存，不包含 AOP 聚合等级或无线侧自主 XO 请求。

排查 DRV 2 时同时保留 K70RSC、K70MCSource、K70MCScale、K70TCS、K70Vote 和 K70DRV。按[MC0 峰值来源与换算](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md#mc0-峰值来源与换算)核对唤醒、睡眠命令以及实际峰值来源。low14 没有直接的 MHz 单位。

`suspend_votes.py` 的 `samples=1` 表示只有恢复时主动查询的样本。`drv2_early_peak_match` 只比较有效的恢复峰值与 MC0 唤醒峰值，`consistent` 还要求所有可用样本的平均带宽、峰值、有效位和来源换算吻合。`mc0_sleep_candidate` 要求同代次的请求包含睡眠标签，且其带宽换算结果与原始睡眠桶和写入命令同时吻合。只记录最大平均带宽请求，缺行不代表没有客户端。MC0 的 `0x40000000` 只含提交位。

Vermeer 的 `qcom_aoss/prevent_aoss_sleep` 调试入口中，1 请求阻止 AOSS 睡眠，0 释放该调试请求。入口只在显式写入时发送消息，成功返回仅表示 QMP 传输完成。

若文件不存在，先查版本、调试配置和当前进程的 debugfs 挂载视图。缺失值不能记作零。拔线前后分别保存统计，比较同次启动的计数增量。用 `K70XO` 对照进入 s2idle 时 USB 时钟的 direct、boot_hold 和 incomplete。boot_hold 反映时钟框架的启动引用，不能单凭该标记判定 USB 仍在传输或强制关钟。

DWC3 使用 `dr_mode=otg` 和 `usb-role-switch`，默认角色为 peripheral。GCC 在 Vermeer 上核对内建 DWC3、双角色、角色切换、USB 2.0 高速模式和四路时钟映射。全部匹配后，cfg_noc、core、iface、mock_utmi 由 DWC3 的批量时钟接口管理，GCC 不额外保留这四路启动引用。sleep、XO 和 USB 会话唤醒策略沿用原配置。

验证时分别覆盖拔线休眠、已配置的 ADB 会话、OTG 主机和主机切回外设。拔线窗口中若 `K70XO` 为 `incomplete=0`，检查四路是否仍有 `boot_hold=1`。若 `boot_hold=0` 但仍有 direct 引用，按角色、连接状态和 runtime PM 继续查。ADB 连接时允许有活跃引用。确认重插后可枚举、OTG 设备可识别和安全移除，再比较 AOP 计数。

默认 `mem_sleep_default=s2idle`。PSCI `deep` 有卡死重启风险，长时待机功耗需单独测量。用 `/sys/power/mem_sleep` 查看当前模式。DWC3 在已配置的 USB 数据会话中保留连接和唤醒中断。未保留会话且设备端已绑定时，Vermeer 在系统休眠关断控制器前屏蔽专用中断，恢复初始化成功后再开启。PMIC USB 电源通知与新 UCSI 连接器事件各有 50 毫秒唤醒窗口。连接器工作随系统冻结，GLINK 命令应答仍可处理。系统休眠中收到的 USB 角色通知在控制器恢复后按最后一次请求处理。验证插线恢复时核对启动 ID、USB 枚举、ADB 数据传输和 `/proc/interrupts` 中 dwc3 的增量。遇到 `UCSI read failed` 或 `UCSI write failed` 时先区分报文过短（-90）、固件报错（-5）、传输中服务断开（-104）和超时（-110）。请求发送成功后若等待 GLINK 应答超时，UCSI 会暂停普通传输（-11），给迟到应答留出 250 毫秒。仍无应答时，驱动注销旧端口，用相反方向的请求探测服务，成功后重新注册并读取端口。连续探测失败时每隔 1 秒重试，一轮最多 3 次，随后等待新的 UCSI 通知、原方向应答或服务重连。若一直未恢复，保留 PMIC GLINK 服务状态及首次超时前后的日志。若启动 ID 改变，停止重复插拔，先保存 pstore、上次 PM 阶段和启动日志。FunctionFS 的 adb 端点完成非空传输后提供 2 秒唤醒保护，每 500 ms 检查一次可续期的子进程和 USB 在线状态。空读和闲置 PTY 不续期。无线 ADB 离线不能单独证明系统卡死。

Vermeer 默认内建 `CONFIG_INTERCONNECT_QCOM_BCM_VOTER_VERMEER=y`。`bcm-voter-vermeer` 在 `core_initcall` 阶段先于 `qnoc-sm8550` 注册回调，仅匹配 `xiaomi,vermeer`。内建时使用 `bcm_voter_vermeer.` 前缀，启动后可查看 `/sys/module/bcm_voter_vermeer/parameters/`。四个布尔参数的文件权限为 `0644`。板级启动值见下表。不要在挂起过程中修改，参数变化只影响后续聚合。

| 参数 | 板级启动值 | 作用 |
| --- | --- | --- |
| `vermeer_allow_mc0_idle` | 0 | MC0 空闲时保留最小睡眠投票，合成的投票由 RPMh 单独标记 |
| `vermeer_allow_sn0_idle` | 1 | SN0 无真实睡眠请求时允许归零 |
| `vermeer_allow_sh0_idle` | 1 | SH0 无真实睡眠请求时允许归零 |
| `vermeer_allow_cn0_idle` | 1 | CN0 无真实睡眠请求时允许归零 |

板级默认 `qcom_rpmh.mc_auto=1`。仅在 s2idle 的快速交接或普通 M3 空闲窗口内，RPMh 临时撤销唯一标记的 MC0 合成下限。真实睡眠请求和唤醒投票保留。调试版核对同轮 `K70TCS` 的 mc_drop、mc_rewritten、mc_fault 和 `K70Vote` 的 MC0 sleep，另查 `K70DDRSyncLPM` 与 `K70AOSS` 是否增长。

**拔线待机有热复位风险。** 测试前备好可恢复镜像，验证 Wi-Fi 保活、RTC 闹钟和电源键唤醒。要恢复 MC0 保护，将 board.config 中 `qcom_rpmh.mc_auto` 改为 0，保持 `vermeer_allow_mc0_idle=0`。需要恢复全部保护时再将 SN0、SH0、CN0 三项启动值改为 0。

如改为 `m`，应让 SM8550 互连驱动也按模块加载。先加载 RPMh 和 `icc-bcm-voter`，再加载 `bcm-voter-vermeer.ko`，最后加载 `qnoc-sm8550`。直接加载策略模块时传入 `vermeer_allow_sn0_idle=1 vermeer_allow_sh0_idle=1 vermeer_allow_cn0_idle=1`，不带模块前缀。注册和注销只影响后续提交，不会重放已有投票。为覆盖启动阶段，请保留默认内建组合。

记录 `/sys/power/suspend_stats/` 和 `vermeer-usb-session` 事件计数，熄屏后停止轮询，稍后发起一次有超时的查询。对比启动 ID、唤醒来源和 USB 枚举状态，再测拔线待机。保留 `CONFIG_SERIAL_QCOM_GENI_CONSOLE=y` 以完成 UART 探测及关联驱动的 `sync_state()`。

在主机上运行 `python3 vendor/xiaomi/vermeer/scripts/suspend_residency.py < dmesg.txt`，输入同一次启动保存的内核日志。脚本配对 `K70PM(pre_suspend)` 和 `K70PM(post_suspend)`，沿用高通统计驱动的 19.2 MHz 计数器换算。各域单独统计有效窗口、进入次数、累计休眠毫秒数和按时长加权的驻留率。计数回退、缺失或超出窗口的异常样本会被排除。窗口含准备、恢复和中止尝试，需结合休眠成功计数和唤醒来源判断。驻留率不能直接换算为耗电量。

`suspend_votes.py` 的 `firmware` 行按同轮两次采样的时差计算各域进入频率，`cpu_d4` 是这一轮 CPU 集群 D4 计数增量。AOSD、CXSD 或 DDR 的计数、累计时间和进出时间戳全部不变时标记 `record=unchanged` 和 `rate_hz=unknown`。`last_exit_age_ms` 表示截至第二次采样距记录中最后一次退出的毫秒数，时间戳无效或尚未退出时为 `unknown`。仅凭未变化的记录无法判断硬件驻留率。AOSD 有更新但末次进出不在窗口内、累计时长与窗口或末次驻留不符、计数未增加等情况标记为 `record=unattributed`，保留增量并将频率列为未知。各域计数不能相加推算 Android 唤醒次数。调试版 `K70DSPState` 在 s2idle 平台回调中读取 ADSP 睡眠票（606）与 island（613），恢复后输出。读取失败、计数回退或采样未覆盖机器休眠区间时跳过该项频率。`K70DSPClient` 只列版本 1 的活跃保护域槽，pd 为固件标识低 7 位，无法直接对应 Android 进程。

### CPUCP、DCVS 与内存带宽

在 [soc.config](arch/arm64/configs/vermeer/soc.config) 设置下列选项。更换组合时使用独立的 `OUT_DIR`，重新构建同一 ROM 的三份启动镜像和 AnyKernel3 包。安装包内的 DTB 默认禁用新增总线，板级启动代码根据编译选项启用节点。

| 选项 | 默认值 | 行为 |
| --- | --- | --- |
| `CONFIG_XIAOMI_VERMEER_DCVS` | y | RIMPS 邮箱、SCMI 0x80/0x86/0x87、PMU、memlat 和 DCVS。设为 n 并移除两个可选项可回退到原有 ICC 路径 |
| `CONFIG_XIAOMI_VERMEER_BWMON` | y | 启用原厂 bwmon4/5 时同时禁用两处主线 PMU 节点。保留 `CONFIG_QCOM_ICC_BWMON=y`，两个驱动不会同时绑定同一硬件 |
| `CONFIG_QCOM_DCVS_FP` | y | 实验性 DRV2 快速投票。仅改变 memlat 的 DDR、LLCC 采样路径。L3 用 EPSS，DDRQoS 和 BWMON 保持普通路径 |

默认由主机采样，memlat 对 DDR 和 LLCC 的活动投票通过 FAST_PATH_TCS 写入 MC4 和 SH5。关闭 `CONFIG_QCOM_DCVS_FP` 可回退到 active-only ICC 请求，关闭 `CONFIG_XIAOMI_VERMEER_BWMON` 可回退到主线监控器。Metis 通过自己的 DT 消费者申请 DDR。不要调整 BCM 睡眠下限来处理探测故障。调试版先查看 `vermeer-dcvs:` 中四个 BCM 的地址、单位、宽度、VCD 和 aux。快速模式需要额外槽 7 和独立有效的 MC4、SH5。资源检查失败会阻止快速路径完成初始化，依赖它的 memlat 可能持续等待。此时关闭快速模式重建。

原厂模式检查 `/sys/bus/platform/drivers/qcom-dcvs-bwmon/` 下 DDR 和 LLCC 的设备链接，以及两条 `DCVS bandwidth monitor started`。主线驱动仍使用 `qcom-bwmon`。

在已授权的调试环境中检查以下只读信息。

```sh
dmesg | grep -Ei 'scmi|rimps|cpucp|memlat|pmu|c1dcvs|bwmon|rpmh|vermeer-dcvs'
ls /sys/devices/system/cpu/{c1dcvs,pmu_lib,bus_dcvs}
cat /sys/devices/system/cpu/bus_dcvs/{DDR,LLCC,L3}/{available_frequencies,cur_freq}
cat /sys/kernel/debug/devices_deferred
```

`cur_freq` 表示 DCVS 路径的请求值。对照 `dcvs/qcom_dcvs_update`、`dcvs/memlat_dev_update` 追踪事件和硬件频率驻留统计，分别记录空闲、持续负载和撤载后的变化。用相同亮度、温度、网络和场景对比帧时间、端到端延迟和功耗。拔线重复 s2idle、唤醒与 Wi-Fi 重连，核对 MC0 下限及睡眠前后 RPMh 统计。对照测试可单独关闭快路径。

### Wi-Fi 启动与待机

Vermeer 的 `/cnss` 节点为 Kiwi 提供 RF、BB 两组 PDC 初始化命令和 PMU 引脚映射。启动时检查 CNSS 的 `WLAN PDC sent 13 commands`。这条日志仅确认 QMP 传输完成，不能证明固件已经按表切换电源或撤销 XO 请求。出现 `WLAN PDC command` 错误时保留首个错误序号和返回值。实际待机需分别比较蓝牙开关前后的 AOSD、CXSD、DDR 和无线连接稳定性。

Kiwi 调试版启用 `VERMEER_KIWI_FAST_PM=1`（板级 DRV）或 `VERMEER_KIWI_MODE1=1` 时，RX 投递线程在 WoW 握手期间继续收包，在 HIF 挂起前停止。若挂起失败，按[Kiwi 收包时序](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md#收包线程与总线挂起)区分线程停止失败和队列仍有数据。

| 对照项 | 常规值 | 核对位置 |
| --- | --- | --- |
| Kiwi 调试版 | `VERMEER_KIWI_MODE1=0`、`VERMEER_KIWI_FAST_PM=1` | 构建参数 |
| 快速挂起、普通 M3、L1SS 实验 | `vermeer_wow_fast=Y`、`vermeer_wow_m3=N`、`vermeer_l1ss=Y` | `/sys/module/cnss2/parameters/` |
| RC0 时钟与握手实验 | `keep_mask=0x8`、`keep_clocks=N`、`enable_first=N` | `/sys/module/pcie_qcom_vermeer/parameters/` |
| WMI 诊断 | `vermeer_wow_wmi=N` | `/sys/module/kiwi_v2/parameters/` |

表中为调试版初值。普通版和显式指定 `VERMEER_KIWI_FAST_PM=0` 的调试版沿用 M0 保活。回退时用同一组参数重新生成内核和 WLAN 模块。详见[快速挂起预设](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md#快速挂起预设)。普通版可以没有调试节点。实验结束后核对原始值和本轮启用的跟踪项，不能把构建默认值当作实机读数。

使用默认 DDK 构建。外部 CNSS 和 Kiwi v2 依赖本轮内核，保留内建 cfg80211、mac80211 和 WCN 共享供电，关闭 ath12k。旧覆盖层不含这套模块。默认使用国行固件，其他地区的板文件覆盖方式见[板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)。

仅排查 Kiwi 省电故障时，用独立目录构建模式 1 专用调试包。按第 1 节设置 `ROM`，运行 `./build.sh --debug --sukisu VERMEER_KIWI_MODE1=1 OUT_DIR=out/mode1-v2 ROM_ZIP="$ROM"`。校验沿用该开关。默认值为 0，普通版禁止启用。专用包在 PMO 初始化时覆盖 INI，选择 WoW 指示并走原有事件注册路径。M3 仍默认关闭。不要用热重载 Kiwi 的方式切换模式。

在内核日志查看 `KiwiPwrFail PMO mode=1`，它只确认主机配置。收到 WMI 事件 `0x4015` 时，限速打印原因及按低位到高位排列的四个 32 位投票字。专用包的 `/sys/module/kiwi_v2/parameters/vermeer_pwr_fail_log` 初值为 Y，写 N 只停止事件打印。用 `python3 vendor/xiaomi/vermeer/scripts/decode_kiwi_votes.py < kernel.log` 解码。原因 0 表示协议层阻止休眠，1 表示硬件省电失败，2 至 4 分别表示 CSS、MAC0、MAC1 锁定。模块名以随附固件接口头文件为准，需核对实际固件版本。未见事件不能证明已休眠。

Kiwi 自动恢复时，先看 `Kiwi runtime M3 RDDM collection ret=`，返回 0 表示硬件报告传输完成，另查 devcoredump 发布结果。出现 `Kiwi dump unavailable` 后仍会尝试停止 DMA。依次检查 `Kiwi RDDM WLAN reset returned`、`Kiwi restart PBL verified, DMA enabled`、MHI POWER_ON、FW_READY 和主机重新初始化。复位返回 0 仅表示 PCI 配置和 BAR 已恢复，仍需确认网络与蓝牙连接。此版 CNSS 依赖新增内核符号，必须使用同轮内核与模块。

模式 1 调试版在系统 WoW 启用命令前重发 SoC 参数。检查 `KiwiMode1 pre-wow` 的参数 0x99、值 1 和返回码。成功只说明主机提交成功，固件实际值仍需另行核对。重发失败时返回错误并取消本次 WoW 命令。运行时省电和 WoW 单元测试跳过重发。

模式 1 的 `KiwiMode1 ingress` 在 WMI 分发前限速记录 `0x4015`，`handler=0` 表示查找时没有处理函数，`handler=1` 仅表示查找成功。启用 TWT 支持时，`KiwiMode1 twt` 单独限速记录会话增删、暂停、恢复完成事件及通知的编号，不包含会话内容。二者独立于 WMA 层的 `vermeer_pwr_fail_log`。解码器的 `bitmap-zero` 表示四个投票字均为零，无法据此排除阻止休眠的模块。

先检查 `/sys/module/cnss2`、`/sys/module/kiwi_v2`、`/dev/wlan` 和 wlan0。启动失败时按加载顺序检查模块、固件挂载和第一条 CNSS、QMI、MHI 或 PCIe 报错。HAL 通过控制节点请求 ON，非阻塞请求遇到空闲关机或恢复时可重试。不要重复插入已加载的模块。

同一专用包还打印 `KiwiMode1`。启动时检查 `tx` 中的命令号（单条 `0x4003`、批量 `0x1d01f`）、`param=0x99 value=1` 和返回值。`ret=0` 只表示主机发送接口返回成功。对照 `gate` 的 BMPS/IMPS、`suspend` 的回调与动态掩码、`wake` 的实际请求。`bit33=1` 时 `add=1` 为启用，`add=0` 为清除；`bit33=0` 表示该命令未涉及此位。动态配置只在系统 WoW 路径执行。`rx event=0x13001` 显示唤醒原因，本版固件接口中的原因 46 表示 CHIP_POWER_FAILURE_DETECT。普通原因、低功耗查询与唤醒掩码日志有限速。上述诊断独立于 `vermeer_pwr_fail_log`。

专用包在 `/sys/module/alt_pstore/parameters/` 下提供只读字段。先看 `previous_pm_state`，再对照 `previous_pm_raw`（上次阶段原始字）、`previous_pm_phase`（旧格式标签解析值）、`previous_pm_confirmed`（上次最后读回成功的阶段，0 表示未知）和 `pm_readback_failed`（本次启动以来是否有读回失败）。阶段编号见启动排障段落。仅 `valid` 表示标记、阶段、反码和确认值一致。`unconfirmed` 表示确认值不一致，`markers-zero` 仅表示检查的标记全零，`legacy-or-bad-cookie` 可能来自旧镜像或损坏，`phase-mismatch` 表示反码不一致，`bad-phase` 表示标签或阶段编号无效，`unmapped` 表示未建立映射。第一次从旧版启动不能据此判断复位是否保留内存。即使写后读回成功，也不能保证复位后 DDR 仍保留。

分别测试冷启动、系统设置中重复开关 Wi-Fi、WPA2/WPA3 联网、热点、LFR3 跨 AP 漫游和蓝牙并用。确认漫游后的双向流量、地址和重连情况。拔掉 USB，分别测试未关联、联网无流量和接收消息时的多轮熄屏待机。对照前后启动 ID、`/sys/power/mem_sleep`、`/sys/power/suspend_stats/`、`/proc/interrupts` 的 `vermeer-wlan-wake`、唤醒源及电量。s2idle 成功次数不能单独证明平台已进入最深低功耗状态。

在独立 tracefs 实例内选择 `mono`、启用 `options/record-tgid`，采集 `alarmtimer` 组、`power:suspend_resume` 和 IRQ 21 的 `irq:irq_handler_entry`。用 `python3 vendor/xiaomi/vermeer/scripts/decode_kiwi_rtc.py trace` 对照挂起选中和实际到期的闹钟，输出设置线程及 TGID。设置者可能是代应用调度的系统服务。时间不匹配、开始记录缺失或多个闹钟同刻触发时不作唯一归属。无需打开 WoW M3。

开启既有 WMI 跟踪后，`wlan:vermeer_wmi` 的 `htc_nack` 在 result 中记录 HTC 元数据原因码（0 未知，7 漫游），`wow_request` 和 `wow_reject` 用 id 标明挂起类型，base 为 flags。`wake_reason` 和 `roam_event` 的 result 是原因码，前者 base、后者 id 为 vdev。`fw_wow` 的 id 对应固件字典，base 是固件原始时间字段之和。仅解析已验证格式的线性前缀，须核对同版 data20.msc，缺少事件不能排除持锁。用同一跟踪时钟比较 MHI、CE、WMI 及 IRQ，勿跨 printk 和 ftrace 直接相减。

调试版可按 [链路失联与独立恢复](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md#v9-链路失联与独立恢复) 检查 RC0 时钟交接、DMA 隔离、共享供电和 timerfd 释放。

调试版通过 [休眠诊断说明](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md#v8-休眠诊断) 关联 timerfd 唤醒、WLAN 挂起拒绝、LPASS 命令和固件清醒计数。跟踪事件默认关闭。

RC0 的 LPASS 交接若无法确认远端已退出，即使本地时钟恢复也会保持访问阻断。请保留首个 DRV 报错和回滚结果，不要反复触发休眠。调试版通过 CNSS 参数 `vermeer_wow_fast` 单独选择 [系统 WoW 快速挂起](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md)，调试版默认开启。它与 `vermeer_wow_m3` 同时开启时拒绝本轮 RC0 系统挂起。按 `KiwiFast` 后的轮次关联各阶段，出现负返回值时核对最早的失败与回滚。 调试参数 `/sys/module/pcie_qcom_vermeer/parameters/enable_first` 默认关闭。与快速挂起同时开启时仅验证 ENABLE/DISABLE，每轮主动中止休眠，详见上述快速挂起说明。

默认调试版 RC0 的 `keep_mask` 为 8，只保留 PIPE，兼容开关 `keep_clocks` 在常规构建默认 N。只供 Fast WoW 对照实验。调试版可读 `/sys/kernel/debug/qcom_stats/vermeer_sleep` 核对 AOP 统计表。参见[逐路时钟与深睡诊断](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md#v11-逐路时钟与深睡诊断)。

调试版可通过 `/sys/module/cnss2/parameters/vermeer_l1ss` 独立请求 WLAN ASPM L1.1 和 L1.2，默认调试版开启。单独验证 L1SS 时先保持普通 M3、Fast Suspend 和 enable_first 关闭，按 [L1SS 实验说明](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md#v7-的独立-aspm-l1ss-实验) 检查 KiwiL1 和两端读回。

RC0 系统 WoW 默认跳过 MHI M3。仅调试版提供 `/sys/module/cnss2/parameters/` 下的 root 实验开关。普通 M3 实验前先关闭快速挂起。`vermeer_wow_m3=Y` 允许系统挂起尝试 M3，仍尊重驱动的禁止省电投票。`vermeer_wow_delay=Y` 在成功退出 M3 后、恢复 WLAN 主机驱动前等待 450 ms，会增加唤醒延迟。实验存在固件崩溃和 Wi-Fi 失联风险。拔线熄屏前记录启动 ID、挂起统计和 dmesg，恢复后立即采集并将两项写回 N。按日志顺序对照 `WoW M3 resumed`、`WoW host resume`、主机唤醒指示与 RDDM。没有第一条标记时不能认定延迟实验已执行。

调试版 Kiwi 的 `/sys/module/kiwi_v2/parameters/vermeer_wow_ce` 默认关闭，仅 root 可写。设为 Y 后，系统 WoW 恢复时会在发送唤醒命令前和等待期间采样 DMA 共享内存，结束后输出 `KiwiCE`，采集完写回 N。`tx`、`buf`、`status` 分别是 CE3 发送、CE2 缓冲区、CE2 完成环的 HP/TP。长度来自下一个完成描述符，4294967295 表示读取时消费指针发生变化。指针可能滞后，需配合中断跟踪判断。采样使用单调时钟，不能直接与 dmesg 绝对时间相减。

同目录下的 `vermeer_wow_wmi` 和 tracefs 事件 `wlan:vermeer_wmi` 均默认关闭。仅在调试版同时开启两者后采集。使用独立 tracefs 实例和 `mono` 时钟，结合 `wlan:hif_hist_event`、`irq:irq_handler_entry` 和 `mhi_host:mhi_intvec_states` 对齐。结束时先关闭模块参数，停止跟踪并保存记录，最后删除自己的实例。关闭参数前已经入队的命令仍可能留下后续事件。

按 `seq` 关联 WMI 发送记录。`runtime` 和 `submit` 区分提交时是否正在运行时电源切换，`credit_wait` 表示额度不足，`ce3` 和 `return` 在 Kiwi 主控制端点调用 HIF 前后记录。`result` 仅在 `return` 表示 HIF 返回值，成功仍需核对 CE 完成和固件回复。`rx` 为接收事件，`diag` 的 `base` 是已识别诊断包头的候选计数，`unknown` 表示包头不匹配。该计数尚未校准，不能直接当作断言时间。

排查 M3 时，先记录 `/sys/module/pcie_qcom_vermeer/parameters/{auto_handoff,once}`。仅在 once 为 0 时临时将 auto_handoff 设为 N 可排除自动 DRV 交接，采集后恢复原值。CNSS 的 `vermeer_wow_probe=Y` 在系统恢复的 RC0 受保护访问窗口中记录设备与主机的执行环境和 MHI 状态。配合 `vermeer_wow_hold=Y` 可在 L1 退出后、请求 M0 前保持 450 ms 并复读，期间保持总线和 MHI PM 互斥锁，关闭 BAR 访问窗口。两个延迟同时启用会额外等待约 900 ms，仅用于短时诊断。设备 EE 2 为 AMSS、3 为 RDDM，状态 0x5 为 M3、0x2 为 M0、0xff 为 SYS_ERR。首次采样已在 L1 退出之后，不能据此还原睡眠期间的固件线程状态。

启用采样后，`vermeer_wow_l1_hold=Y` 将成功恢复 M0 后的 `vermeer_pcie_mhi_end()` 推迟约 900 ms。先保持 `vermeer_wow_vote=N`，比较 WAKE#、RDDM 与 `WoW calling L1 restore` 的顺序。该标记只表示即将调用恢复函数，不能证明链路实际进入了 L1。再单独设 `vermeer_wow_vote=Y` 可在 M3 时预留一份 MHI 唤醒引用，恢复成功后约 450 ms 归还，失败时立即归还。用 `WoW L1 hold start`、`WoW L1 midpoint` 的 refs 和 wake 核对。全部延迟开启会额外等待约 1.8 秒，测试结束将 CNSS 实验开关全部写回 N。

在采样模式下，`vermeer_wow_db=Y` 记录请求 M0 前至调用 L1 恢复前的门铃顺序。若未开启 L1 延迟，采集窗口会在恢复 M0 后立即结束。`WoW DB mapped=1/1` 表示初始化时取得两个门铃基址。W+ 和 W- 为唤醒门铃置位与清零，En 为事件环，Cn 为通道，CMD 为命令环。最多保留前 32 次低字写入，超出时显示省略号。记录仅能证明主机发起写入，无法证明设备已经消费。

若无法休眠，先核对 last_failed_dev、last_failed_step、未完成的 MHI 请求和 WAKE# 中断增量。若恢复后 Wi-Fi 失联，查找 PCIe SError、Timeout、MHI、SMMU、PM 失败及看门狗记录。若复位，保留 pstore 和启动原因，停止反复复现。

### WALT 调频与选核

默认 governor 为 `walt`，通过 `android_rvh_update_rq_clock_pelt` 获取时钟增量，使用 20 ms 窗口。检查 `/sys/devices/system/cpu/cpufreq/policy*/scaling_governor` 和对应 `walt/` 参数。`walt/target_load_thresh` 默认按当前簇归一化容量的 75% 向下取整，读取时显示生效值。写入 0–1024 使用指定的绝对阈值，写入 `-1` 恢复自动计算。任务负载使用 `task_struct.android_oem_data1[4]`、`[5]`，其他模块要避开这两个槽位。

`/proc/sys/walt/sched_upmigrate` 默认 `95 95`，`sched_downmigrate` 默认 `85 85`，依次对应小核到中核、中核到超大核两条边界。每次写入两个 1–100 的百分数，各边界降簇值不得高于升簇值。启用 WALT 唤醒选核时，候选簇低于原簇使用降簇值，其他情况使用升簇值。达到对应容量百分比时，WALT 提示该簇容量不足。PELT、uclamp、亲和性与 EAS 能耗判断仍参与选核。超大核沿用原容量规则。该接口不控制周期负载均衡。

| `/proc/sys/kernel/` 下的参数 | 默认值 | 作用 |
| --- | --- | --- |
| `sched_walt_wakeup` | 1 | 用近期任务负载辅助 EAS 唤醒选核，关闭后仍保留 WALT 调频 |
| `sched_walt_history` | 0 | 有近期负载时额外参考五个已完成窗口的平均值 |
| `sched_walt_hysteresis` | 0 | 非同步唤醒时，根据原核空闲状态、容量和节能预算决定是否延迟降簇 |
| `sched_walt_margin` | 16 | 取值 0–64，以原核增量能耗的 1/256 为单位，默认 6.25% |
| `sched_walt_adaptive` | 0 | 按任务需求和容量压力调整预算，最大系数 64 |

用 `sched:sched_walt_downshift` 的 `pid`、`prev`、`candidate`、`demand`、`capacity` 和原因判断选核过程。只有 `keep` 表示保留原核，最终执行位置结合 `sched_switch` 核对。比较功耗和帧时间时保持工作负载和温度接近。

## 7. 维护与参考

每次修改先读 [AGENTS.md](AGENTS.md)。Claude Code、Gemini CLI、GitHub Copilot、Cursor 和 Windsurf 的仓库入口都指向同一份规则。[GitHub Actions](.github/workflows/vermeer.yml) 在推送和拉取请求时运行主机检查。第三方工具是否加载规则取决于客户端及其设置，自动检查只能验证可观测的约束。

板级代码参考小米 `bsp-vermeer-t-oss` 分支，按固定提交查阅 [内核](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/tree/53ef33eacdc4f7ac737451e4cfc91963d59e3956)、[设备树](https://github.com/MiCode/kernel_devicetree/tree/70784878a0ed127508c70e2df5f56ea4b16c7a33)、[相机](https://github.com/MiCode/vendor_qcom_opensource_camera-kernel/tree/122e0ebf01bf3cbc29c9e06f0a980a9eb6f70e0e)、[音频](https://github.com/MiCode/vendor_qcom_opensource_audio-kernel/tree/47198985a9dababcc8365772cddbc5fcfdd6b63e)和 [WLAN](https://github.com/MiCode/vendor_qcom_opensource_wlan/tree/2edfe76d29405039f4e441a5607ecc50b721cbdf)。这些仓库用于查证硬件与厂商接口。本项目的工具链、Kconfig 和 ABI 以当前 6.18 ACK 为准。
