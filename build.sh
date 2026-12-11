#!/bin/sh
set -eu
SRC=${1:?usage: ./build.sh KERNEL_SRC [OUT]}
OUT=${2:-out}
make -C "$SRC" mrproper
mkdir -p "$OUT"
make -C "$SRC" O="$OUT" olddefconfig
make -C "$SRC" O="$OUT" -j"${JOBS:-4}" Image
echo "Image: $OUT/arch/arm64/boot/Image"
