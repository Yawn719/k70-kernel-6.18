#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")" && pwd -P)

mode=
ksu=
while (( $# )); do
    case $1 in
        --release|--debug) mode=${1#--} ;;
        --ksu|--sukisu) ksu=1 ;;
        --no-ksu) ksu=0 ;;
        *) break ;;
    esac
    shift
done

# Keep explicit settings and non-build targets usable without a prompt.
prompt=1
rom_dir=${ROM_DIR-rom-images}

for arg in "$@"; do
    case $arg in
        VERMEER_DEBUG_SU=*|KSU_INIT=*|KSU_MODULE=*) prompt=0 ;;
        VERMEER_DEBUG=*|VERMEER_BOOT_LOG=*|VERMEER_KASAN=*) prompt=0 ;;
        ROM_DIR=*) rom_dir=${arg#*=} ;;
        VENDOR_BOOT_BASE=*) VENDOR_BOOT_BASE=${arg#*=} ;;
        *=*|all|config|kernel|vendor-modules|overlay|image|images|anykernel) ;;
        *) prompt=0 ;;
    esac
done
if [[ -z $mode && -z $ksu && -t 0 && $prompt == 1 && ! -v VERMEER_DEBUG && ! -v VERMEER_BOOT_LOG && ! -v VERMEER_KASAN ]]; then
    printf '%s\n' '请选择编译版本' \
        '  1) 调试版（默认，开启诊断、启动日志和 KASAN，生成双包）' \
        '  2) 普通版（关闭诊断和 KASAN，生成双包）' \
        '  3) 调试版（仅 SukiSU）' \
        '  4) 普通版（仅 SukiSU）' >&2
    while true; do
        read -r -p '输入 1 到 4，按 q 取消 [1] > ' choice || exit 1
        case $choice in
            1|'') mode=debug; break ;;
            2) mode=release; break ;;
            3) mode=debug; ksu=1; break ;;
            4) mode=release; ksu=1; break ;;
            q|Q) exit 0 ;;
            *) echo '无效选择，请重新输入。' >&2 ;;
        esac
    done
fi

if [[ $ksu ]]; then
    set -- "VERMEER_DEBUG_SU=$ksu" "$@"
    mode=${mode:-debug}
fi
if [[ -n $mode ]]; then
    debug=0
    kasan=0
    boot_log=0
    if [[ $mode == debug ]]; then
        debug=1
        kasan=1
        if [[ -n ${VENDOR_BOOT_BASE-$rom_dir} ]]; then
            boot_log=1
        fi
    fi
    suffix=
    if [[ $ksu == 1 ]]; then suffix=-sukisu; fi
    # GNU Make gives later command-line assignments precedence over these defaults.
    set -- "OUT_DIR=${OUT_DIR-$root/out/$mode$suffix}" "VERMEER_DEBUG=${VERMEER_DEBUG-$debug}" \
        "VERMEER_BOOT_LOG=${VERMEER_BOOT_LOG-$boot_log}" "VERMEER_KASAN=${VERMEER_KASAN-$kasan}" "$@"
fi
make -f "$root/build.mk" -j"${JOBS:-$(nproc)}" "$@" 2>&1 | tee "${BUILD_LOG:-$root/build.log}"