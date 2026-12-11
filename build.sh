#!/usr/bin/env bash
set -eu
SRC=$(realpath "${1:?usage: ./build.sh KERNEL_SRC [OUT]}")
OUT=$(realpath -m "${2:-out}")
LLVM=${LLVM:--22}
JOBS=${JOBS:-$(nproc)}
FRAGMENT=${FRAGMENT:-"$PWD/vermeer-android17.fragment"}
command -v clang${LLVM} >/dev/null
command -v ld.lld${LLVM} >/dev/null
test "$(make -s -C "$SRC" ARCH=arm64 LLVM="$LLVM" kernelversion | cut -d. -f1,2)" = 6.18
make -C "$SRC" mrproper
mkdir -p "$OUT"
make -C "$SRC" ARCH=arm64 LLVM="$LLVM" O="$OUT" gki_defconfig
if [ -f "$FRAGMENT" ]; then KCONFIG_CONFIG="$OUT/.config" "$SRC/scripts/kconfig/merge_config.sh" -m -O "$OUT" "$OUT/.config" "$FRAGMENT"; fi
make -C "$SRC" ARCH=arm64 LLVM="$LLVM" O="$OUT" olddefconfig
make -C "$SRC" ARCH=arm64 LLVM="$LLVM" O="$OUT" -j"$JOBS" Image
cp "$OUT/arch/arm64/boot/Image" "$OUT/Image-vermeer-6.18"
sha256sum "$OUT/Image-vermeer-6.18"
