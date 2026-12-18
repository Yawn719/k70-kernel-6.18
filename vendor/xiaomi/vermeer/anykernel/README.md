# Vermeer AnyKernel3 template

The [AnyKernel3 scripts and license](https://github.com/osm0sis/AnyKernel3/tree/41f04bdb4ee30a44e429c2c1131d5e8bb32b15f1) come from osm0sis. The recovery entry point prefers recovery system tools and skips system remounts to keep Skyward getprop available. The core script has trailing whitespace stripped. The [arm64 BusyBox executable](https://github.com/osm0sis/AnyKernel3/blob/cc7d2cee9b1b4298f6ab8666eb4486dea342748c/busybox) comes from the upstream `arm64-tools` branch. See [LICENSE](LICENSE) for credits, source links and redistribution terms.

The board-specific `anykernel.sh` uses AK3 device and slot detection. The arm64 `magiskboot` executable is from the same `arm64-tools` revision as BusyBox. `tools/patch.sh` edits the current ramdisk. `../scripts/patch_boot.c` builds the three v4 images from the backups with the kernel tree’s libfdt. `../scripts/anykernel.py` selects the packaged files explicitly.
