# Redmi K70（Vermeer）Android 17 内核

[English](README.md) · [维护规则](AGENTS.md) · [变更历史](HISTORY.zh-CN.md) · [外部模块与 HAL](vendor/xiaomi/vermeer/README.zh-CN.md) · [板级配置](arch/arm64/configs/vermeer/) · [平台驱动](drivers/platform/xiaomi/vermeer/)

本项目将 Redmi K70 的 SM8550（Kalama）平台适配移植到 [Android Common Kernel 6.18.70](https://android.googlesource.com/kernel/common/+/8591b9b10dc02509971fa67932853ada7342e29a)。主要验证输入为国行官方全量 OTA `OS4.0.2.0.XNKCNXM`。内核采用 4 KiB 页面，Android 17 KMI 代数为 6。

**使用前请核对 ROM、目标槽和三份启动镜像的来源。** 编译及镜像校验无法确认实机启动、解密或 OTA 合并结果。请按第 6 节逐项验证。

## 1. 从官方全量 OTA 构建

在 Linux 或 WSL 的 Linux 文件系统中操作，路径避免空格。ZIP 可以位于 Windows 挂载盘。源码、临时目录和 `OUT_DIR` 需要支持符号链接、可执行位、文件属主和 SELinux 扩展属性。普通构建和离线校验不会连接手机。

- 安装 GNU Make、Git、主机 C 编译器、`bc`、`bison`、`flex`、OpenSSL 与 ELF 开发库、`pahole`、`dtc`、`libfdt.so.1`、`lz4` 和 `kmod`。内核通用依赖见 [Linux 构建要求](Documentation/process/changes.rst)。
- 官方全量 OTA 需要 Python 3.11 或更新版本。线刷 ZIP 需要带 `compression.zstd` 的 Python 3.14 或更新版本。打包与验证依赖 [EROFS 工具](tools/erofs/README.md)。
- [工具链配置](vendor/xiaomi/vermeer/build/toolchain.mk) 通过 `build.config.constants` 读取 [ACK 版本定义](bazel/constants.scl)。优先使用 `$HOME/toolchains/clang-r596125/bin`，本次验证使用 Android Clang 22.0.2。可指定 `TOOLCHAIN_ROOT`。若找不到受支持的 Clang，构建会尝试从 AOSP 下载。缺少 EROFS 工具时可能调用 `apt-get`。

在仓库根目录执行。示例显式指定构建号 `v1`，不同 ROM、构建号和调试模式使用独立输出目录。

```bash
ROM=/mnt/d/Download/vermeer-ota_full-OS4.0.2.0.XNKCNXM-user-17.0-089177a947.zip
OUT=out/os402-v1
args=(ROM_ZIP="$ROM" OUT_DIR="$OUT" KBUILD_BUILD_VERSION=v1)
make -f build.mk check-vermeer
make -f build.mk -j"$(nproc)" "${args[@]}"
make -f build.mk "${args[@]}" verify-boot verify-modules
make -f build.mk -j"$(nproc)" OUT_DIR="$OUT" check-board-off
(cd "$OUT" && sha256sum boot.img vendor_boot.img init_boot.img)
```

[build.mk](build.mk) 是设备入口。根 `Makefile` 保持 ACK 的 Kbuild 行为。`./build.sh "${args[@]}"` 可替代完整构建命令，默认把日志写入 `build.log`，可设置 `BUILD_LOG` 和 `JOBS`。

普通版和调试版默认使用 Clang ThinLTO（`LTO=thin`），实机启动待验证。需要关闭时使用 `./build.sh --release LTO=none OUT_DIR=out/release-none ROM_ZIP="$ROM"`，校验时沿用这些参数。两种模式使用独立输出目录，分别重建内核、模块和三份启动镜像。ThinLTO 会让模块符号版本工具从 `gendwarfksyms` 切换为 `genksyms`，不要混用两轮的模块或覆盖层。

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

OS4.0.2.0.XNKCNXM 全量 OTA 首次构建或复用旧缓存时会临时解出 `odm.img`（额外约 2.1 GiB），缓存原厂 `libarcsoft_qnnhtp.so` 和 `mivivendorstreamconfig.json` 用于[后置 HDR 兼容处理](vendor/xiaomi/vermeer/README.zh-CN.md)。手动构建时将同版 `odm.img` 或从该镜像提取的这两个原始文件放到 `vendor.img` 同目录。缺少输入时构建会提示并跳过对应的修复。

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
- `verify-boot` 回读两份首阶段 fstab 并与原厂挂载策略逐字节比对。首阶段移除 `/metadata`、`/data` 和 `qmcs` 的 `formattable`。第二阶段沿用匹配的 F2FS 加密、密钥目录和 `inlinecrypt` 策略。默认 `ALLOW_USERDATA_FORMAT=0`。手工开启格式化选项可能导致挂载失败时丢失全部数据，且会随镜像持续生效。
- Skyward Recovery 通过 `enable_touch_raw` 写入 `0` 选择 Goodix 已使用的直接坐标上报模式，驱动拒绝开启原始帧。`msm_drm.dsi_display0` 只读参数保留引导程序传入的面板名。`verify-boot` 检查 N11 面板在 `/soc/qcom,mdss_mdp@ae00000/` 下的原厂路径和背光上限。
- [首屏](drivers/platform/xiaomi/vermeer/bootscreen.c) 显示内核版本和最近 44 条日志摘要。蓝、绿、黄、红分别表示信息、就绪、警告和错误。启动画面在用户空间接管显示、挂起或满 30 秒后停止更新。关机日志需要 init 关机标记和可用的显示设备，最多刷新 15 秒。
- 首屏黑屏时，对照调试版日志中的 `K70DISP: N11`，检查复位、点亮命令和首次亮度更新。分别观察冷启动、热重启和进入 Recovery 的首帧及画面交接。
- [storage.c](drivers/platform/xiaomi/vermeer/storage.c) 在验证 vendor fstab 前保护 `userdata`，Android 通过校验并解除 `userdata` 写保护后，允许向 `misc` 起点写入单段 4 KiB 的 `boot-recovery` 消息。普通进入 Recovery 可不带参数。系统恢复出厂设置可在 `recovery\n` 后指定 `--wipe_data`、`--format_data` 或 `--prompt_and_wipe_data` 之一，可附带原因、语言、关机和保留 memtag 模式选项。仍拒绝混合清除命令、更新参数及非零 A/B 尾部。若初始 ramdisk 同时包含可执行的 `/system/bin/recovery` 和常规文件 `/system/etc/recovery.fstab`（路径不经过符号链接），允许 Recovery 从 `misc` 分区起点写入最多 4 KiB，以便 Skyward 同步启动控制消息（BCB）。整盘路径仍受保护。实机仍需检查 Boot Control 成功标记、恢复流程和加密数据读写。

### Skyward 0.3.0-onyx.1

分离镜像的 `vendor_boot` 在覆盖层旁携带 [Recovery 服务配置](vendor/xiaomi/vermeer/recovery/)。内核在初始 ramdisk 中识别 Recovery 并核对 `/skyward/device.toml` 的 SHA-256。匹配后在内存中提供 init 规则与 KeyMint VINTF 声明，原有 Recovery 分区保持不变。更换 Skyward 版本时需重新核对配置、启动顺序和依赖。

- Skyward 挂载系统、厂商分区及 VNDK v33 后，`pd-mapper` 为电池驱动提供服务发现，`qseecomd` 注册监听器。`vendor.sys.listeners.registered=true` 后启动 KeyMint。依赖文件最多等待 20 秒。可用 `getprop init.svc.vermeer-keymint` 查看进程状态。在 Skyward 打开「解密」页，按原有流程验证凭据。服务注册成功并不保证数据已挂载。
- Recovery 从只读 EROFS 获取 WCN7850 固件，在内存中的设备配置里跳过旧版 Goodix 和 WLAN 模块及 CNSS 写入。Wi-Fi 使用内建 ath12k 和 Skyward 自带的 supplicant 启动流程。
- ZIP 安装完成后，用 Skyward CLI 的 `slot` 核对下次启动槽。查询失败时检查 `getprop hwservicemanager.ready` 和 `getprop init.svc.vermeer-boot-hal`。不要按当前槽推断回刷目标。Boot HAL 仅在独立挂载空间内释放挂载，不自动刷写分区。
- 在匹配的 Skyward 中，[OTA 脚本](vendor/xiaomi/vermeer/recovery/vermeer-ota.sh) 在更新引擎成功退出后、Skyward 回刷前，核对本次安装计划的源槽、目标槽和分区名，仅恢复目标槽 `recovery`、`boot`、`init_boot`、`vendor_boot` 的读写状态。只读标志的变更仅在本次 Recovery 会话内有效。可在 `/skyward/run/update_engine.log` 搜索 `writable on _a` 或 `writable on _b`。若缺少记录，检查更新引擎版本、安装计划和 `blockdev --getro` 读数。该脚本不改变 Android 系统更新流程。
- 安装失败时先查 `/skyward/run/recovery.log`，再查 `/skyward/run/update_engine.log` 的首个错误。遇到 `Device or resource busy`，检查服务的 `/proc/<pid>/maps`、`mountinfo` 和 `/sys/block/loop*/loop/backing_file`。VNDK v33 的内存副本约占 55 MiB，确认 Boot HAL 未保留指向 `/mnt/system_ext` 的旧 APEX。不要强制卸载。
- 若安装 ZIP 时出现 `remove device-mapper device system_dlkm_a` 或 `system_dlkm_b` 报忙，用 `/sys/block/dm-*/dm/name` 确认映射，再按设备号查看各进程的 `mountinfo`。Boot HAL 在独立挂载空间释放从 Skyward 继承的逻辑分区挂载，保留主挂载空间和 `/data`。不要强制删除映射。
- 若重新挂载 `/metadata` 报 `Device or resource busy`，检查 Boot HAL 的 `/proc/<pid>/mountinfo` 是否仍保留只读 F2FS 挂载。Boot HAL 启动前仅在其独立挂载空间释放 `/metadata`，不改变 Skyward 的挂载或共享分区的读写标志。
- 遇到 `Engine(7)`，若前面有 `Can't open COW device`，核对映射的主次设备号和内核日志中的 `Vermeer: timed out waiting for`。检查快照和合并状态，不要手删快照或切到安装未完成的槽。合并状态写入仅限 `misc` 偏移 32 KiB 处经校验的单个 4 KiB 块。
- 若 `Engine(5)` 前出现 `Failed to switch xbl boot partition`，检查目标 XBL 所在磁盘的 `/sys/block/<磁盘>/device/scsi_generic`、对应的 `/dev/sg*` 和 `/dev/ufs-bsg*`。写入进度达到 100% 后仍需确认安装结果和下次启动槽。
- Skyward 自行挂载 vendor，无法触发 Android 首阶段的 fstab 校验回调。内核在用户空间启动前同时核对设备配置和 `/system/etc/recovery.fstab` 的 SHA-256。两者匹配才允许通过 `userdata` 分区节点写入和丢弃块，保留整盘写保护，避免 F2FS 挂载后因写回失败停止。已验证的 Skyward 可从菜单手动清除数据，系统下发的命令由 Recovery 解析执行。**执行清除可能永久删除 A/B 共用数据。** 挂载失败时仍不会自动格式化。若出现 `unknown Skyward fstab`，请停止对数据分区的操作。
- Skyward 保留 N11 原生 120 Hz 扫描。检测到 Skyward 配置文件时，N11 四通道命令模式使用原厂 DTBO 条目 53 的 `timing@1` 链路参数。调试版可在 `K70DISP` 日志中核对每通道 1.2 Gbit/s 和 PHY 时序 `[00 27 0a 0a 1b 25 0a 0b 0a 02 04 00 20 0f]`。对静止画面闪线的影响尚待实机确认。
- `CONFIG_RTC_DRV_PM8XXX=y` 配合 PMK8550 的 `rtc@6100` 提供 `/sys/class/rtc/rtc0/since_epoch`。Skyward 可读取硬件计数并结合 `persist` 上的 `time/ats_2` 偏移校时。设备树不启用 `allow-set-time`。验证时比较 `date +%s` 与可信时钟，硬件计数与校正后的系统时间可能不同。 若偏移已过期，即使 `rtc0` 注册成功也可能显示错误日期。可用 `since_epoch`（秒）加 `ats_2`（小端 64 位毫秒偏移）除以 1000 后的值复核。安装包不会修改 `persist` 或 `/data/vendor/time`。
- N11 驱动在探测到 `/skyward/device.toml` 时使用初始亮度 200，减小启动时与界面亮度的差值。其他环境仍为 2048。

## 4. 调试权限和开机日志

构建目标不会自动启用 Root。以下设备命令需要已授权的 ADB 连接。Linux 默认使用 `adb`，WSL 使用 Windows 工具时传 `ADB=adb.exe`，多设备可用 `ADB='adb -s SERIAL'`。

```bash
make -f build.mk debug-status ADB=adb.exe
make -f build.mk debug-report ADB=adb.exe
```

`debug-status` 显示系统类型、`ro.debuggable`、ADB UID 和 `su` 位置。`debug-report` 读取内核版本、槽位、完成标记、可见挂载点和部分固件/GPU 消息。权限受限或没有诊断节点时，挂载信息来自 `/proc/mounts`。

排查 qcrosvm 时，分别核对管理服务 `qvirtmgr`、当前权限下的进程可见性 `qcrosvm` 和本次启动的 `guest_boot`。调试版在权限允许时读取一次 `/sys/kernel/load_guestvm_cpusys_vm/boot_status`。没有节点或无权读取时显示 `unavailable`，不会主动提权。管理服务运行不代表来宾已启动，`start_accepted` 仅表示启动请求已获接受。若显示 `auth_validation_failed`，说明 RM 在镜像认证时返回校验错误 8。用 `rpc`、`rm_error` 核对启动失败，用 `cleanup_rpc`、`cleanup_error` 单独核对清理结果。交接前的 `readback=match` 不能证明认证通过。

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
args=(ROM_ZIP="$ROM" OUT_DIR=out/os402-debug KBUILD_BUILD_VERSION=v1 VERMEER_DEBUG=1 VERMEER_BOOT_LOG=1)
make -f build.mk -j"$(nproc)" "${args[@]}"
make -f build.mk "${args[@]}" verify-boot verify-modules
```

- `VERMEER_DEBUG=1` 提供 `/sys/kernel/vermeer_debug/`。`mounts` 记录预设挂载点的尝试次数、失败次数、最后返回码和时间，重启即丢失。`firmware` 显示就绪标志。`capture` 默认开启，有 `CAP_SYS_ADMIN` 和系统授权时可暂停或继续统计。
- `VERMEER_BOOT_LOG=1` 仅适用于拆分版。PID 1 成功读写挂载 F2FS `/metadata` 后，尝试以 `0600` 独占创建 `/metadata/vermeer-boot-v3.log`，已有文件不覆盖。筛选记录最长约 60 秒、最多 1 MiB。前 60 秒对 PID 1 的 `/dev/kmsg` 默认限流有诊断例外，显式禁用仍生效。
- 默认调试版同时使用 `VERMEER_KASAN=1`（`GKI_DDK_COMPAT=1` 时把内置命令行从 `kasan=off` 改为 `kasan=on kasan.mode=sync`），并在 [board.config](arch/arm64/configs/vermeer/board.config) 显式开启 `CONFIG_DEBUG_INFO`、`CONFIG_DEBUG_INFO_DWARF5`、`CONFIG_KALLSYMS`、`CONFIG_KALLSYMS_ALL`、`CONFIG_MAGIC_SYSRQ`、`CONFIG_PSTORE`、`CONFIG_PSTORE_RAM`、`CONFIG_PSTORE_CONSOLE`、`CONFIG_PSTORE_PMSG`、`CONFIG_DEBUG_KERNEL`、`CONFIG_FRAME_POINTER` 和 `CONFIG_STACKTRACE`。普通版关闭 `VERMEER_KASAN` 和两项诊断，但保留静态调试信息配置。
- `CONFIG_CMDLINE` 在 arm64 上先于 ABL 传入的 chosen `bootargs` 拼接，而原厂 ABL 参数尾部带 `kasan=off`，会自动覆盖内置的 `kasan=on kasan.mode=sync`。[boot.c](drivers/platform/xiaomi/vermeer/boot.c) 的 `vermeer_filter_bootargs()` 在合并 ABL 参数时过滤全部 `kasan=` / `kasan.*` 令牌，使 KASAN 开关只由内置命令行决定（默认 debug 为 `kasan=on kasan.mode=sync`，普通版为 `kasan=off`）。
- `CONFIG_XIAOMI_VERMEER_ALT_PSTORE=y`（默认开启）在 pstore/ramoops 不可用时把 panic 日志写入文件：成功读写挂载 F2FS `/data`（本平台由 `vold` 挂载）或 `/metadata`（由 PID 1 挂载）后，以挂载进程凭据在 `/data/unencrypted` 和 `/metadata` 下各选择一个槽位并预打开（文件名 `kmsg_panic_1.txt` 到 `kmsg_panic_10.txt`，`0644`，不截断已有文件）；`/data` 槽位放在 `/data/unencrypted` 是因为设备 SELinux 策略不允许在 `/data` 根目录（`system_data_root_file`）创建普通文件。每次挂载按“已有 0 字节空占位文件 → 编号最小的缺失槽位 → 修改时间最早的槽位”选择，块目标文件系统最多保留 10 份 panic 日志，第 11 次覆盖最旧一份；选中槽位保持旧内容直到下次 panic 写入并刷新 mtime。进入 `panic()` 且尚未调用 `panic_other_cpus_shutdown()` 停其他 CPU 前，仅当处于普通任务上下文时，把 `kmsg_dump_get_buffer` 取出的最新日志复制到 256 KiB 静态缓冲区，临时恢复抢占与本地中断并切换为挂载时保存的凭据（没有保存时用 PID 1 凭据），从偏移 0 覆盖写入、按新长度截断并 `vfs_fsync`；`/data` 失败时回退 `/metadata` 同名槽位，文件被删除时按 PID 1 根目录现场重建同一槽位路径。每份槽位日志保留到被轮转覆盖为止。Panic 来自硬中断/NMI 或持锁原子上下文、发生在 VFS/存储路径或早期挂载前时不会转储。使用 Magic SysRq 的 crash 功能（`CONFIG_MAGIC_SYSRQ=y`）触发 panic，内核命令行 `panic=35` 会在 35 秒后自动重启。
- 调试 UART 保持注册以便 `sync_state()` 完成并输出 Oops/panic 日志：内核命令行使用 `console=ttyMSM0,115200n8 earlycon`（不再追加 `console=ttynull`），[board.config](arch/arm64/configs/vermeer/board.config) 显式开启 `CONFIG_SERIAL_QCOM_GENI`、`CONFIG_SERIAL_QCOM_GENI_CONSOLE` 和 `CONFIG_SERIAL_EARLYCON`。调试 UART 对应设备树 `serial0`（`/soc/geniqup@ac0000/serial@a9c000`，`qcom,geni-debug-uart`），115200 8N1；早期日志由 earlycon 输出，`ttyMSM0` 接管后保留 ABL 传入的 `qcom_geni_serial.con_enabled=0`，跳过常规运行期同步串口输出以免在禁中断下拖慢系统和触发 RCU/输入超时，Oops 与 panic 仍会同步输出到该串口。
- 停在 Redmi 标志时，滚动日志尚未显示，无法仅凭画面确定内核是否已启动。对比同一 ROM、源码和调试选项下的 `LTO=thin` 与 `LTO=none`，优先保留可读取的 `/sys/fs/pstore/console-ramoops-*` 和 `dmesg-ramoops-*`。
- 首屏重启时先核对三份镜像来源、启动间隔和可见的 pstore 记录，再检查日志中的 init、fstab、AVB、F2FS 和固件错误。只有在具备读取权限时才收集受限日志，分享前脱敏。失败早于 `/metadata` 挂载或突然掉电时，文件可能缺失或不完整。

## 5. 配置与板级代码如何组织

### Droidspaces 6.18

默认 Vermeer 配置包含 Droidspaces 在 GKI 6.18 上所需的 IPC、PID 命名空间、IPv6 NAT、macvlan、用户命名空间、iptables 集合和 tmpfs ACL 选项，见 `arch/arm64/configs/vermeer/droidspace.config`。`CONFIG_CFS_BANDWIDTH` 与 `CONFIG_CGROUP_PIDS` 已由 GKI 基线提供，因此保留 CPU 和进程限制能力。`include/linux/sched.h` 将 SysV IPC 任务字段放入 Android kABI 预留区，避免启用 `CONFIG_SYSVIPC` 与 `CONFIG_POSIX_MQUEUE` 后改变厂商模块布局。

此支持只覆盖内核能力和 ABI 兼容性。完整镜像仍需按本指南使用同一 ROM 构建并运行 `verify-boot`、`verify-modules`。刷入后在 Droidspaces 的「设置 → 要求 → 检查要求」确认运行时探测结果。未进行实机刷写或容器启动回归，不能据此证明网络隔离、挂载和发行版用户空间均已工作。

[基线检查](vendor/xiaomi/vermeer/scripts/check_tree.py) 接受 ACK 6.18.70 原始提交或本仓库的压缩快照提交。两者必须匹配同一个固定源码树，所选提交必须是当前分支的祖先。浅克隆缺少基线时先补全当前分支历史。发布分支可直接使用以下命令查看差异，包含本地修改。

```bash
make -f build.mk check-vermeer
ACK=5286e61c8c8e87c6ba1116c7b70bfe55185b71e4
git diff --stat "$ACK" -- arch/arm64/configs drivers/platform/xiaomi vendor/xiaomi/vermeer
```

[config.mk](vendor/xiaomi/vermeer/build/config.mk) 从原版 [gki_defconfig](arch/arm64/configs/gki_defconfig) 开始，只合并下表列出的 [九个片段](arch/arm64/configs/vermeer/)。[config.py](vendor/xiaomi/vermeer/scripts/config.py) 拒绝片段间的重复设置，并检查 `olddefconfig` 是否兑现请求。排查时比较 `OUT_DIR/vermeer.requested` 与 `OUT_DIR/.config`。调试、启动布局和 DDK 参数由构建模式决定。

| 片段 | 负责的配置 |
| --- | --- |
| `board.config` | 平台总开关、LTO、命令行、GENI 串口、故障处理和版本基础值 |
| `soc.config` | SM8550 时钟、SMMU、互连、远端处理器和 GLINK |
| `power.config` | PMIC、电池、充电、热控、Mi Thermal、RPMh、WALT |
| `storage.config` | UFS、Boot Control 所需的 SCSI 通用字符设备、HWKM、SMCInvoke、MiMD 所用的内存 cgroup v1、zram 和承载 EROFS 的 32 MiB RAM 盘 |
| `connectivity.config` | PCIe、WCN7850、ath12k、蓝牙和 NFC |
| `usb.config` | USB PHY、UCSI、RNDIS 和 USB 网卡 |
| `input.config` | Goodix 触控和指纹、按键、红外发射和触觉反馈 |
| `audio.config` | LPASS、SoundWire、WCD938x、AW88261 和声卡 |
| `media.config` | DRM、N11 面板、GPU、DMA-BUF、CAMSS 和相机传感器 |

设备专用选项集中在 [平台 Kconfig](drivers/platform/xiaomi/vermeer/Kconfig)。电池和 NFC 各有独立开关。C 版 ashmem 与 WALT 受板级配置约束。默认 `GKI_DDK_COMPAT=1` 使用 `6.18.70-android17-6-4k-vermeer-<构建号>`，编译开启硬件标签 KASAN 和 KCFI 整数归一化；运行时 KASAN 由构建模式决定，默认调试版内置命令行附加 `kasan=on kasan.mode=sync`，普通版附加 `kasan=off`，ABL 传入的 `kasan=*` 参数会被 `boot.c` 过滤。默认 `LOG_BUF_SHIFT=21`，增大日志环可能超出 boot 大小限制。`GKI_DDK_COMPAT=0` 沿用旧覆盖层和历史版本后缀，跳过发布模块重建，不能用于验证本轮 15 个模块的兼容性。

| 关键路径 | 接口与维护约束 |
| --- | --- |
| [boot.c](drivers/platform/xiaomi/vermeer/boot.c) | 在扫描 FDT 前通过 `arm64_override_fdt()` 弱符号合并 ABL 参数，保留低地址 DMA 和启动所需内存信息，并过滤冲突的 ABL DMA、KASAN 和性能 governor 参数（保留 `qcom_geni_serial.con_enabled=0`） |
| [VFS 接口](fs/vermeer_mount.c) 和 [mount.c](drivers/platform/xiaomi/vermeer/mount.c) | `do_mount()` 返回后同步执行板级回调。回调可能再次挂载，需要在挂载锁外运行。覆盖层在切根前打开，随后复制到 `ram15` |
| [pwrctrl.c](drivers/platform/xiaomi/vermeer/pwrctrl.c) 和 [wifi.c](drivers/platform/xiaomi/vermeer/wifi.c) | 控制器 `post_init` 配合延迟探测，协调 WLAN 上电。WCN7850 支持双 STA、派生接口地址和断连、密钥更新唤醒 |
| [suspend.c](drivers/platform/xiaomi/vermeer/suspend.c) 和 [clock.c](drivers/platform/xiaomi/vermeer/clock.c) | `power:suspend_resume` 标记每次 s2idle 的 MC0 窗口，平台回调采样 XO 和 DSP。时钟锁内只复制快照，`incomplete` 表示采样不完整 |
| [compat.c](drivers/platform/xiaomi/vermeer/compat.c) | 兼容旧 `netmgrd` 的内核版本识别，防止其跳过 rmnet 初始化。其他进程仍读取正常版本 |
| [bootlog.c](drivers/platform/xiaomi/vermeer/bootlog.c) 和 [reboot.c](drivers/platform/xiaomi/vermeer/reboot.c) | 调试版通过 `sched_process_exec` 观察 init，平台重启通知器保留正常重启超时保护 |
| [alt_pstore.c](drivers/platform/xiaomi/vermeer/alt_pstore.c) | pstore/ramoops 不可用时的 panic 日志转储：panic 停其他 CPU 前把 kmsg 环缓冲写入 `/data/unencrypted/kmsg_panic_1.txt` 到 `kmsg_panic_10.txt` 轮转槽位（最多 10 份），失败回退 `/metadata` 同名槽位，仅普通任务上下文执行 |

## 6. 实机回归清单

保留日志时同时记录 ROM、镜像 SHA-256、冷启动或软重启、槽位与启动 ID。未经授权不改变槽位或擦除数据。以下项目需要在新构建上逐项验证。

| 场景 | 观察点 |
| --- | --- |
| 冷启动与数据 | `uname -r`、`ro.boot.slot_suffix`、`sys.boot_completed`、Boot Control 成功标记，解锁后确认 `/metadata` 和 `/data` 可读写，原有加密数据可访问 |
| 无线与蜂窝 | WLAN 冷启动枚举、双 STA、热点、WPA3 长待机重连、蓝牙通话与 A2DP，移动数据和 rmnet 接口 |
| 崩溃日志 | 调试版用 Magic SysRq 的 crash 功能触发 panic，等待 `panic=35` 自动重启后检查 `/data/unencrypted/kmsg_panic_1.txt` 到 `kmsg_panic_10.txt`（或 `/metadata` 同名文件）包含 panic 原因和当前 CPU 栈，并确认多次 panic 依次写入新槽位、超过 10 份时覆盖 mtime 最早的旧日志 |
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

[N11 面板](drivers/gpu/drm/panel/panel-xiaomi-vermeer-n11.c) 用 DDIC 命令调整扫描频率，DSI 链路维持 120 Hz。[display.c](drivers/platform/xiaomi/vermeer/display.c) 同步 DPU tearcheck，恢复时重新应用保存值。重点检查 60 Hz 下是否出现重复 vblank。

若重启后界面元素放大，先用 `adb shell wm size`、`adb shell wm density` 检查。选择 `1440,3200,560` 且物理尺寸为 1440×3200 时，系统可能残留 1080×2400 的强制尺寸。[启动规则](vendor/xiaomi/vermeer/init/restore-wqhd.rc) 仅在启动完成且保存值与生效值均匹配时重置尺寸。手工目标 `make -f build.mk repair-wqhd` 会检查机型、启动状态、分辨率和保存值，再执行 `wm size reset`。它会改变设备设置，保留密度和刷新率。

### 相册播放杜比视界和 HDR10+

国行 OS4.0.2.0.XNKCNXM 使用默认 DDK 构建时需提供同版 `vendor.img`，以便启用 QTI 杜比视界和 HEVC 解码器，并沿用原厂 HDR 显示声明。用相册分别打开未加密的杜比视界、HEVC HDR10+ 和普通 HEVC 文件，检查首帧、拖动进度条和音画同步。返回桌面后检查动态壁纸和控制中心背景模糊。播放报错时，在已授权的调试机上保存复现时的 `adb logcat -d`，按时间查看 `MediaCodec`、`CCodec`、`QC2` 和 `gralloc` 的首条错误。视频和动态壁纸的兼容路径将线性 P010 转为 RGBA1010102，保留视频图层的 10 位精度。默认使用系统原有主屏合成格式。要测试 PQ 视频的 10 位合成，请在 `vendor.img` 同目录提供同版原厂 `/system_ext/lib64/libsurfaceflinger.so`，使用 DDK 模式重新构建。未提供时不会切换主屏格式。检查天空等渐变区域的色块、画面是否连续更新和返回桌面后的显示。首次开机解锁和再次亮屏时都要检查壁纸。杜比视界直接输出 P010 时仍可能绿屏。解码与屏幕 HDR 输出需分开验证，详见[板级说明](vendor/xiaomi/vermeer/README.zh-CN.md)。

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
- OS4.0.2.0.XNKCNXM 使用匹配的官方 ROM 和 DDK 覆盖层时，检查 `adb shell getprop init.svc.vendor.vermeer-aod` 是否为 `running`。`session` 为奇数时接收环境光请求，`ambient=0` 表示沿用系统请求。缓慢改变光照，检查 `aod_dbv` 在 341 到 4095 之间变化，300 lux 及以上达到上限。快速掠过顶部不应关屏。持续贴近顶部至少 500 毫秒后应看到 `ambient=3`、`applied=3` 和 `aod_dbv=0`，时钟完全不可见。移开后应恢复到当前光照对应的值，再测试指纹。
- 全天显示测试时，保持无遮挡超过 5 分钟，再分别测试暗处、口袋和短时显示。国行 OS4.0.2.0 的匹配覆盖层将专用 AOD 传感器的 3 档转为低亮 5 档，暗处也不再由此档触发自动暂停，需实测待机耗电。黑屏时先看 `adb shell dumpsys activity service MiuiDozeService`，若显示 `OFF` 且 `active=0`，检查系统定时、省电和口袋状态。若 `active=1 applied=3`，检查距离事件。用 `adb shell dumpsys sensorservice` 区分 `Aod  Wakeup`、`NonUi  Wakeup` 和标准距离传感器。
- 比较一次熄屏和唤醒前后的 `power`（OS4 电源通知次数）、`changes`（低功耗切换计数）和 `errors`（发送失败次数）。若 `power` 不增长，先核对 ROM 的 SurfaceFlinger 扩展和显示通知接口。若 `errors` 增长，检查内核日志中的 `N11 doze` 和 DSI 错误。发送成功不能证明面板画面或功耗正常。
- 覆盖 60/90/120 Hz、短时 AOD、直接亮屏、指纹按下后移开、认证成功和失败。遇到闪屏、残影或唤醒黑屏时记录触发顺序及状态。
- 普通亮屏转 OFF 后，面板可从进入睡眠起保留供电 350 ms。比较 `rail_state` 的累计计数，`deferred` 表示延后下电，`reused` 表示成功复用供电，`fallbacks` 表示复用失败后断电重试。`held` 仅表示读取时仍在保留供电。快速亮屏也可能复用，需结合 `doze_state` 和时间线判断是否进入 AOD。超时后按正常流程下电，需另测待机功耗。评估跳帧时对齐 `setDisplayPowerMode`、`Choreographer` 和 `FrameTracker` 的时间。
- 在 AOD 时钟仍显示时读取 `rail_state`。`reset_overlap_us` 是最近一次准备面板时已满足的复位保持时长，最多 12000 µs。即使 `reused` 增长，提前唤醒或后台工作尚未运行也可能使该值为 0。`prepare_us` 是最近一次成功准备面板的耗时，包含等待、命令发送和可能的断电重试，准备失败时为 0。下一次亮屏准备会覆盖这两个值。以 SurfaceFlinger 的同步调用起止时间衡量完整的 OFF 和 DOZE 耗时。

### 休眠、USB 唤醒与串口

默认 `mem_sleep_default=s2idle`。PSCI `deep` 有卡死重启风险，长时待机功耗需单独测量。用 `/sys/power/mem_sleep` 查看当前模式。DWC3 在已配置的 USB 数据会话中保留连接和唤醒中断。FunctionFS 的 adb 端点完成非空传输后提供 2 秒唤醒保护，每 500 ms 检查一次可续期的子进程和 USB 在线状态。空读和闲置 PTY 不续期。无线 ADB 离线不能单独证明系统卡死。

记录 `/sys/power/suspend_stats/` 和 `vermeer-usb-session` 事件计数，熄屏后停止轮询，稍后发起一次有超时的查询。对比启动 ID、唤醒来源和 USB 枚举状态，再测拔线待机。保留 `CONFIG_SERIAL_QCOM_GENI_CONSOLE=y` 以完成 UART 探测及关联驱动的 `sync_state()`；板级 `CONFIG_CMDLINE` 使用 `console=ttyMSM0,115200n8 earlycon`，[boot.c](drivers/platform/xiaomi/vermeer/boot.c) 保留 ABL 末尾追加的 `qcom_geni_serial.con_enabled=0`，避免 `ttyMSM0` 在运行期持锁禁中断同步发送常规 printk 导致系统卡顿；earlycon 负责早期启动日志，Oops 与 panic 仍会同步输出到 `ttyMSM0`。

在主机上运行 `python3 vendor/xiaomi/vermeer/scripts/suspend_residency.py < dmesg.txt`，输入同一次启动保存的内核日志。脚本配对 `K70PM(pre_suspend)` 和 `K70PM(post_suspend)`，沿用高通统计驱动的 19.2 MHz 计数器换算。各域单独统计有效窗口、进入次数、累计休眠毫秒数和按时长加权的驻留率。计数回退、缺失或超出窗口的异常样本会被排除。窗口含准备、恢复和中止尝试，需结合休眠成功计数和唤醒来源判断。驻留率不能直接换算为耗电量。

### Wi-Fi 待机收信

Vermeer 的普通 STA 使用原生 802.11 发送封装，保留接收卸载、固件节电、WoWLAN 和系统的 s2idle。启用设备唤醒时，关联成功后提供 4.5 秒握手窗口。普通流量不续期。热点和 P2P 沿用原发送策略。排查断连时先区分关联失败、四次握手超时（原因 15）、获取地址失败和扫描启动超时（-110）。WCN7850 普通硬件扫描启动超时后，若已发出的取消命令也等不到完成事件，ath12k 会请求固件恢复，可能短暂中断其他无线接口。对比开机首次连接和长待机后重连，并分别测吞吐、空闲耗电和后台收信。

调试版在 WCN7850 的 TQM 发送完成路径限频记录 `EAPOL TX ring`。复现后按时间对照 supplicant 的 `Sending EAPOL-Key` 和驱动的 `status`、`ack`。无线帧获确认不保证握手完成，缺少日志也可能来自限频或其他完成路径。握手成功后若约 18 秒又掉线，检查 DHCP 是否收到回应，以及 Android 是否报告 `DISCONNECT_IP_CONFIGURATION_LOST`。

普通 STA 以 5 GHz 单链路 Wi-Fi 7、160 MHz 关联后，若当前接入点以原因 15 断开连接，同一接口在 120 秒内重试该 BSSID 时使用最高 Wi-Fi 6、80 MHz。兼容模式可能降低峰值速率。到期后下次连接重新协商。复测时分别记录系统启动完成、首次扫描、关联、握手完成和获取 IP 的时间。

WCN7850 关联路由器后，若系统启用魔术包唤醒且未提供自定义包过滤器，内核为当前 STA 地址添加 IPv4 和 IPv6 单播唤醒。广播、多播和 ARP 不匹配这两条规则。单播流量频繁时唤醒次数可能增加。应用通知仍受 Android 后台策略和推送连接状态影响。

WCN7850 在 s2idle 下进入 WoWLAN M3、已启用设备唤醒且有 GPIO WAKE# 时，RC0 上的无线设备保存 PCI 配置并保持 D0。固件 M3 和 PCIe ASPM 仍可节电，实际待机耗电需拔线对照。调试版首次成功保存配置时记录 `WoW M3 retaining PCI D0 with GPIO wake`。未安装唤醒 IRQ 或关闭设备唤醒时沿用 PCI 核心策略。固件启动保留 90 秒等待，进入运行态后 MHI 每次等待使用 2 秒。WoW 恢复失败后给异步复位提供 10 秒唤醒窗口，复位工作排队或执行期间拒绝再次休眠。

若 Wi-Fi 开关开启但无法扫描，核对 `wlan0`、PCI 设备的 `power_state` 和根端口的链路活动位。M3 时允许释放 MC0 的 RC0 在收回时钟后检查链路。超过 20 毫秒仍未就绪时，本次开机停止后续 LPASS 时钟交接。对未在训练的掉线链路只重启一次训练，再等待最多 100 毫秒。查找 `WLAN link recovered after M3` 或 `WLAN link still down after M3`，同时检查 QRTR、MHI 和 Android 联网验证，链路恢复不保证固件和网络已经恢复。

息屏断开后，WCN7850 可为未关联的普通单链路 STA 执行一份 Android 计划扫描（PNO）。扫描间隔、匹配列表和随机地址由系统请求决定。不支持附加自定义 IE。启用设备唤醒且系统请求魔术包时，休眠保留该扫描，显式网络检测请求优先。匹配后由 Android 选择网络、认证和获取地址。断线和首次匹配各提供最长 4.5 秒的处理窗口。固件报告单播匹配、魔术包或密钥握手时补充 1 秒接收窗口。普通收包不会续期。

拔线熄屏测试时分别记录保持关联和断线重连两段。在另一端短暂关闭再恢复测试热点，保持手机熄屏。调试版按时间核对 `PNO started`、`PNO match`、`NETWORK_CONNECTION_EVENT` 和联网验证结果。另测保持关联时的定向收包，对照 `WoW STA`、`WLAN WAKE# edge`、固件原因与系统恢复 IRQ。只看到固件原因无法证明它直接唤醒了主机。比较同等条件下的熄屏时长、实际连接时长、充电计数差值和显示百分比，排除插线充电时段。

普通单链路 STA 的 IPv6 路由器邻居进入 `NUD_FAILED` 时，内核请求 mac80211 探测接入点。如果 IPv4 邻居缓存的 MAC 与本次关联学到的 IPv6 路由器 MAC 一致，ARP 失败也可触发。纯 IPv4 网络、两个网关 MAC 不同或未学到路由器 MAC 时，IPv4 失败不会触发。两种事件共用每次关联 60 秒一次的限制。

允许设备唤醒时，排队阶段保护 1 秒。处理故障时，STA 暂停固件节电 5 秒，给 ARP 和 IPv6 邻居探测留出重试时间，允许唤醒时也保护这段时间。到期后按当前设置恢复，仍在探测时等探测结束。频繁失败可能增加耗电。收到固件信道切换通知时保护 4.5 秒。邻居失败本身不强制断开 Wi-Fi，路由器或上游网络故障仍需单独排查。WoWLAN 设置失败会撤销已尝试的配置，撤销失败可能触发固件恢复并短暂影响其他接口。

出现「无法访问互联网」时，先保留连接状态，核对 `cmd wifi status`、`dumpsys wifi`、`dumpsys network_stack` 和 `dumpsys connectivity`。按时间区分网关邻居失败、DNS 超时、失去关联和重连拒绝。调试版可在有权读取的内核日志里查找 `IPv4 router unreachable` 或 `IPv6 router unreachable`。这些记录只表示已请求探测。对照同一时段的网关邻居状态、收发包计数、DNS 和 Android 联网验证结果，分别测试亮屏播放与拔线待机。复测时可在路由器端切换 5 GHz 主信道，观察手机恢复联网的时间。

测试时关闭热点，拔掉 USB，分别在 WPA2 和 WPA3 网络上熄屏待机。先测无流量时的休眠次数与耗电，再从另一台设备通过已建立的连接发送消息，记录到达时间。唤醒后对比 `/proc/interrupts` 中的 `vermeer-wlan-wake`、`/sys/power/suspend_stats/` 和启动 ID。若出现 `PCIe WAKE# unavailable`，检查 RC0 的 GPIO96 和中断占用。若发生重启，先保存 `/sys/fs/pstore/` 和启动原因，核对首次 MHI、PCIe 或看门狗异常。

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
