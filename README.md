# Redmi K70 kernel for Android 17

[中文构建指南](README.zh-CN.md) · [Board modules and HALs](vendor/xiaomi/vermeer/README.zh-CN.md) · [History](HISTORY.zh-CN.md) · [Maintenance rules](AGENTS.md)

This tree targets the Redmi K70 (Vermeer, Snapdragon 8 Gen 2 / SM8550). It uses [ACK android17-6.18-lts @ 9a2b741e3933](https://android.googlesource.com/kernel/common/+/9a2b741e393318774a1b39b2dbc293e0415e9219), 4 KiB pages and Android 17 KMI generation 6. The reference input is the full China OTA for **OS4.0.2.0.XNKCNXM**. Match the ROM, firmware and active slot before testing.

## Compare against ACK

The [LTS branch](https://android.googlesource.com/kernel/common/+/refs/heads/android17-6.18-lts) moves. The pinned snapshot still reports 6.18.70 and includes changes toward 6.18.71. Run `make -f build.mk check-vermeer` first. The published snapshot has the same tree as the linked commit.

```bash
ACK=ec47b3fc43412c3b70cda649d2e5b2d3fde1439b
git diff --stat "$ACK" --
git diff --diff-filter=M "$ACK" -- drivers kernel fs include
git ls-files --others --exclude-standard
```

Keep board policy in [the platform directory](drivers/platform/xiaomi/vermeer/). Use Android vendor hooks for supported decisions and existing tracepoints for observation. See the [maintenance rules](AGENTS.md) for callback lifetime and board-off checks.

Use `git diff --numstat --diff-filter=M "$ACK" -- drivers` for existing drivers and repeat with `--diff-filter=A` for additions. The [board guide](vendor/xiaomi/vermeer/README.zh-CN.md#驱动回调与回归检查) covers GT9916 input, SM8550 clocks, RPMh and FastRPC. The debug Android remoteproc hook records the state after crash handling. An offline processor can also reach that callback. Check firmware errors and the eventual processor state separately.

The Vermeer build uses built-in ARM SMMU, Qualcomm SCM, MSM KMS and Qualcomm DWC3. Keep those settings when testing secure playback, camera preview or USB suspend. The optional in-tree modem path needs both `CONFIG_QCOM_IPA=y` and `CONFIG_RMNET=y`. The default DDK image leaves them disabled. Test that path in a separate output directory using the [host checks](vendor/xiaomi/vermeer/scripts/README.zh-CN.md#可选-ipa-编译检查).

For GPU submission diagnostics, use the existing `drm_msm_gpu:msm_gpu_submit` tracepoint when available. Correlate the ring and submission ID with `msm_gpu_submit_retired` and the ioctl result. A submission event alone does not confirm completion. See the [board checks](vendor/xiaomi/vermeer/README.zh-CN.md#驱动回调与回归检查) for RPMh slot timeouts, FastRPC listeners, USB wake IRQs and protected scanout.

Use the [Vermeer Kconfig menu](drivers/platform/xiaomi/vermeer/Kconfig) for board peripherals. For the in-tree CAMSS driver, check both the machine compatible and the `qcom,sm8550-camss` node before diagnosing C-PHY setup or the `hf_0_mnoc` vote. The external camera modules have a separate configuration.

For sensor wake failures, check `smp2p-adsp/power/wakeup` under `/sys/bus/platform/devices`. The [board notifier](drivers/platform/xiaomi/vermeer/probe.c) enables wakeup after SMP2P binds when the node has `wakeup-source`. A successful bind can still leave wakeup disabled. Check for `failed to enable SMP2P wakeup` and follow the [suspend checks](vendor/xiaomi/vermeer/README.zh-CN.md#唤醒与休眠统计).

The built-in MSM driver uses `msm.dpu_use_virtual_planes=1` from the Vermeer command line for split scaling. Check the effective boot arguments if a 1080 × 2400 client target fails on the 1440 × 3200 panel. The [board display and clock checks](vendor/xiaomi/vermeer/README.zh-CN.md#显示颜色与启动时钟) cover SM8550 gamma replay, display clock handoff and the PCIe RC0 reference clock.

## Build and verify

Use a Linux or WSL Linux filesystem with working ownership, extended attributes and SELinux labels. Install the [kernel build dependencies](Documentation/process/changes.rst), GNU Make, a host C compiler, Python 3.11+, pahole, dtc, libfdt, lz4, kmod and [EROFS tools](tools/erofs/README.md). The build looks for Android Clang r596125 in `$HOME/toolchains` and may download a compiler if missing.

Run these commands from the repository root in Bash. Use a separate output directory for each ROM and mode.

```bash
ROM=/path/to/vermeer-full-ota.zip
args=(ROM_ZIP="$ROM" OUT_DIR=out/os402-debug)
make -f build.mk check-vermeer
./build.sh --debug --sukisu "${args[@]}"
./build.sh --debug --sukisu verify-boot verify-modules "${args[@]}"
make -f build.mk "${args[@]}" check-board-off
```

Use `--release` for the ordinary build and change the output directory in both commands. Use `--no-ksu` to omit SukiSU. A split build without a package selector produces both variants and needs `ksu/ksuinit` and `ksu/kernelsu.ko`. The [build wrapper](build.sh) also offers an interactive menu. The device Makefile is [build.mk](build.mk).

| Setting | Default for a full OTA |
| --- | --- |
| Kernel build suffix | `KBUILD_BUILD_VERSION=v2` |
| Compiler and modules | `LTO=thin`, `GKI_DDK_COMPAT=1` |
| Debug, boot log and KASAN | All three enabled in debug and disabled in release |
| Kiwi mode 1 | Off, available only for debug builds |
| Userdata initialization | Android only, after verifying mounted metadata, absent keys and zeroed userdata header, checkpoint and final block |

A build suffix is a label. Check `uname -r`, module versions and image hashes before comparing results. The [Wi-Fi sleep diagnostics](vendor/xiaomi/vermeer/kiwi-fast-pm.zh-CN.md) require a matching kernel and vendor overlay. The experimental fast suspend, L1SS override and clock retention controls default to off.

## Check artifacts before installation

Keep `boot.img`, `vendor_boot.img` and the corresponding init_boot image from the same build. The bootloader selects the slot. Both slots share userdata. Keep verified backups of the matching stock images. The outputs are unsigned and the build does not access the phone.

- `verify-boot` checks the image layout, first-stage fstab, module lists and board assets. With the DDK overlay and a matching `vendor.img`, it also checks the second-stage `/data` entries. The OS4.0.2.0.XNKCNXM fstab lists `f2fs` before `mifs`. Check the `fs_mgr` mount log for the type actually requested. The [Vermeer mifs alias](drivers/platform/xiaomi/vermeer/mifs.c) accepts only F2FS-compatible volumes. Mounted filesystems still report `f2fs`.
- Both OS4.0.2.0.XNKCNXM `/data` entries request `discard,gc_merge`. Only the `f2fs` entry requests `atgc`. Check `/proc/mounts` for the effective options. Real-time discard requires support from the mapped block device.
- For new F2FS volumes, pass `USERDATA_FSCOMPRESS=1` to the split DDK build and `verify-boot` with a matching `vendor.img`. This adds `fscompress` to the second-stage Android flags for both userdata entries. It leaves automatic formatting disabled by default and does not convert existing volumes. Check `vold.has_compress` for the request and the mounted volume’s `features` for actual support. Recovery may use different format options.
- Use a matching Skyward 0.7 recovery with its own startup scripts. The vendor_boot overlay no longer ships recovery services.
- `verify-modules` checks the 22 overlay modules, including seven WLAN modules, against the local build, including vermagic and imported symbol CRCs.
- `check-board-off` compiles selected shared objects with Vermeer disabled. Boot, decryption, OTA and device behavior still require separate validation.

For recovery installation read the [AnyKernel3 guide](vendor/xiaomi/vermeer/anykernel/README.md). Packaging cannot establish SukiSU runtime compatibility. For Android debugging use `make -f build.mk debug-status` on an authorized device. Set `ADB=adb.exe` for Windows platform tools from WSL. Native root services require a compatible Android debug system.

## Maintain the port

Start with [AGENTS.md](AGENTS.md). The [ten board fragments](arch/arm64/configs/vermeer/) extend [gki_defconfig](arch/arm64/configs/gki_defconfig). Keep device policy in [platform drivers](drivers/platform/xiaomi/vermeer/) and packaging in [board build files](vendor/xiaomi/vermeer/build/). The root Makefile remains the upstream Kbuild entry point.

For upstream work see [ACK patch requirements](https://android.googlesource.com/kernel/common/+/9a2b741e393318774a1b39b2dbc293e0415e9219/README.md) and [Linux submission guidelines](Documentation/process/submitting-patches.rst). See [COPYING](COPYING) and individual source licenses.
