#!/bin/bash
set -euo pipefail

# ===================== CONFIG =====================
TARGET_AOSP_CLANG="clang-r596125"   # LLVM 22.0.2
TARGET_LLVM_MAJOR=22
AOSP_CLANG_REPO="https://android.googlesource.com/platform/prebuilts/clang/host/linux-x86"
TOOLCHAIN_ROOT="${HOME}/toolchains"
CLANG_DIR="${TOOLCHAIN_ROOT}/${TARGET_AOSP_CLANG}"

SRC_DIR="$PWD"
DEFCONFIG="gki_defconfig"
ARCH="arm64"
JOBS="$(nproc)"

PACK_SCRIPT="${SRC_DIR}/pack_boot_v4.py"
BOOT_TEMPLATE="${SRC_DIR}/templates/boot_v4_template.img"   # stock boot header (4096B) from vermeer boot_a.img
BOOT_PART_SIZE=$((0x6000000))   # 96 MiB
BOOT_CMDLINE=""   # keep empty to match stock vermeer boot.img; add earlycon here only for debug
OUT_DIR="${SRC_DIR}/out"
CCACHE_DIR="${HOME}/.ccache/kernel-k70"
BUILD_LOG="${SRC_DIR}/build.log"
# ==================================================

exec > >(tee "${BUILD_LOG}") 2>&1

llvm_major() {
    local ver
    ver="$("$1" --version 2>/dev/null | sed -nE 's/^.*clang version ([0-9]+)\..*/\1/p')"
    echo "${ver:-0}"
}

mkdir -p "${TOOLCHAIN_ROOT}"
mkdir -p "${CCACHE_DIR}"

echo "🧹 Clean out directory: ${OUT_DIR}"
rm -rf "${OUT_DIR}"
mkdir -p "${OUT_DIR}"

CLANG_BIN=""
# 1. 优先系统 PATH 内符合版本的 clang
if command -v clang &>/dev/null; then
    v=$(llvm_major clang)
    if [[ "${v}" -ge "${TARGET_LLVM_MAJOR}" ]]; then
        echo "✅ Using system clang, major: ${v}"
        CLANG_BIN="$(command -v clang)"
        CLANG_DIR="$(dirname "$(dirname "${CLANG_BIN}")")"
    fi
fi

# 2. 检查本地缓存好的目标 Google clang
if [[ -z "${CLANG_BIN:-}" ]]; then
    if [[ -x "${CLANG_DIR}/bin/clang" ]]; then
        v=$(llvm_major "${CLANG_DIR}/bin/clang")
        if [[ "${v}" -ge "${TARGET_LLVM_MAJOR}" ]]; then
            echo "✅ Using cached ${TARGET_AOSP_CLANG}, major: ${v}"
        else
            echo "⚠️ Cached toolchain invalid / version too old, removing..."
            rm -rf "${CLANG_DIR}"
        fi
    fi
fi

# 3. 拉取 AOSP ${TARGET_AOSP_CLANG}
if [[ ! -x "${CLANG_DIR}/bin/clang" ]]; then
    echo "📥 Fetching AOSP ${TARGET_AOSP_CLANG} (sparse tree-only fetch)"
    TMP_CLONE="$(mktemp -d)"
    git clone --depth 1 --filter=tree:0 --sparse \
        "${AOSP_CLANG_REPO}" "${TMP_CLONE}"
    (
        cd "${TMP_CLONE}"
        git sparse-checkout set "${TARGET_AOSP_CLANG}"
        git checkout
    )
    SRC_SUB="${TMP_CLONE}/${TARGET_AOSP_CLANG}"
    if [[ ! -d "${SRC_SUB}" ]]; then
        echo "❌ Error: ${TARGET_AOSP_CLANG} not found in repo"
        rm -rf "${TMP_CLONE}"
        exit 1
    fi
    # 复制，避免跨设备 mv 失败
    rm -rf "${CLANG_DIR}"
    mkdir -p "${CLANG_DIR}"
    cp -r "${SRC_SUB}"/* "${CLANG_DIR}/"
    rm -rf "${TMP_CLONE}"

    v=$(llvm_major "${CLANG_DIR}/bin/clang")
    if [[ "${v}" -lt "${TARGET_LLVM_MAJOR}" ]]; then
        echo "❌ ERROR: ${TARGET_AOSP_CLANG} major version ${v} < ${TARGET_LLVM_MAJOR}"
        exit 1
    fi
    echo "✅ Fetched ${TARGET_AOSP_CLANG}, clang major: ${v}"
fi

export PATH="${CLANG_DIR}/bin:${PATH}"

# ccache
if command -v ccache &>/dev/null; then
    echo "✅ ccache found, enabling cache"
    export CCACHE_DIR
    export CCACHE_COMPRESS=1
    CC_PREFIX="ccache"
else
    echo "⚠️ ccache not installed, build without cache"
    CC_PREFIX=""
fi

export ARCH="${ARCH}"
export LLVM=1
export LLVM_IAS=1
export CROSS_COMPILE=aarch64-linux-gnu-
export O="${OUT_DIR}"

export CC="${CC_PREFIX} clang"
export CXX="${CC_PREFIX} clang++"
export LD="${CC_PREFIX} ld.lld"

cd "${SRC_DIR}" || exit 1

echo "=== Toolchain info ==="
clang --version
if [[ -n "${CC_PREFIX}" ]]; then
    ccache --version
fi
echo "======================="

make -j"${JOBS}" "${DEFCONFIG}" O="${O}"
make -j"${JOBS}" O="${O}"
make -j"${JOBS}" modules O="${O}"

MOD_OUT="${OUT_DIR}/modules"
rm -rf "${MOD_OUT}"
mkdir -p "${MOD_OUT}"
make modules_install INSTALL_MOD_PATH="${MOD_OUT}" O="${O}" INSTALL_MOD_STRIP=1

KERNEL_IMG="${O}/arch/${ARCH}/boot/Image"
if [[ ! -f "${KERNEL_IMG}" ]]; then
    echo "ERROR: Missing kernel Image"
    exit 1
fi

if [[ ! -f "${PACK_SCRIPT}" ]]; then
    echo "ERROR: ${PACK_SCRIPT} not found"
    exit 1
fi

if [[ ! -f "${BOOT_TEMPLATE}" ]]; then
    echo "ERROR: ${BOOT_TEMPLATE} not found"
    exit 1
fi

BOOT_IMG="${OUT_DIR}/boot.img"
python3 "${PACK_SCRIPT}" \
    --kernel "${KERNEL_IMG}" \
    --template "${BOOT_TEMPLATE}" \
    --cmdline "${BOOT_CMDLINE}" \
    --output "${BOOT_IMG}"

# pad to the real boot partition size, otherwise stale AVB footer of the old
# image stays behind the new one and the bootloader may fail verification
BOOT_SIZE="$(stat -c %s "${BOOT_IMG}")"
if [[ "${BOOT_SIZE}" -gt "${BOOT_PART_SIZE}" ]]; then
    echo "ERROR: boot.img (${BOOT_SIZE}) larger than partition (${BOOT_PART_SIZE})"
    exit 1
fi
if [[ "${BOOT_SIZE}" -lt "${BOOT_PART_SIZE}" ]]; then
    truncate -s "${BOOT_PART_SIZE}" "${BOOT_IMG}"
fi

echo -e "\n🎉 Build finished"
echo "Kernel: ${KERNEL_IMG}"
echo "Modules: ${MOD_OUT}"
echo "boot.img: ${BOOT_IMG}"
echo "Build log: ${BUILD_LOG}"
if [[ -n "${CC_PREFIX}" ]]; then
    echo -e "\nccache stats:"
    ccache -s
fi
