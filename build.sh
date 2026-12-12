#!/usr/bin/env bash
set -euo pipefail

root=$(cd -- "$(dirname -- "$0")" && pwd -P)
source="$root/kernel"
out=${OUT_DIR:-"$root/out"}
mkdir -p "$out"
out=$(cd -- "$out" && pwd -P)
assets="$source/vermeer-assets"

if [[ -L "$out/vermeer-assets" ]]; then
    [[ $(realpath "$out/vermeer-assets") == "$assets" ]]
elif [[ -e "$out/vermeer-assets" ]]; then
    echo 'The output directory has a conflicting vermeer-assets entry' >&2
    exit 1
else
    ln -s "$assets" "$out/vermeer-assets"
fi

if [[ ! -e "$out/.config" ]]; then
    cp "$root/reference/original.config" "$out/.config"
    "$source/scripts/config" --file "$out/.config" --set-str INITRAMFS_SOURCE vermeer-assets/initramfs.cpio.gz
fi

export KBUILD_BUILD_VERSION=270
export KBUILD_BUILD_TIMESTAMP=${KBUILD_BUILD_TIMESTAMP:-'Fri Dec 11 17:15:46 CST 2026'}
export KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-vermeer}
export KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-build}
args=( -C "$source" O="$out" ARCH=arm64 LLVM="${LLVM:--22}" )
make "${args[@]}" olddefconfig
targets=(Image)
if [[ ${BUILD_MODULES:-0} == 1 ]]; then
    targets+=(modules)
fi
make "${args[@]}" -j"${JOBS:-$(nproc)}" "${targets[@]}"
python3 "$root/pack_boot_v4.py" "$root/reference/boot-header-v4.bin" \
    "$out/arch/arm64/boot/Image" "$out/boot.img"
sha256sum "$out/boot.img"
