# Redmi K70 · Vermeer kernel

[中文指南](README.zh-CN.md) · [Board modules and HALs](vendor/xiaomi/vermeer/README.zh-CN.md) · [Maintenance rules](AGENTS.md)

This is an Android 17 kernel port for the Snapdragon 8 Gen 2 (SM8550, Kalama) in the Redmi K70. The device commits build on [Android Common Kernel 6.18.70](https://android.googlesource.com/kernel/common/+/8591b9b10dc02509971fa67932853ada7342e29a). The primary ROM input is the official Vermeer **OS4.0.2.0.XNKCNXM** full OTA.

**An earlier port booted on slot B.** The rebased images require a fresh device test. Slot A, recovery, OTA updates and data decryption on the new build remain unverified. The output is unsigned. Keep a verified backup of the matching boot images before testing.

## Build from a full OTA

Use a Linux or WSL Linux filesystem with working ownership and extended attributes. Install GNU Make, a host C compiler, standard [kernel build dependencies](Documentation/process/changes.rst), Python 3.11+, `pahole`, `dtc`, `libfdt`, `lz4`, `kmod` and [EROFS tools](tools/erofs/README.md). The toolchain target looks for Android Clang `r596125` under `$HOME/toolchains` and can download it if a suitable compiler is missing.

```bash
ROM=/path/to/vermeer-full-ota.zip
OUT=out/os402
make -f build.mk check-vermeer
make -f build.mk -j"$(nproc)" ROM_ZIP="$ROM" OUT_DIR="$OUT"
make -f build.mk ROM_ZIP="$ROM" OUT_DIR="$OUT" verify-boot verify-modules
make -f build.mk -j"$(nproc)" OUT_DIR="$OUT" check-board-off
```

Run `./build.sh ROM_ZIP="$ROM"` in a terminal and press Enter or `1` for debug (`out/debug`, the default), `2` for release (`out/release`), or `q` to cancel. Debug enables diagnostics (`VERMEER_DEBUG=1`), `VERMEER_KASAN=1` and, for split builds, boot logging (`VERMEER_BOOT_LOG=1`); release sets all three to 0. Pass `--release` or `--debug` first to select a mode directly. Reuse it for verification, e.g. `./build.sh --debug verify-boot verify-modules ROM_ZIP="$ROM"`. Explicit output paths and diagnostic settings take precedence. Noninteractive calls and direct `make -f build.mk` calls default to the debug build; standalone layouts without vendor_boot default to `VERMEER_BOOT_LOG=0`.

Clang ThinLTO is the default for both release and debug builds. Device boot with ThinLTO remains unverified. To disable it, pass `LTO=none OUT_DIR=out/os402-none` to both build and verification commands. Rebuild all three images together. The symbol versioning tool changes with LTO, so keep the corresponding modules and overlay together.

The build writes `boot.img`, `vendor_boot.img` and `init_boot.img` to `$OUT`. Use one build for one slot with matching system and firmware. The bootloader selects the slot. These targets do not contact the phone. Keep a separate output directory for each ROM and build mode. See the [Chinese guide](README.zh-CN.md) for extracted images, fastboot ZIPs, standalone builds and diagnostics.

`verify-boot` inspects the packed images, including the full OTA's first-stage fstab and Boot Control layout. `verify-modules` compares the 15 packaged modules with local build outputs and checks their version strings and imported symbol CRCs. `check-board-off` compiles selected shared objects in an isolated directory with Vermeer disabled. These checks cannot establish that Android will boot or that a HAL works on hardware.

## AnyKernel3 packages

Split builds compile one kernel and produce both `AnyKernel3-vermeer-<mode>.zip` and `AnyKernel3-vermeer-<mode>-sukisu.zip` in the same output directory. The SukiSU package uses `ksu/ksuinit` and `ksu/kernelsu.ko`. Use `--no-ksu` if these files are unavailable. Menu choice `3` builds the SukiSU-only debug package (`out/debug-sukisu`), `4` the SukiSU-only release package (`out/release-sukisu`); `--sukisu` (alias `--ksu`) selects the SukiSU variant of the chosen or default mode. Use `images` for raw images only. `verify-boot` checks both init images by default. For direct Make calls use `VERMEER_DEBUG_SU=0` for plain only or `1` for SukiSU only. The ZIP carries individual payloads and tools. Building the static recovery helper requires `aarch64-linux-gnu-gcc` with static libc (`AK3_CC` overrides the compiler).

Use a compatible arm64 recovery and verify the ROM and firmware yourself. The installer checks the device, active slot, partition names, sizes and checksums. It reads all three active-slot images, updates the vendor trees and overlay, edits the current init ramdisk and replaces the kernel. It prepares all outputs before writing and compares each write. Existing signatures become invalid. Skyward Recovery keeps its own mounts. A 96 MiB OTA boot image may use a 192 MiB physical partition. Allow 592 MiB for backups and outputs plus unpacking space. Recovery decompresses and verifies `Image.xz` before use. The installer reads vermagic from the installed module’s ELF .modinfo section. It preserves existing KernelSU files when the KMI matches, ignoring the kernel patch level. For a different or unknown KMI, it verifies the original init hash before restoring init and removing the old module and configuration. The SukiSU package then installs its bundled module and init. The supplied KG6 pair is identified by SHA-256 and packaged with unresolved import warnings. Runtime loading remains unverified. Set `VERMEER_DRY_RUN=1` to prepare and hash outputs without writing partitions. Keep independent backups. Temporary copies support best-effort rollback on a write error and cannot protect against power loss. Standalone builds and OTA postinstall are unsupported for this installer.

## Debug access

Run `make -f build.mk debug-status` on an authorized device to check its Android build type, ADB UID and system `su` path. Use `ADB=adb.exe` when calling Windows platform tools from WSL. `debug-report` reads the current boot state. Both commands use existing permissions.

`make -f build.mk su`, `adb-root` and `adb-unroot` use the native services of a matching Android `userdebug` or `eng` system with `ro.debuggable=1`. The system must supply `su` or support root adbd. The official production `user` ROM remains unrooted with these images. Kernel diagnostics follow the build mode and are independent of KernelSU. The default build also enables `CONFIG_MAGIC_SYSRQ` and `CONFIG_XIAOMI_VERMEER_ALT_PSTORE`, which dumps the panic log ring buffer before panic stops other CPUs to rotating slots `/data/unencrypted/kmsg_panic_1.txt` through `/data/unencrypted/kmsg_panic_10.txt` (the `/data` slots live under `/data/unencrypted` because the device SELinux policy forbids creating regular files in the `/data` root) (up to ten logs kept across reboots, oldest recycled; `/metadata/kmsg_panic_1.txt` onward as fallback); see the Chinese guide for details and limitations. The kernel command line uses `console=ttyMSM0,115200n8 earlycon` instead of `console=ttynull` so early boot logs and Oops/panic output reach the debug UART (`serial0`, 115200 8N1) while keeping `a9c000.serial` bound for `sync_state()`. `boot.c` filters conflicting ABL `kasan=*` arguments (which otherwise disable KASAN after the built-in command line), but preserves ABL's `qcom_geni_serial.con_enabled=0` so ordinary runtime printks do not synchronously stall CPUs with IRQs disabled on the 115200 baud UART; Oops and panic output are still emitted.

## Maintain the port

Read [AGENTS.md](AGENTS.md) before each repair. The [upstream GKI configuration](arch/arm64/configs/gki_defconfig) is the base for nine [board fragments](arch/arm64/configs/vermeer/). The [platform directory](drivers/platform/xiaomi/vermeer/) owns boot policy and hardware coordination. [Board build files](vendor/xiaomi/vermeer/build/) own device configuration, external modules and packaging. The root `Makefile` remains the Linux Kbuild entry point.

For upstream contributions follow the [ACK patch requirements at this revision](https://android.googlesource.com/kernel/common/+/8591b9b10dc02509971fa67932853ada7342e29a/README.md) and [Linux submission guide](Documentation/process/submitting-patches.rst). See [COPYING](COPYING) and the individual source licenses.
