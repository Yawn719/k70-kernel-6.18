# Redmi K70（Vermeer）Android 17 内核 6.18.68

以 [Android Common 32ad3c73f](https://android.googlesource.com/kernel/common/+/32ad3c73f56946fe24e5d5c8a52c197b171d0692) 为对照。根提交 `03390467cf` 与该提交的文件树一致，`15524f7e86` 开始引入 Vermeer 设备适配。设备构建使用 `arch/arm64/configs/vermeer_defconfig` 和 `fragments/vermeer_*.config`，启用 `CONFIG_XIAOMI_VERMEER`。

| 位置 | 内容 |
| --- | --- |
| [drivers/platform/xiaomi/vermeer](drivers/platform/xiaomi/vermeer/) | 板级 DTB 与 ABL 参数、挂载策略、XO 诊断、面板与 DPU 刷新率同步、Wi-Fi 并发与 WoWLAN 策略、休眠回调、LPASS、PCIe 交接与 WLAN 上电、指纹、SMCInvoke 和 NFC |
| [vendor/xiaomi/vermeer](vendor/xiaomi/vermeer/README.zh-CN.md) | 媒体与网络模块源码、加载清单、模块构建、Composer3 服务、Wi-Fi HAL 和 EROFS 打包脚本 |
| [fs/vermeer_mount.c](fs/vermeer_mount.c) | 封装挂载、创建目录、删除临时节点等 VFS 内部接口 |
| [vermeer-assets](vermeer-assets/) | 设备树、initramfs、基础 EROFS 和音频策略 |

WALT 通过 `android_rvh_update_rq_clock_pelt` 读取未缩放的任务时钟增量，保留 PELT 原有行为。休眠通过 `power:suspend_resume` 跟踪每次 s2idle 的 MC0 窗口与设备恢复后的音频解锁。XO 和 DSP 采样使用 `platform_s2idle_ops` 的 prepare_late 和 restore_early，覆盖整个循环。平台测试提前退出时也可能采样，不能据此认定实际进入休眠。

### 平台与内核的接口

- ARM64 在扫描 FDT 前调用弱符号 `arm64_override_fdt()`。默认保留引导程序传入的设备树。Vermeer 的 [boot.c](drivers/platform/xiaomi/vermeer/boot.c) 合并 ABL 参数，成功后使用 Vermeer DTB 并跳过原 fixmap 的只读重映射。
- [mount.c](drivers/platform/xiaomi/vermeer/mount.c) 负责首阶段挂载、标签校验和固件就绪通知。VFS 在 `do_mount()` 返回后同步调用 `vermeer_mount_complete()`，传递原始返回值。这里可能再次挂载，不能在持有挂载锁的 tracepoint 内执行。
- [pwrctrl.c](drivers/platform/xiaomi/vermeer/pwrctrl.c) 只匹配 Vermeer 上 SM8550 控制器的 WCN7850。首次扫描期间电源驱动返回 `-EPROBE_DEFER`，高通控制器在 `post_init` 发布就绪状态，控制器绑定成功后由驱动核心重试。重新扫描时仅允许调整 WLAN 所在的空桥，使用 PCI 原有的扫描锁。该路径依赖内建的 `PCIE_QCOM` 和 `PCI_PWRCTRL_PWRSEQ`。
- [clock.c](drivers/platform/xiaomi/vermeer/clock.c) 通过 `clk_snapshot_prepared()` 读取 XO 子树。回调在时钟准备锁下只复制快照，不能重入时钟框架。拿不到锁时跳过采样，唤醒后检查 `K70XO` 的 `incomplete` 字段。
- [N11 面板驱动](drivers/gpu/drm/panel/panel-xiaomi-vermeer-n11.c) 处理 `disp_param` 和 `GET_FPS`，通过 DDIC 命令切换 60、90、120 Hz。DSI 链路保持 120 Hz。熄屏时只保存请求，亮屏时重新下发。命令成功后，[display.c](drivers/platform/xiaomi/vermeer/display.c) 将扫描频率同步给 DSI0 命令模式编码器的 tearcheck 回调。DPU 运行时恢复时重新应用已保存的频率，编码器关闭时解除绑定。实机需检查三档切换、熄屏恢复和 60 Hz 下的重复 vblank。
- [wifi.c](drivers/platform/xiaomi/vermeer/wifi.c) 通过 [vermeer_wifi.h](include/linux/vermeer_wifi.h) 向主线 `ath12k` 提供板级策略：在 Vermeer 单 pdev WCN7850 上开放双 STA 并发、通过 `devm_kcalloc` 为 `wiphy->addresses` 派生 4 个独立 MAC（不改动 `struct ath12k_hw` 且保持 `addr_mask` 全零以保留 MAC 随机化），并在原厂 `wpa_supplicant_overlay.conf` 仅请求 `magic_pkt` 时补充关联 STA 的断连与 GTK/EAPOL 唤醒触发器。关闭 `CONFIG_XIAOMI_VERMEER` 时全部退化为无操作内联桩。

实机回归时分别检查冷启动的 WLAN 枚举与联网、首阶段挂载和固件就绪、联网 s2idle 唤醒后的 WLAN 重连与 XO 记录。关闭设备开关不会撤销其他子系统已有的移植改动。

## 历史参考

原始 #270 r4 参考构建对应 2026-12-11 17:17（台北时间）的实机启动。`sys.boot_completed=1`，并进入 Android 锁屏。镜像、内核载荷和内嵌 Kconfig 的原始 SHA-256 见 `reference/original-sha256.txt`。启动日志节选在 `reference/boot-proof.txt`。

- `reference/source-verification.txt` 中的文件名和校验值对应原始 6.18.32 #270 r4 目录。
- `reference/original.config` 是从实测内核提取的完整配置。构建脚本从仓库的 defconfig 和 fragments 生成当前配置。`reference/vmlinux.symvers` 提供原始导出符号及其版本。

## 构建

在 Linux 或 WSL 解包，保留符号链接和可执行权限。使用无空格的路径。参考工具链为 Clang/LLD 22.1.2，另需 GNU Make、Python 3、`pahole` 和常规 Linux 内核构建工具。

```bash
make -f build.mk -j"$(nproc)"
```

[build.mk](build.mk) 为设备构建入口，仓库根目录的 Makefile 继续供 Kbuild 使用。可按需指定 `config`、`kernel`、`vendor-modules`、`overlay`、`image`、`images` 目标。默认目标 `all` 还会输出 SHA-256。独立启动的 DDK 模式下，`kernel` 只做第一轮链接，`image` 在重建外部模块与 EROFS 后完成最终链接。

`./build.sh` 保留原来的调用方式和 `BUILD_LOG` 日志，参数直接传给 Make。直接调用 Make 时日志输出到终端。

默认从 `rom-images/` 读取目标 ROM，产物位于 `out/boot.img`、`out/vendor_boot.img` 和 `out/init_boot.img`。默认启用通用 DDK 兼容配置（见下文）；设置 `GKI_DDK_COMPAT=0` 可回到不带 KASAN/CFI 对齐的旧配置。`OUT_DIR` 可以指定独立输出目录，`JOBS` 可以指定并行任务数，`BUILD_MODULES=1` 可同时编译内核树内的模块。通过 Kbuild 生成的设备和签名元数据可能不同，因此新产物的整镜像哈希可能与原实测镜像不同。

### WQHD+ 重启后界面元素偏大

镜像在 Android 报告启动完成后自动检查一次。只有 Vermeer 已选择 WQHD+、物理尺寸为 1440×3200，且保存和生效的强制尺寸均为 1080×2400 时，才以 shell 身份运行 `wm size reset`。不依赖 ADB 或 root，不改密度。处理成功后可在 logcat 中查看 `VermeerDisplay`。

如果切回 WQHD+ 后重启，画面完整但元素放大约三分之一，可用 `adb shell wm size` 检查是否同时出现物理尺寸 1440×3200 和覆盖尺寸 1080×2400。系统可能保留了 FHD+ 的 `display_size_forced`，同时采用 WQHD+ 的 560 dpi。手动切换分辨率可以暂时恢复显示，但旧尺寸可能在下一次启动时再次生效。

旧镜像或自动检查未生效时，手机启动完成并授权 ADB 后，可单独执行以下命令。WSL 使用 Windows 平台工具时加上 `ADB=adb.exe`。

```sh
make -f build.mk repair-wqhd
```

该目标只在 Vermeer 选择 1440×3200、560 dpi 且保存了 1080×2400 覆盖值时执行 `wm size reset`。它保留密度、刷新率和其他自定义尺寸。普通构建不会连接手机。重启后用 `adb shell wm size` 确认仅显示物理尺寸。

## Android 13+ 的分离启动镜像

实测这台 K70 的 `boot_a`、`boot_b` 各为 192 MiB，`vendor_boot` 每槽 96 MiB，`init_boot` 每槽 8 MiB。两份 OS4 移植包提供的 `boot_a.img` 和 `boot_b.img` 文件各为 96 MiB。构建默认按 ROM 镜像文件规格补零，`boot.img` 和 `vendor_boot.img` 各为 96 MiB，`init_boot.img` 为 8 MiB。镜像头保留实际载荷长度。自定义 boot 文件大小时，构建和验证需传入相同的 `BOOT_IMAGE_SIZE`（字节）。

### 按目标 ROM 拆分（实验性）

可以直接传入 Vermeer 线刷 ZIP 或官方全量 OTA ZIP。每个 ROM 使用独立输出目录，构建会自动准备输入，`extract-rom` 仅提取和校验，不编译内核。

```sh
ROM=/path/to/vermeer.zip
make -f build.mk ROM_ZIP="$ROM" OUT_DIR=out/os4 extract-rom
./build.sh ROM_ZIP="$ROM" OUT_DIR=out/os4
make -f build.mk ROM_ZIP="$ROM" OUT_DIR=out/os4 verify-boot
```

线刷 ZIP 模式使用 Python 3.14 及以上版本的 `compression.zstd`，并复用打包所需的 `libfdt.so.1` 和 `lz4`。支持 ZIP 中的 `images/init_boot.img`、`images/vendor_boot.img` 和根目录 `super.img.zst`。解压后的 super 须为非稀疏单设备镜像，按 LP 元数据读取 `vendor_a` 或 `vendor` 的线性区段，输出非稀疏 EROFS。不会将完整 super 写入磁盘。分卷和 Android sparse super 暂不支持。

官方全量 OTA 已用 `OS4.0.2.0.XNKCNXM` 做离线构建验证。使用 Python 3.11+、dump.erofs、libfdt 和 lz4。读取 v2 `payload.bin` 中的原始、BZ2 和 XZ 替换操作，校验操作及目标分区 SHA-256。临时提取 system 来保存 `system-init.rc`，保留官方 APEX 启动顺序，只加入编解码器挂载与图形后端配置。该版本沿用原厂 vendor 属性和 SELinux 策略，叠加 Vermeer 图形、音频等适配。增量 OTA 不支持。使用默认的 `GKI_DDK_COMPAT=1`，分别构建并配套使用三份镜像。未实机验证开机。

提取成功后，三个镜像和 `manifest.json` 位于 `OUT_DIR/rom-inputs/`。线刷包首次读取校验 ZIP 成员 CRC、启动镜像结构和 LP 元数据校验和。重复构建比对 ZIP 成员大小、CRC 和缓存文件 SHA-256，输入变化或缓存损坏时停止，请另选 `OUT_DIR`。校验用于发现损坏和混用，不能验证 ROM 来源。`ROM_ZIP` 与 `ROM_DIR`、`INIT_BOOT_BASE`、`VENDOR_BOOT_BASE`、`VENDOR_IMAGE` 互斥。

手动输入时，将同一 Vermeer ROM 的原始 `vendor_boot.img`、`init_boot.img` 放在输入目录。默认目录为仓库根目录的 `rom-images/`，该目录不随 Git 提交。可同时提供从 super 提取的非稀疏 EROFS `vendor.img`，也可以单独传 `VENDOR_IMAGE=/path/to/vendor.img`。

```sh
make -f build.mk -j"$(nproc)" ROM_DIR=/path/to/images OUT_DIR=out/os4
make -f build.mk verify-boot ROM_DIR=/path/to/images OUT_DIR=out/os4
```

- `boot.img` 只包含 v4 头和 ARM64 Image。拆分模式只链接一次，不嵌入设备树或 EROFS。
- `vendor_boot.img` 保留原 Kalama 选板树、ramdisk、表项和 bootconfig。每棵选板树通过 `xiaomi,vermeer-kernel-dtb` 属性携带 6.18 设备树，保留 ABL 原有 DTBO 目标。早期启动将板级树复制到内核缓冲区并合并 ABL 参数。新增的 LZ4 platform ramdisk 携带 EROFS，内核在切根前打开它，挂载 vendor 时复制到 ram15。
- `init_boot.img` 保留 ROM 的 Android init、snapuserd 等文件，加入首阶段 fstab。自动导入遇到 KernelSU 包装时恢复 `init.real`，移除包内旧模块和配置。若需 KernelSU，另行提供匹配 6.18 的构建产物。显式传入 `INIT_BOOT_BASE` 会保留原模块并检查版本。

也可以只传 `VENDOR_BOOT_BASE=/path/to/vendor_boot.img` 来拆分并使用仓库的默认 init。打包需要 Python 3.10+、libfdt.so.1、lz4，验证需要 dtc。目标是带 Kalama DTB 串和 legacy LZ4 ramdisk 的 Android vendor_boot v4。输出未签名，不复制已失效的 AVB 尾部。需要配套的 vendor_boot，原厂 vendor_boot 无法提供拆分版内核需要的资产。单独临时启动 boot 无法验证这条路径。尚未验证 ABL 对新增片段的加载、实机开机及恢复模式。

### 官方 OTA 的首阶段挂载

全量 OTA 构建从原厂 vendor_boot 读取 `first_stage_ramdisk/fstab.qcom`，保留动态分区的 AVB 和 `slotselect` 标志。两份首阶段挂载表内容一致。构建只对打包进 vendor_boot 的 Vermeer 设备树移除 `/firmware/android/fstab`，让官方 init 读取 ramdisk 的挂载表并自行插入 mi_product。内核命令行不再为 OTA 强制指定 fstab 后缀。persist、qmcs 跟随官方配置在第二阶段挂载，首阶段挂载表移除 /data、/metadata 和 qmcs 的 `formattable`。已在 OS4.0.2.0.XNKCNXM 的 B 槽观察到 6.18.68 完成启动，A 槽未实测。

### 官方 OTA 的 A/B 槽位

通过 `ROM_ZIP` 导入官方全量 OTA 并使用默认 DDK 覆盖层时，同一套三份镜像可用于匹配该 ROM 的 A 槽或 B 槽。三份镜像须位于同一个槽位。ABL 传入当前槽位，Android 按 fstab 的 `slotselect` 解析分区。构建不会切槽，也不会复制另一槽的系统或固件。

该模式保留原厂 Boot Control HAL、init 服务和 VINTF 声明。蓝牙服务改用已停用的 MIMD 可执行文件路径。旧版临时启动覆盖层仍会禁用 Boot Control HAL。`verify-boot` 检查固定槽位参数、首阶段和 vendor 挂载表，以及蓝牙服务路径。实机还需确认 `ro.boot.slot_suffix`、`sys.boot_completed` 和 Boot Control 的启动成功标记。

### 只读启动报告与内存诊断

`make -f build.mk debug-report ADB=adb.exe` 使用当前 ADB 权限读取内核版本、槽位、启动完成标记及可见的固件和 GPU 日志摘要。没有调试节点或读取受限时，挂载部分仅显示当前挂载点及文件系统类型。报告不会切槽、重启或写入设备。

在构建命令中加入 `VERMEER_DEBUG=1` 可编入 `CONFIG_XIAOMI_VERMEER_DEBUG`，默认关闭。该功能独立于 KernelSU 和 `VERMEER_BOOT_LOG`，不授予 Root 权限，不修改 SELinux 策略。`/sys/kernel/vermeer_debug/` 下提供三个节点。

- `mounts` 记录预设挂载点的尝试次数、失败次数、最后返回码和开机以来的毫秒数。仅统计 init 的普通挂载和 `/data` 的 F2FS 挂载。未观察到的挂载点不显示，重启后记录丢失。
- `firmware` 显示驱动使用的实时就绪标记，不能据此判断无线连接是否成功。
- `capture` 默认值为 1。具备 `CAP_SYS_ADMIN` 且获系统授权的管理员可写入 0 暂停统计，写入 1 继续。暂停不清空计数，也不影响挂载或驱动行为。

### 重启后保留启动日志（仅限诊断）

在分离镜像构建命令中加 `VERMEER_BOOT_LOG=1`，使用单独的输出目录。默认构建关闭该功能。诊断版在 PID 1 成功以读写方式挂载 F2FS 的 `/metadata` 后，尝试以 0600 权限新建 `/metadata/vermeer-boot-v3.log`。已有同名文件时不会覆盖。诊断版在开机前 60 秒放宽 PID 1 写入 `/dev/kmsg` 的默认限流，显式禁用写入时仍保持禁用。只记录部分内核和 Android 启动消息，最长 60 秒，最多 1 MiB。日志可能包含设备信息。

恢复可启动系统后可用 `adb exec-out "su -c 'cat /metadata/vermeer-boot-v3.log'" > vermeer-boot.log` 读取。挂载前的故障、权限拒绝、存储错误或突然掉电可能导致没有日志或缺少末尾记录。该功能不启用原始分区日志写入。

### 独立启动

使用 `make -f build.mk ROM_DIR= VENDOR_BOOT_BASE= OUT_DIR=out/standalone` 构建独立启动版，将 DTB 和 EROFS 链接进内核，再用相同参数加 `verify-boot` 检查产物。两种模式均使用 8 MiB 的 init_boot 和 LZ4 legacy 压缩。核验 KernelSU 还需要 readelf、modinfo 和 modprobe。

内核在使用 Vermeer 设备树时保留 bootloader 的启动参数和 initrd 地址，不在内核命令行固定 `/init` 的替代路径或 `_a` 槽位。原厂 `recovery` 镜像由 bootloader 选入，系统和恢复模式均使用外置 ramdisk。首阶段模块列表默认不加载原厂 5.15 模块，早期硬件驱动继续使用内置的 6.18 版本。

默认生成原厂 Android `init` 版本。可以通过 `INIT_BOOT_BASE=/path/to/init_boot.img` 保留一个现成外置镜像的 `/init`，或者用同一套 KernelSU 构建产物生成 LKM 版：

```sh
KSU_INIT=/path/to/ksuinit KSU_MODULE=/path/to/kernelsu.ko ./build.sh
```

调试用 KernelSU LKM 默认关闭。仅把 `ksuinit` 和 `kernelsu.ko` 放在仓库的 `ksu/` 目录不会启用它。使用 `./build.sh VERMEER_DEBUG_SU=1` 选择这两个文件，或像上文那样显式提供两个路径。`VERMEER_DEBUG_SU=0` 禁用这两种注入方式。自行指定的 `INIT_BOOT_BASE` 仍须确保干净。

调试构建生成 `init_boot-kernelsu.img`，将原厂 init 保留在 `/init.real`。模块和授权管理器需自行提供，内核没有免授权的 su 入口。打包时检查模块架构、内核系列、导入符号和已有 CRC。使用相同构建参数运行 `make -f build.mk verify-boot` 可复核调试镜像。脚本不会刷写设备。

### 通用 Android 17 DDK 模块兼容构建

`./build.sh` 默认按此模式构建到 `out/`。该配置启用硬件标签 KASAN 和 KCFI 整数归一化，以匹配通用 `android17-6.18` 模块的符号和类型 ID。构建还会用同一套配置重新编译 EROFS 中的 15 个 IPA、相机和媒体模块，避免混用两套 KCFI 类型 ID。设置 `GKI_DDK_COMPAT=0` 可关闭该模式。

兼容模式把 `CONFIG_LOG_BUF_SHIFT` 降到 21（2 MiB）。printk 的静态描述符数组随 ring 大小线性增长，8 MiB ring 会在 `.data` 中占约 28 MiB；2 MiB 时降到约 7 MiB，内核因此缩小约 21 MiB。需要更大日志时可用 `LOG_BUF_SHIFT=22 ./build.sh` 覆盖，但 boot 镜像可能超过 96 MiB。

兼容模式的内核版本号为 `6.18.68-android17-<KMI>-4k-vermeer-<构建号>`，默认 `6.18.68-android17-6-4k-vermeer-300`，可用 `DDK_LOCALVERSION` 覆盖。带 `__versions` 段的模块（DDK 和本地 kbuild 默认都会生成）在比较 vermagic 时只比较空格后的 `SMP preempt mod_unload modversions aarch64` 部分，内核版本前缀不参与比较，因此 DDK 预编译模块的 `-dirty` 版本不会导致拒绝；不带该段的模块才需要完整版本一致。KASAN 只编译进内核，内置命令行追加 `kasan=off`，运行时保持关闭。EROFS 内 15 个模块用同一版本字符串重建，ABI 与内核一致。对通用 DDK `kernelsu.ko` 的静态核验：257 个强引用全部可解析，38 个可比较的 KCFI 类型 ID 与本地同源构建逐项一致。

此模式需要支持 Zstandard 的 `mkfs.erofs` 和 `fsck.erofs`；缺少时 `erofs-tools` 目标会用 apt 尝试安装 `erofs-utils`，也可以用 `EROFS_TOOLS=/path/to/tools` 指定自带工具目录。生成的 `boot.img` 与同目录的 `init_boot.img` 配套；`init_boot.img` 仍按现有 `KSU_INIT` 和 `KSU_MODULE` 参数选择是否包含模块。

## Android 17 LTS 合并基线

当前内核基于 Android Common Kernel `android17-6.18-lts` 的 `32ad3c73f569`（Linux 6.18.68），保留 Vermeer 的设备树、低位 DMA、UFS/HWKM 和分离启动适配。设备提交线性叠加在纯净的 ACK 快照上。使用 `git diff $(git rev-list --max-parents=0 HEAD) HEAD` 查看全部设备改动。

使用 `./build.sh` 构建配套启动镜像。DDK 模式从 `build.config.constants` 读取 KMI 代数，并重编 EROFS 内的 IPA、相机和媒体模块。历史 #270 r4 实机记录和原始校验值适用于该版本的参考镜像。

## zram、OTG 和首次预览

- Vermeer 将 zram 和 zsmalloc 编入内核。系统负责设置容量、写回设备和启用 swap。使用 `cat /proc/swaps` 核对实际启用情况，`cat /sys/block/zram0/comp_algorithm` 中的方括号标出当前算法。不要对正在使用的交换盘执行重置或写入测试。
- zram 的默认 LZ4 后端使用 [LZ4 v1.11.1](https://github.com/lz4/lz4/releases/tag/v1.11.1) 的独立块编解码器，保留内核其余用户的 LZ4 接口。共享 Zstandard 库由 [Zstandard v1.6.0](https://github.com/facebook/zstd/releases/tag/v1.6.0) 的 `contrib/linux-kernel` 生成，同时用于压缩文件系统。LZO 和 LZO-RLE 沿用内核实现。
- USB-C 通过 PMIC GLINK UCSI 通知 DWC3 切换角色，保留 USB 2.0 高速模式。改动 `vermeer-assets/vermeer.dts` 后用 `dtc -I dts -O dtb -o vermeer-assets/vermeer.dtb vermeer-assets/vermeer.dts` 更新板级设备树。实机检查 U 盘挂载、安全移除和重新接回电脑后的 ADB。
- [overlay.py](vendor/xiaomi/vermeer/scripts/overlay.py) 在打包时更新 vold 的 USB 路径，并将 CamX 的 `numPCRsBeforeStreamOn` 调为 3。比较相同光照与取景下首次和再次打开原厂相机时 `dumpsys media.camera` 的前五秒预览帧数与最大帧间隔。

## 休眠与唤醒

Vermeer 暂时默认使用 `s2idle`，以避开实机出现卡死重启的 PSCI `deep` 路径。`cat /sys/power/mem_sleep` 可检查当前模式（方括号表示选中项）；`deep` 仍保留，避免把临时稳定性措施当成深睡根因修复。`s2idle` 的长时待机耗电需另行实测。

电脑通过 USB 建立数据会话后，Vermeer 在 `s2idle` 中保留已配置的 DWC3 设备端连接、时钟和互连请求，使用控制器中断唤醒系统。若无法配置唤醒，则取消本次休眠。其他系统休眠模式仍保护已连接的会话。保留 USB 供电不等于控制器进入低功耗状态。

当首个唤醒中断是已保留连接的 DWC3 中断时，恢复阶段给用户空间 1 秒处理窗口，不按连接状态周期续期。Vermeer 的内建 FunctionFS 在 adb 端点完成非空传输后提供 2 秒唤醒保护，每 500 ms 检查一次端点打开进程的直接子进程。存在存活的无控制终端子进程且 USB 仍在线时续期。空读请求和闲置 PTY 不续期。此判据无法区分同一 adbd 的无线命令，也不覆盖静默的 PTY 命令或无子进程的内部服务。

验证时先记录启动 ID、`/sys/power/suspend_stats/` 中的成功和失败计数、`vermeer-usb-session` 的 `event_count` 及 USB 配置状态。熄屏后停止 ADB 轮询，再从电脑发起一次有超时的查询，核对唤醒、休眠计数和 USB 重新绑定日志。另测拔线后的休眠和重插枚举。无线 ADB 离线本身不能判定手机卡死。

保留 `CONFIG_SERIAL_QCOM_GENI_CONSOLE=y`：Vermeer 的 `a9c000.serial` 是 GENI 调试 UART，关闭此选项会导致它无法绑定驱动，使电源域、时钟和互连驱动的 `sync_state()` 无法完成。Vermeer 的 bootloader 已传入 `qcom_geni_serial.con_enabled=0`；驱动据此跳过常规 printk 串口发送，保留 UART 注册、设备电源管理、内核环形日志和 ramoops。Oops/panic 时仍尝试串口输出；未传该参数的设备维持原行为。

## SM8550 的 WALT 调频

Vermeer 的默认 CPUFreq governor 由 `CONFIG_CPU_FREQ_DEFAULT_GOV_WALT=y` 选为 `walt`。`qcom-cpufreq-hw` 使用每个 CPU 的 20 ms 执行时间窗口和频率容量换算负载，然后为同一个频率域选取目标频率。

Vermeer 上的实验性 `/proc/sys/kernel/sched_walt_wakeup` 默认为 `1`，设为 `0` 可停用任务窗口记账和选核提示，不影响 WALT 调频。普通任务在 WALT 频率域运行时按频率和 CPU 容量折算执行时间，跨核保留当前和上一窗口的负载。EAS 唤醒时用近期负载作为候选 CPU 容量判断的下限，不修改 PELT 或能耗模型。超过两个窗口的旧样本不参与判断。此实现不包含厂商 RTG 和独立迁移策略。

`/proc/sys/kernel/sched_walt_history` 默认 `0`。设为 `1` 并保持 `sched_walt_wakeup=1` 时，在近期负载非零的前提下，用最近五个已结束窗口的平均负载作为额外下限。最近一个完整窗口保留纳秒精度，另外四个各用 8 位量化，空缺按零计。连续两个完整窗口没有运行后不再沿用旧历史。关闭历史预测后仍可使用原来的双窗口提示。

`/proc/sys/kernel/sched_walt_hysteresis` 默认 `0`。设为 `1` 且 `sched_walt_wakeup=1` 时，仅在非同步唤醒、EAS 判定两核均合适、原核在线可用且空闲时考虑推迟降簇。目标核的标称和实际容量都必须明显较低，任务需求经上限约束后至少达到目标实际容量的 2/3，原始需求低于其 80%，且预计节能不超过预算。升簇、周期负载均衡和 RT 选核不变。

`/proc/sys/kernel/sched_walt_margin` 范围 0–64，单位为原核增量能耗的 1/256，默认 16（6.25%），0 不保留原核。`/proc/sys/kernel/sched_walt_adaptive` 默认 0（固定预算）；设为 1 时，经上限约束的需求从目标实际容量的 2/3 增到 4/5，预算系数从基础值线性增至两倍，上限 64，再按原核实际容量与标称容量之比折减。实际容量沿用 EAS 对硬件负载、限频压力的估计，不是温度读数。这些参数尚待实机调优。

追踪中的 `prev_delta`、`best_delta` 是 EAS 增量能耗，`margin` 是有效预算系数。原 `energy` 原因细分为 `missing_energy`（缺值，ULONG_MAX）、`no_saving`（无正节能）和 `over_budget`（节能超过预算）。在仓库根运行 `bash vendor/xiaomi/vermeer/scripts/test_walt_margin.sh` 可在主机验证整数边界。

该功能要求 `CONFIG_ANDROID_VENDOR_OEM_DATA`，使用 `task_struct.android_oem_data1[4]` 和 `[5]`。外部模块不得复用这两个槽位。比较开关效果时保持调频器、温度和工作负载一致，记录唤醒目标 CPU、实际运行 CPU、帧时间与功耗。

`sched:sched_walt_downshift` 只记录 EAS 最终比较后选中标称容量明显更低的候选，不包括提前返回、同容量选核或升簇。用 `pid` 过滤被唤醒任务。`prev` 和 `candidate` 是原核和滞回处理前的目标核，`demand` 和 `capacity` 分别是任务需求与候选实际容量。关闭滞回时只报 `disabled`；开启后记录第一个未通过的条件，只有 `keep` 将目标改回原核。实际运行位置需结合 `sched_switch` 判断。

各频率域的参数位于 `/sys/devices/system/cpu/cpufreq/policy*/walt/`。包括升降频限速、`hispeed_*`、`adaptive_*`、`target_load_*` 和 `boost`。`schedutil` 也可通过 `scaling_governor` 选择。

启动后可用 `cat /sys/devices/system/cpu/cpufreq/policy*/scaling_governor` 检查三个频率域的实际设置。
