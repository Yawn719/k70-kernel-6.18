#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
set -e
mb=tools/magiskboot
for payload in Image overlay.lz4 vermeer.dtb; do
    $mb decompress "$payload.xz" "$payload"
    rm -f "$payload.xz"
done
sha256sum -c payloads.sha256
$mb unpack backup/init_boot
$mb cpio ramdisk.cpio 'exists init'
keep_ksu=0
if $mb cpio ramdisk.cpio 'exists kernelsu.ko'; then
    $mb cpio ramdisk.cpio 'extract kernelsu.ko current.ko'
    target=$(cat target.kmi)
    release=
    if [ -s current.ko ]; then
        release=$(tools/patch-boot --module-release current.ko)
    fi
    kmi=$(printf '%s\n' "$release" | sed -nE 's/^([0-9]+\.[0-9]+)\.[0-9]+-(android[0-9]+-[0-9]+)(-.*)?$/\1-\2/p')
    if [ -n "$kmi" ] && [ "$kmi" = "$target" ]; then
        keep_ksu=1
        echo 'Preserving installed same-KMI KernelSU files' >&2
    else
        $mb cpio ramdisk.cpio 'extract init.real saved-init'
        sha256sum -c stock-init.sha256
        $mb cpio ramdisk.cpio 'rm init' 'mv init.real init' 'rm kernelsu.ko' 'rm ksu_config'
        echo "Removed installed KernelSU files (KMI ${kmi:-unknown}, target $target)" >&2
    fi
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
if [ "$keep_ksu" = 0 ] && [ -f kernelsu.ko ]; then
    if $mb cpio ramdisk.cpio 'exists init.real' || $mb cpio ramdisk.cpio 'exists kernelsu.ko'; then
        echo 'KernelSU requires an unmodified init' >&2
        exit 1
    fi
    $mb cpio ramdisk.cpio test
    $mb cpio ramdisk.cpio 'mv init init.real' 'add 0755 init ksuinit' 'add 0644 kernelsu.ko kernelsu.ko'
    echo 'Installed packaged KernelSU files' >&2
fi
$mb compress=lz4_legacy ramdisk.cpio patched.lz4
tools/patch-boot
