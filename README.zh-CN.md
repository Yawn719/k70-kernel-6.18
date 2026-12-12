# Redmi K70（Vermeer）6.18.32 #270 r4 内核源码

原始 #270 r4 参考构建对应 2026-12-11 17:17（台北时间）的实机启动。`sys.boot_completed=1`，并进入 Android 锁屏。镜像、内核载荷和内嵌 Kconfig 的原始 SHA-256 见 `reference/original-sha256.txt`。启动日志节选在 `reference/boot-proof.txt`。

- 仓库包含完整的 Android 6.18.32 内核源码树，已恢复 #270 r4 的设备补丁与 Wi-Fi 改动。`reference/source-verification.txt` 记录恢复后与原构建对象中的 DWARF 校验值一致的文件。移动内嵌资源后，仅调整了两个 `.incbin` 路径及对应的 Kbuild 依赖。
- `vermeer-assets/` 保留原镜像内的 DTB、gzip initramfs 和 EROFS overlay。`vermeer.dts` 是该 DTB 的反编译参考。构建默认使用原始 DTB 字节。
- `reference/original.config` 是从实测内核提取的完整配置。构建脚本从仓库的 defconfig 和 fragments 生成当前配置。`reference/vmlinux.symvers` 提供原始导出符号及其版本。
- `external-modules/` 保存 EROFS 内 15 个外部模块对应的源码版本和构建资料。默认构建直接嵌入原 EROFS，因此保留其中的模块和闭源设备组件。包内未附原厂 Android 系统源码、本机或设备使用的签名私钥。

## 构建

在 Linux 或 WSL 解包，保留符号链接和可执行权限。使用无空格的路径。参考工具链为 Clang/LLD 22.1.2，另需 GNU Make、Python 3、`pahole` 和常规 Linux 内核构建工具。

```bash
./build.sh
```

产物位于 `out/boot.img` 和 `out/init_boot.img`。`OUT_DIR` 可以指定独立输出目录，`JOBS` 可以指定并行任务数，`BUILD_MODULES=1` 可同时编译内核树内的模块。通过 Kbuild 生成的设备和签名元数据可能不同，因此新产物的整镜像哈希可能与原实测镜像不同。

## Android 13+ 的分离启动镜像

运行 `./build.sh` 生成同一次构建的 `out/boot.img` 和 `out/init_boot.img`。`boot.img` 只有 ARM64 内核，`init_boot.img` 包含 Android `/init` 和 Vermeer 的首阶段 fstab，采用原厂使用的 LZ4 legacy 压缩。镜像补零至 Vermeer 的 8 MiB （8,388,608 字节）init_boot 分区容量，头部保留实际 ramdisk 字节数。构建还需要 `lz4`、Python 3，以及核验 KernelSU 时使用的 `readelf`、`modinfo` 和 `modprobe`（`kmod`）。

内核在使用内置 Vermeer 设备树时保留 bootloader 的启动参数和 initrd 地址，不在内核命令行固定 `/init` 的替代路径或 `_a` 槽位。原厂 `recovery` 镜像由 bootloader 选入，系统和恢复模式均使用外置 ramdisk。首阶段模块列表默认不加载原厂 5.15 模块，早期硬件驱动继续使用内置的 6.18 版本。

默认生成原厂 Android `init` 版本。可以通过 `INIT_BOOT_BASE=/path/to/init_boot.img` 保留一个现成外置镜像的 `/init`，或者用同一套 KernelSU 构建产物生成 LKM 版：

```sh
KSU_INIT=/path/to/ksuinit KSU_MODULE=/path/to/kernelsu.ko ./build.sh
```

LKM 版将 `ksuinit` 放在 `/init`，原厂 Android init 放在 `/init.real`。脚本检查模块架构、内核系列、所需导出符号及已有的符号 CRC；检查失败时不发布新的镜像对。`build.sh` 只生成镜像，不写入设备分区。

预编译模块与 Vermeer 的导出符号不兼容时，可用 [ShirkNeko/SukiSU](https://codeberg.org/ShirkNeko/SukiSU) 源码配合对应的 `ksuinit` 重新构建。

```sh
KSU_SOURCE=/path/to/SukiSU KSU_INIT=/path/to/ksuinit ./build.sh
```

该命令用同一套内核构建配置和工具链生成 `out/ksu-module/kernelsu.ko`，并将 `ksuinit` 与模块打包为 `out/init_boot-kernelsu.img`。打包会用当前构建的 `System.map` 核对 `ksuinit` 启动时解析的内核符号，同时检查模块的符号 CRC。`./build.sh` 默认仍生成普通版 `out/init_boot.img`。

如需只验证打包流程，可在同一条 LKM 构建命令中设置 `KSU_SKIP_SYMBOL_CHECK=1`。该次输出为 `out/init_boot-kernelsu-unchecked.img`，符号检查结果不适用于该镜像。
