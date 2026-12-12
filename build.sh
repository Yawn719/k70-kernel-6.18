#!/usr/bin/env bash
set -euo pipefail

# ============================================================
#  Vermeer (Redmi K70 / SM8550) kernel 6.18.32 build
#  - toolchain: Google AOSP clang r596125 (LLVM 22.0.2), fetched on demand
#  - config:    arch/arm64/configs/vermeer_defconfig
#               + arch/arm64/configs/fragments/*.config (per-subsystem drivers)
#  - output:    out/arch/arm64/boot/Image, out/boot.img, out/init_boot.img
# ============================================================

# ------------------------- knobs ----------------------------
TARGET_AOSP_CLANG="clang-r596125"
TARGET_LLVM_MAJOR=22
AOSP_CLANG_REPO="https://android.googlesource.com/platform/prebuilts/clang/host/linux-x86"
TOOLCHAIN_ROOT="${TOOLCHAIN_ROOT:-$HOME/toolchains}"
CLANG_DIR="${TOOLCHAIN_ROOT}/${TARGET_AOSP_CLANG}"

root=$(cd -- "$(dirname -- "$0")" && pwd -P)
GKI_DDK_COMPAT=${GKI_DDK_COMPAT:-1}
out="${OUT_DIR:-$root/out}"
mkdir -p "$out"
out=$(cd -- "$out" && pwd -P)

CFG_DIR="$root/arch/arm64/configs"
DEFCONFIG="$CFG_DIR/vermeer_defconfig"
FRAGMENTS=("$CFG_DIR"/fragments/*.config)

JOBS=${JOBS:-$(nproc)}
BUILD_MODULES=${BUILD_MODULES:-0}
BUILD_LOG=${BUILD_LOG:-$root/build.log}
export LOCALVERSION="${LOCALVERSION-}"

export KBUILD_BUILD_VERSION=${KBUILD_BUILD_VERSION:-270}
export KBUILD_BUILD_TIMESTAMP=${KBUILD_BUILD_TIMESTAMP:-'Fri Dec 11 17:15:46 CST 2026'}
export KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-vermeer}
export KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-build}
# Android 17 DDK ABI 兼容构建的版本号：DDK KMI 前缀 + vermeer 构建号，可用 DDK_LOCALVERSION 覆盖
ddk_kmi=$(sed -n 's/^KMI_GENERATION=\([0-9][0-9]*\)$/\1/p' "$root/build.config.constants")
DDK_KERNEL_LOCALVERSION=${DDK_LOCALVERSION:--android17-${ddk_kmi}-4k-vermeer-${KBUILD_BUILD_VERSION}}

# ------------------------------------------------------------

exec > >(tee "$BUILD_LOG") 2>&1

llvm_major() {
    local v
    v="$("$1" --version 2>/dev/null | sed -nE 's/^.*clang version ([0-9]+)\..*/\1/p')"
    echo "${v:-0}"
}

log() { echo -e "\033[1;36m==>\033[0m $*"; }

# ----------------------- toolchain --------------------------
mkdir -p "$TOOLCHAIN_ROOT"
export PATH="$CLANG_DIR/bin:$PATH"
if [[ -z "${EROFS_TOOLS:-}" ]]; then
    if [[ -x "$root/tools/erofs/bin/fsck.erofs" ]]; then
        EROFS_TOOLS="$root/tools/erofs"
    else
        EROFS_TOOLS=/root/tools/erofs
    fi
fi
if [[ "$GKI_DDK_COMPAT" == 1 ]] && ! command -v fsck.erofs >/dev/null 2>&1; then
    if [[ -d "$EROFS_TOOLS/bin" ]]; then
        export PATH="$EROFS_TOOLS/bin:$PATH"
        export LD_LIBRARY_PATH="$EROFS_TOOLS/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    elif command -v apt-get >/dev/null 2>&1; then
        log "erofs-utils not found; installing it with apt"
        apt-get update -qq >/dev/null 2>&1 || true
        apt-get install -y -qq erofs-utils >/dev/null 2>&1 || true
    fi
fi
if [[ "$GKI_DDK_COMPAT" == 1 ]] && { ! command -v fsck.erofs >/dev/null 2>&1 || ! command -v mkfs.erofs >/dev/null 2>&1; }; then
    echo "ERROR: this build needs erofs-utils (fsck.erofs/mkfs.erofs)." >&2
    echo "       Install erofs-utils, or point EROFS_TOOLS at a directory with bin/ and lib/." >&2
    exit 1
fi

if [[ ! -x "$CLANG_DIR/bin/clang" ]]; then
    if command -v clang &>/dev/null && [[ "$(llvm_major "$(command -v clang)")" -ge "$TARGET_LLVM_MAJOR" ]]; then
        log "system clang $(clang --version | head -1) is >= $TARGET_LLVM_MAJOR, using it"
    else
        log "fetching AOSP $TARGET_AOSP_CLANG (sparse clone, tree-only)"
        tmp=$(mktemp -d)
        git clone --depth 1 --filter=tree:0 --sparse "$AOSP_CLANG_REPO" "$tmp"
        ( cd "$tmp" && git sparse-checkout set "$TARGET_AOSP_CLANG" && git checkout )
        [[ -d "$tmp/$TARGET_AOSP_CLANG" ]] || { echo "ERROR: $TARGET_AOSP_CLANG not in repo"; rm -rf "$tmp"; exit 1; }
        rm -rf "$CLANG_DIR"; mkdir -p "$CLANG_DIR"
        cp -r "$tmp/$TARGET_AOSP_CLANG"/* "$CLANG_DIR"/
        rm -rf "$tmp"
        log "clang $(llvm_major "$CLANG_DIR/bin/clang") installed at $CLANG_DIR"
    fi
else
    log "using cached toolchain $CLANG_DIR ($(llvm_major "$CLANG_DIR/bin/clang"))"
fi

# ------------------------- ccache ---------------------------
# Use ccache's built-in default cache directory (~/.cache/ccache or ~/.ccache);
# no CCACHE_DIR override here so a user-exported CCACHE_DIR still wins.
if command -v ccache &>/dev/null; then
    log "ccache enabled (cache_dir: $(ccache -k cache_dir 2>/dev/null || echo default))"
    export CCACHE_COMPRESS=1
    CCP="ccache "
else
    CCP=""
fi

export ARCH=arm64
export LLVM=1
export LLVM_IAS=1
export CROSS_COMPILE=aarch64-linux-gnu-
export CC="${CCP}clang" CXX="${CCP}clang++" LD="${CCP}ld.lld"
export O="$out"

cd "$root"

# vermeer driver sources use .incbin with a path relative to the build tree;
# r4's script solved it with a symlink inside the output directory.
assets="$root/vermeer-assets"
if [[ "$GKI_DDK_COMPAT" == 1 && -f "$out/gki-ddk-assets/vendor-overlay.erofs" ]]; then
    assets="$out/gki-ddk-assets"
fi
if [[ -L "$out/vermeer-assets" ]]; then
    ln -sfn -- "$assets" "$out/vermeer-assets"
elif [[ -e "$out/vermeer-assets" ]]; then
    echo "ERROR: $out/vermeer-assets exists and is not a symlink" >&2; exit 1
else
    ln -s -- "$assets" "$out/vermeer-assets"
fi

log "merging config: vermeer_defconfig + $(ls -1 "$CFG_DIR"/fragments/*.config | wc -l) fragments"
cat "$DEFCONFIG" "${FRAGMENTS[@]}" > "$out/.config"
if [[ "$GKI_DDK_COMPAT" == 1 ]]; then
    log "aligning KASAN, KCFI and vermagic with the generic Android 17 DDK"
    "$root/scripts/config" --file "$out/.config" -e KASAN -e KASAN_HW_TAGS \
        -e CFI_ICALL_NORMALIZE_INTEGERS \
        --set-val LOG_BUF_SHIFT "${LOG_BUF_SHIFT:-21}" \
        --set-str LOCALVERSION "$DDK_KERNEL_LOCALVERSION"
    cmdline=$(sed -n 's/^CONFIG_CMDLINE="\(.*\)"$/\1/p' "$out/.config")
    if [[ "$cmdline" != *kasan=off* ]]; then
        "$root/scripts/config" --file "$out/.config" --set-str CMDLINE "$cmdline kasan=off"
    fi
fi
make -s -C "$root" O="$out" ARCH=arm64 LLVM=1 olddefconfig
if [[ "$GKI_DDK_COMPAT" == 1 ]]; then
    for option in KASAN_HW_TAGS CFI_ICALL_NORMALIZE_INTEGERS; do
        grep -qx "CONFIG_$option=y" "$out/.config" || { echo "ERROR: CONFIG_$option is required" >&2; exit 1; }
    done
    grep -qx "CONFIG_LOG_BUF_SHIFT=${LOG_BUF_SHIFT:-21}" "$out/.config" || {
        echo "ERROR: CONFIG_LOG_BUF_SHIFT must be ${LOG_BUF_SHIFT:-21}" >&2; exit 1; }
    ddk_release="$(make -s -C "$root" kernelversion)$DDK_KERNEL_LOCALVERSION"
    localversion=$(sed -n 's/^CONFIG_LOCALVERSION="\(.*\)"$/\1/p' "$out/.config")
    [[ "$(make -s -C "$root" kernelversion)$localversion" == "$ddk_release" ]] || {
        echo "ERROR: kernel LOCALVERSION '$localversion' does not match the DDK vermagic" >&2; exit 1; }
fi

targets=(Image)
if [[ "$BUILD_MODULES" == 1 ]]; then
    targets+=(modules)
elif [[ "$GKI_DDK_COMPAT" == 1 ]]; then
    targets+=(modules_prepare)
fi
log "building: ${targets[*]} (-j$JOBS)"
make -C "$root" O="$out" ARCH=arm64 LLVM=1 -j"$JOBS" "${targets[@]}"

if [[ "$GKI_DDK_COMPAT" == 1 && "$BUILD_MODULES" != 1 && -f "$out/vmlinux.symvers" ]]; then
    # modpost warns when the kernel output has no Module.symvers; vmlinux.symvers
    # carries the same exported symbols and CRCs for the external module builds.
    cp -f "$out/vmlinux.symvers" "$out/Module.symvers"
fi
if [[ "$GKI_DDK_COMPAT" == 1 ]]; then
    log "rebuilding the vendor overlay modules with the generic DDK ABI"
    bash "$root/external-modules/build-gki-ddk-overlay.sh" "$root" "$out" "$JOBS"
    ln -sfn -- "$out/gki-ddk-assets" "$out/vermeer-assets"
    make -C "$root" O="$out" ARCH=arm64 LLVM=1 -j"$JOBS" Image
    release=$(cat "$out/include/config/kernel.release")
    [[ "$release" == "$ddk_release" ]] || {
        echo "ERROR: kernel release $release does not match the DDK vermagic $ddk_release" >&2; exit 1; }
    log "DDK-compatible rebuild: $release (kasan=off at runtime)"
fi

KERNEL_IMG="$out/arch/arm64/boot/Image"
[[ -f "$KERNEL_IMG" ]] || { echo "ERROR: missing $KERNEL_IMG"; exit 1; }

symvers="$out/vmlinux.symvers"
if [[ "$BUILD_MODULES" == 1 ]]; then
    symvers="$out/Module.symvers"
fi
if [[ -z "${KSU_INIT:-}${KSU_MODULE:-}" && -f "$root/ksu/ksuinit" && -f "$root/ksu/kernelsu.ko" ]]; then
    KSU_INIT="$root/ksu/ksuinit"
    KSU_MODULE="$root/ksu/kernelsu.ko"
    log "using KernelSU files from $root/ksu"
fi
init_boot_name=init_boot.img
ksu_pack_args=()
if [[ -n "${KSU_INIT:-}${KSU_MODULE:-}" ]]; then
    : "${KSU_INIT:?Set KSU_INIT with KSU_MODULE}"
    : "${KSU_MODULE:?Set KSU_MODULE with KSU_INIT}"
    ksu_pack_args+=(--ksu-init "$KSU_INIT" --ksu-module "$KSU_MODULE" --skip-ksu-symbol-check)
    init_boot_name=init_boot-kernelsu.img
fi

log "packing boot.img and init_boot.img (Android boot header v4)"
pack_dir=$(mktemp -d "$out/.boot-pack.XXXXXXXX")
trap 'rm -f -- "$pack_dir/boot.img" "$pack_dir/init_boot.img" "$pack_dir/ramdisk.lz4"; rmdir -- "$pack_dir"' EXIT
ramdisk_args=(--legacy "$root/vermeer-assets/initramfs.cpio.gz"
    --kernel-release "$(cat "$out/include/config/kernel.release")"
    --symvers "$symvers" --output "$pack_dir/ramdisk.lz4" "${ksu_pack_args[@]}")
if [[ -n "${INIT_BOOT_BASE:-}" ]]; then
    ramdisk_args+=(--base-init-boot "$INIT_BOOT_BASE")
fi
python3 "$root/prepare_init_boot.py" "${ramdisk_args[@]}"
boot_pad_args=()
if [[ "$GKI_DDK_COMPAT" == 1 ]]; then
    boot_pad_args+=(--pad-to "${BOOT_IMAGE_SIZE:-100663296}")
fi
python3 "$root/pack_boot_v4.py" "$root/reference/boot-header-v4.bin" \
    "${boot_pad_args[@]}" "$KERNEL_IMG" "$pack_dir/boot.img"
python3 "$root/pack_boot_v4.py" "$root/reference/boot-header-v4.bin" \
    - "$pack_dir/init_boot.img" --ramdisk "$pack_dir/ramdisk.lz4"
mv -f -- "$pack_dir/boot.img" "$out/boot.img"
mv -f -- "$pack_dir/init_boot.img" "$out/$init_boot_name"

if [[ "$BUILD_MODULES" == 1 ]]; then
    MOD_OUT="$out/modules"
    rm -rf "$MOD_OUT"; mkdir -p "$MOD_OUT"
    make -C "$root" O="$out" ARCH=arm64 LLVM=1 \
        INSTALL_MOD_PATH="$MOD_OUT" INSTALL_MOD_STRIP=1 modules_install
fi

log "done"
echo "  Image : $KERNEL_IMG ($(stat -c %s "$KERNEL_IMG") bytes)"
echo "  boot  : $out/boot.img ($(stat -c %s "$out/boot.img") bytes)"
[[ "$BUILD_MODULES" == 1 ]] && echo "  mods  : $out/modules"
echo "  init_boot: $out/$init_boot_name ($(stat -c %s "$out/$init_boot_name") bytes)"
sha256sum "$out/boot.img" "$out/$init_boot_name"
