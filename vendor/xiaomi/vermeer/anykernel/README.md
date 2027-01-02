# Vermeer AnyKernel3 recovery package

[ACK android17-6.18-lts @ 9a2b741e3933](https://android.googlesource.com/kernel/common/+/9a2b741e393318774a1b39b2dbc293e0415e9219) · [AGENTS.md](../../../../AGENTS.md)

Build all three images from one kernel tree and ROM. Run `verify-boot` and, in DDK mode, `verify-modules` with the packaging options before installation.

Build from the [repository root](../../../../README.md). The [packager](../scripts/anykernel.py) selects files explicitly. Use `--sukisu` to include the local module and init, or `--no-ksu` to omit them. Keep the package, build options and checksums together.

## Before installation

Use a compatible arm64 recovery. Confirm the ROM, firmware and active slot, and keep independent backups of boot, vendor_boot and init_boot from this slot. Allow about 592 MiB for temporary copies and outputs on the reference layout, plus unpacking space. Existing signatures become invalid.

1. [anykernel.sh](anykernel.sh) checks Vermeer, active-slot properties, target partitions and payload checksums. It rejects OTA postinstall and unqualified partition names.
2. The installer copies all three partitions and verifies the backups. [patch.sh](tools/patch.sh) prepares the ramdisk and uses the [native patcher](../scripts/native/patch_boot.c) to read module vermagic and rebuild Android v4 images with libfdt.
3. A matching KMI allows existing KernelSU files to be retained across kernel patch levels. For an incompatible or unknown KMI, the installer checks the original init before removing the old integration. The SukiSU variant then installs its bundled files. Verify runtime loading separately.
4. With `VERMEER_DRY_RUN=1` in the installer environment, preparation ends after hashing the images. Otherwise each write is compared with its output. If restoration fails, verify all three partitions before rebooting. Temporary rollback cannot protect against power loss.

## Sources and licensing

The [AnyKernel3 scripts and license](https://github.com/osm0sis/AnyKernel3/tree/41f04bdb4ee30a44e429c2c1131d5e8bb32b15f1) come from osm0sis. The recovery entry point prefers recovery system tools and skips system remounts to keep Skyward getprop available. The core script has trailing whitespace stripped. The [arm64 BusyBox executable](https://github.com/osm0sis/AnyKernel3/blob/cc7d2cee9b1b4298f6ab8666eb4486dea342748c/busybox) comes from the upstream `arm64-tools` branch. See [LICENSE](LICENSE) for credits, source links and redistribution terms. The arm64 magiskboot executable uses the same arm64-tools revision as BusyBox.
