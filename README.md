# Redmi K70 (vermeer) 6.18 kernel port

The verified toolchain was Ubuntu Clang 22.1.2: `clang-22`, `ld.lld-22`, and version-suffixed LLVM tools. Kbuild was invoked with `ARCH=arm64 LLVM=-22`; it was not a bare, unspecified `make`. Install with `sudo apt install clang-22 lld-22 llvm-22 gcc-aarch64-linux-gnu bc bison flex libssl-dev libelf-dev libdw-dev pahole device-tree-compiler`.

The boot image contains only a compiled Image, not recoverable source. This repository stores the source-side port files and exact reproducibility notes; provide the matching ACK checkout as `KERNEL_SRC`.

## Build and clean

```sh
make -C "$KERNEL_SRC" mrproper
./build.sh "$KERNEL_SRC" out
```

The final tested header-v4 command line was:

```text
androidboot.dynamic_partitions=true androidboot.slot_suffix=_a androidboot.hardware=qcom androidboot.force_super_partition=super androidboot.fstab_suffix=vermeer androidboot.boot_devices=soc/1d84000.ufshc allow_mismatched_32bit_el0 androidboot.bootdevice=1d84000.ufshc
```

Embedded kernel command line:

```text
console=ttynull bootconfig rdinit=/vermeer-raminit ignore_loglevel printk.devkmsg=on panic=35 androidboot.hardware=qcom androidboot.dynamic_partitions=true androidboot.slot_suffix=_a androidboot.force_super_partition=super androidboot.fstab_suffix=vermeer allow_mismatched_32bit_el0 androidboot.bootdevice=1d84000.ufshc androidboot.boot_devices=soc/1d84000.ufshc
```

The minimal initramfs is embedded with `CONFIG_INITRAMFS_SOURCE`; it contains `/vermeer-raminit`, staged EROFS fstab override data, and stock first-stage `init.real`. Build a cpio list with:

```sh
printf '%s\n' 'file /vermeer-raminit vermeer-raminit 0755 0 0' > "$OUT/initramfs.list"
printf '%s\n' 'file /init.real init.real 0755 0 0' >> "$OUT/initramfs.list"
make -C "$KERNEL_SRC" O="$OUT" CONFIG_INITRAMFS_SOURCE="$OUT/initramfs.list" Image
```

Pack the verified Android v4 header with:

```sh
python3 pack_boot.py --kernel "$OUT/arch/arm64/boot/Image" --template /path/to/boot_fbcon.img --cmdline "androidboot.dynamic_partitions=true androidboot.slot_suffix=_a androidboot.hardware=qcom androidboot.force_super_partition=super androidboot.fstab_suffix=vermeer androidboot.boot_devices=soc/1d84000.ufshc allow_mismatched_32bit_el0 androidboot.bootdevice=1d84000.ufshc" --output boot-6.18.32-vermeer-Yawn.img
```

This is equivalent to `mkbootimg --header_version 4 --kernel Image` with a zero-length external ramdisk. `out/` and `*.img` are ignored by Git.
