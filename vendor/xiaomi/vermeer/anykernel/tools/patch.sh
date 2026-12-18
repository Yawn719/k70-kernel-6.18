#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -e
mb=tools/magiskboot
$mb unpack backup/init_boot
$mb cpio ramdisk.cpio 'exists init'
# A previous kernel's LKM is not compatible with the new kernel. Only
# unwrap a recognized pair with the exact init from the build ROM.
if $mb cpio ramdisk.cpio 'exists kernelsu.ko'; then
    $mb cpio ramdisk.cpio 'extract init.real saved-init'
    sha256sum -c stock-init.sha256
    $mb cpio ramdisk.cpio 'rm init' 'mv init.real init' 'rm kernelsu.ko' 'rm ksu_config'
    echo 'Restored verified ROM init and removed previous KernelSU module' >&2
fi
: > empty
$mb cpio ramdisk.cpio 'mkdir 0755 first_stage_ramdisk' \
    'add 0644 first_stage_ramdisk/fstab.qcom fstab.qcom' \
    'add 0644 first_stage_ramdisk/fstab.vermeer fstab.vermeer' \
    'mkdir 0755 lib' 'mkdir 0755 lib/modules' \
    'add 0644 lib/modules/modules.dep empty' \
    'add 0644 lib/modules/modules.load empty' \
    'add 0644 lib/modules/modules.load.recovery empty' \
    'add 0644 lib/modules/modules.load.charger empty'
if [ -f kernelsu.ko ]; then
    if $mb cpio ramdisk.cpio 'exists init.real' || $mb cpio ramdisk.cpio 'exists kernelsu.ko'; then
        echo 'KernelSU requires an unmodified init' >&2
        exit 1
    fi
    $mb cpio ramdisk.cpio test
    $mb cpio ramdisk.cpio 'mv init init.real' 'add 0755 init ksuinit' 'add 0644 kernelsu.ko kernelsu.ko'
fi
$mb compress=lz4_legacy ramdisk.cpio patched.lz4
tools/patch-boot
