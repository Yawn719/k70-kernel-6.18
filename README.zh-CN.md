# Redmi K70（Vermeer）6.18.32 #270 r4 内核源码

本包对应 2026-12-11 17:17（台北时间）的实机启动。`sys.boot_completed=1`，并进入 Android 锁屏。镜像、内核载荷和内嵌 Kconfig 的原始 SHA-256 见 `reference/original-sha256.txt`。启动日志节选在 `reference/boot-proof.txt`。

- `kernel/` 是完整的 Android 6.18.32 内核源码树，已恢复 #270 r4 的设备补丁与 Wi-Fi 改动。`reference/source-verification.txt` 记录恢复后与原构建对象中的 DWARF 校验值一致的文件。移动内嵌资源后，仅调整了两个 `.incbin` 路径及对应的 Kbuild 依赖。
- `kernel/vermeer-assets/` 保留原镜像内的 DTB、gzip initramfs 和 EROFS overlay。`vermeer.dts` 是该 DTB 的反编译参考。构建默认使用原始 DTB 字节。
- `reference/original.config` 是从实测内核提取的完整配置。构建脚本会在输出目录生成配置，把 initramfs 路径改成包内路径。`reference/vmlinux.symvers` 提供原始导出符号及其版本。
- `external-modules/` 保存 EROFS 内 15 个外部模块对应的源码版本和构建资料。默认构建直接嵌入原 EROFS，因此保留其中的模块和闭源设备组件。包内未附原厂 Android 系统源码、本机或设备使用的签名私钥。

## 构建

在 Linux 或 WSL 解包，保留符号链接和可执行权限。使用无空格的路径。参考工具链为 Clang/LLD 22.1.2，另需 GNU Make、Python 3、`pahole` 和常规 Linux 内核构建工具。

```bash
./build.sh
```

产物位于 `out/boot.img`。`OUT_DIR` 可以指定独立输出目录，`JOBS` 可以指定并行任务数，`BUILD_MODULES=1` 可同时编译内核树内的模块。通过 Kbuild 生成的设备和签名元数据可能不同，因此新产物的整镜像哈希可能与原实测镜像不同。
