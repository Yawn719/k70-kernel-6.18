#!/system/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

# Skyward starts the supplicant itself with its own arguments and AIDL shim.
if [ "${0##*/}" = vermeer-wifi ]; then
    base=/skyward/vermeer-wpa_supplicant
    i=0
    until [ -x "$base/wpa_supplicant" ]; do
        [ "$i" -lt 100 ] || exit 1
        sleep 0.1
        i=$((i + 1))
    done
    export LD_LIBRARY_PATH="$base:/system/lib64"
    exec "$base/wpa_supplicant" "$@"
fi
if [ "$#" -eq 0 ]; then
    # Only replace the tested ramdisk entry point. Keep the original inode
    # and publish the wrapper atomically before recovery starts.
    engine=/system/bin/update_engine_sideload
    expected=0c2aafbecfee591bbcdfc8a7e4b17d09d241eba53cd5cbd75de954c22b0646aa
    if [ -x "$engine" ] && [ ! -e "$engine.vermeer" ] &&
       [ "$(sha256sum "$engine")" = "$expected  $engine" ]; then
        if ! (cp /vermeer-ota.sh "$engine.tmp" && chmod 755 "$engine.tmp" &&
              ln "$engine" "$engine.vermeer" && mv "$engine.tmp" "$engine"); then
            echo "Vermeer: OTA wrapper unavailable" >&2
        fi
    fi
    cp "$0" /skyward/vermeer-wifi
    chmod 755 /skyward/vermeer-wifi
    # The ramdisk profile is checked before init. Goodix is built in. Only load the matching EROFS modules.
    sed -i -e 's|^supplicant = "/vendor/bin/hw/wpa_supplicant"|supplicant = "/skyward/vermeer-wifi"|' \
        -e 's/^load = \["goodix_core", "xiaomi_touch"\]/load = []/' \
        -e 's/^modules = \["qca_cld3_kiwi_v2"\]/modules = []/' \
        -e 's/^modules = \["kiwi_v2"\]/modules = []/' \
        -e '/^writes = .*cnss\/fs_ready/c\writes = []' /skyward/device.toml
    exit 0
fi

# The firmware mount callback publishes the matching ram15 overlay. Do not
# block decryption or the OTA service if firmware or WLAN is unavailable.
if [ "$1" = wlan ]; then
    assets=/second_stage_resources/vermeer-fstab/mnt
    i=0
    until [ -r "$assets/wlan_modules/kiwi_v2.ko" ] &&
        [ -x /skyward/vermeer-boot/busybox ] && [ -d /vendor/firmware_mnt/image/kiwi ]; do
        [ "$i" -lt 100 ] || exit 1
        sleep 0.2
        i=$((i + 1))
    done
    exec /system/bin/sh "$assets/vendor_modprobe.sh" vermeer-wlan
fi

# Skyward mounts a slice of the system_ext APEX through an autoclear loop.
# Even with no open libraries the backing file pins system_ext. Prepare a
# second read-only mount before releasing the first one. Changing the backing
# FD of a mounted loop in place would shut down ext4 on a media change.
move_vndk_to_ram() {
    apex=/apex/com.android.vndk.v33
    source=/mnt/system_ext/apex/com.android.vndk.v33.apex
    old=$(sed -n "s|^/dev/block/\\(loop[0-9]*\\) $apex ext4 ro,.*|\\1|p" /proc/mounts)
    [ -n "$old" ] || return 0
    sys=/sys/block/$old/loop
    [ "$(cat "$sys/backing_file")" = "$source" ] || return 0
    offset=$(cat "$sys/offset")
    size=$(cat "$sys/sizelimit")
    [ "$size" -gt 0 ] && [ "$(stat -c %s "$source")" -le 67108864 ] || return 1
    work=$(mktemp -d /skyward/.vndk-XXXXXX)
    trap 'rm -f "$work/image"; rmdir "$work/mnt" "$work"' EXIT
    mkdir "$work/mnt"
    cp "$source" "$work/image"
    chmod 400 "$work/image"
    cmp "$source" "$work/image"
    loop=$(losetup -r -f -s -o "$offset" -S "$size" "$work/image")
    if ! mount -t ext4 -o ro,noload "$loop" "$work/mnt"; then
        losetup -d "$loop"
        return 1
    fi
    # Mark the RAM loop for automatic release on its last unmount.
    losetup -d "$loop"
    trap 'umount "$work/mnt"; rm -f "$work/image"; rmdir "$work/mnt" "$work"' EXIT
    cmp "$apex/lib64/libbase.so" "$work/mnt/lib64/libbase.so"
    grep -Fq "/dev/block/$old $apex ext4 ro," /proc/mounts || return 1
    # On a cold boot Skyward leaves autoclear off. Request deferred detach
    # while the original read-only mount still holds the loop open.
    [ "$(cat "$sys/backing_file")" = "$source" ] || return 1
    if [ "$(cat "$sys/autoclear")" = 0 ]; then
        losetup -d "/dev/block/$old"
    fi
    [ "$(cat "$sys/autoclear")" = 1 ] || return 1
    umount "$apex"
    mount -t ext4 -o ro,noload "$loop" "$apex" || mount -o bind "$work/mnt" "$apex"
}

if [ "${1:-}" = vndk ]; then
    # Wait until no service is still resolving its libraries from the old APEX.
    i=0
    for name in pd-mapper qseecomd android.hardware.security.keymint-service-qti wpa_supplicant; do
        until [ -x "/skyward/vermeer-$name/$name" ]; do
            [ "$i" -lt 150 ] || exit 1
            sleep 0.2
            i=$((i + 1))
        done
    done
    move_vndk_to_ram
    exit 0
fi

# HIDL searches /vendor/lib64/hw before /system/lib64/hw at runtime.
# Hide vendor only in the Boot HAL namespace created by the init service.
if [ "$1" = boot-hal ]; then
    self=$(readlink /proc/self/ns/mnt)
    init=$(readlink /proc/1/ns/mnt)
    [ -n "$self" ] && [ -n "$init" ] && [ "$self" != "$init" ] || exit 1
    /skyward/vermeer-boot/busybox awk '/ shared:/ { exit 1 }' /proc/self/mountinfo
    # The private APEX mount can outlive Skyward's switch to the RAM copy.
    # Drop the inherited loop before its system_ext backing mount.
    # Skyward removes the logical devices before running ZIP scripts.
    # A private copy of any of these mounts keeps its dm device open.
    set -- /vendor/firmware /vendor/firmware_mnt /vendor \
           /apex/com.android.vndk.v33 /mnt/system_ext /metadata \
           /vendor_dlkm /system_dlkm /mnt/mi_ext /mnt/mi_product \
           /mnt/system /mnt/product /odm
    for path do
        if grep -Fq " $path " /proc/self/mountinfo; then
            umount "$path"
        fi
    done
    /skyward/vermeer-boot/busybox awk -v paths="$*" '
        BEGIN { n = split(paths, list, " "); for (i = 1; i <= n; i++) drop[list[i]] = 1 }
        $5 in drop { exit 1 }
    ' /proc/self/mountinfo
    [ -r /system/lib64/hw/android.hardware.boot@1.0-impl-1.2-qti.so ] || exit 1
    exec /skyward/vermeer-boot/boot-hal
fi

# Skyward first asks AIDL, then HIDL 1.2 for the *next* boot slot. Keep
# both HIDL processes independent of the partitions the installer releases.
if [ "$1" = hwmanager ]; then
    base=/skyward/vermeer-boot
    system=/mnt/system/system
    manager=/mnt/system_ext/bin/hwservicemanager
    boot=/vendor/bin/hw/android.hardware.boot@1.2-service
    contexts=/system/etc/selinux/plat_hwservice_contexts
    manifest=/system/etc/vintf/manifest.xml
    if [ ! -d "$base" ]; then
        i=0
        until [ -r "$manager" ] && [ -r "$boot" ] && [ -r "$system/etc/selinux/plat_hwservice_contexts" ]; do
            [ "$i" -lt 100 ] || exit 1
            sleep 0.2
            i=$((i + 1))
        done
        stage=$(mktemp -d /skyward/.boot-XXXXXX)
        trap 'rm -rf "$stage"' EXIT
        cp "$manager" "$stage/hwservicemanager"
        cp "$boot" "$stage/boot-hal"
        cp /vermeer-boot-busybox "$stage/busybox"
        cp -L "$system/lib64/android.hidl.token@1.0.so" "$system/lib64/libc++.so" "$stage/"
        chmod 755 "$stage" "$stage/hwservicemanager" "$stage/boot-hal" "$stage/busybox"
        chmod 644 "$stage"/*.so
        LD_LIBRARY_PATH="$stage:/system/lib64" /system/bin/linker64 --list "$stage/hwservicemanager" > "$stage/deps"
        LD_LIBRARY_PATH=/system/lib64 /system/bin/linker64 --list "$stage/boot-hal" >> "$stage/deps"
        if grep -Eq ' => /(vendor|apex|mnt)/' "$stage/deps"; then exit 1; fi
        rm "$stage/deps"
        mkdir -p /system/etc/selinux
        if [ ! -e "$contexts" ]; then
            cp "$system/etc/selinux/plat_hwservice_contexts" "$contexts"
        fi
        # This recovery only supplies manifest fragments. hwservicemanager
        # needs a base framework manifest or it disables itself at startup.
        # Recovery mksh may spool a here-document to /data/local/tmp
        # before decryption. Publish only complete XML from the same ramdisk.
        if [ ! -s "$manifest" ]; then
            printf '%s\n' '<manifest version="1.0" type="framework">
    <hal format="hidl">
        <name>android.hidl.manager</name>
        <transport>hwbinder</transport>
        <fqname>@1.2::IServiceManager/default</fqname>
    </hal>
    <hal format="hidl">
        <name>android.hidl.token</name>
        <transport>hwbinder</transport>
        <fqname>@1.0::ITokenManager/default</fqname>
    </hal>
    <hal format="hidl">
        <name>android.hardware.boot</name>
        <transport>hwbinder</transport>
        <fqname>@1.2::IBootControl/default</fqname>
    </hal>
</manifest>' > "$stage/manifest.xml"
            chmod 644 "$stage/manifest.xml"
            mv "$stage/manifest.xml" "$manifest"
        fi
        [ -c /dev/binderfs/hwbinder ] || exit 1
        [ -e /dev/hwbinder ] || ln -s /dev/binderfs/hwbinder /dev/hwbinder
        mv "$stage" "$base"
        trap - EXIT
    fi
    export LD_LIBRARY_PATH="$base:/system/lib64"
    # The stock ELF requests the bootstrap linker, absent in recovery.
    exec /system/bin/linker64 "$base/hwservicemanager"
fi

# Skyward mounts vendor and system after its UI process starts.
i=0
until [ -x "$1" ] && [ -d /mnt/system/system/lib64 ] &&
    [ -r /apex/com.android.vndk.v33/lib64/libbase.so ]; do
    [ "$i" -lt 100 ] || exit 1
    sleep 0.2
    i=$((i + 1))
done
# Keep service mappings off the logical partitions Skyward unmounts for OTA.
# Only the matching ramdisk invokes this script. Stage each process separately
# so simultaneous init starts never overwrite an executable or a mapped library.
case "$1" in
    /vendor/bin/pd-mapper|/vendor/bin/qseecomd|\
    /vendor/bin/hw/android.hardware.security.keymint-service-qti|\
    /vendor/bin/hw/wpa_supplicant) ;;
    *) exit 2 ;;
esac
name=${1##*/}
base=/skyward/vermeer-$name
if [ ! -x "$base/$name" ]; then
    stage=$(mktemp -d /skyward/.vermeer-XXXXXX)
    trap 'rm -rf "$stage"' EXIT
    cp "$1" "$stage/$name"
    chmod 755 "$stage/$name"
    search=/system/lib64:/vendor/lib64:/vendor/lib64/hw:/apex/com.android.vndk.v33/lib64:/mnt/system/system/lib64:/mnt/system/system/lib64/bootstrap
    if [ "$name" = wpa_supplicant ]; then
        search=/vendor/lib64:/system/lib64:/apex/com.android.vndk.v33/lib64
    fi
    LD_LIBRARY_PATH="$search" /system/bin/linker64 --list "$1" > "$stage/deps"
    while read -r soname arrow path rest; do
        case "$path" in
            /vendor/lib64/*|/apex/com.android.vndk.v33/lib64/*|/mnt/system/system/lib64/*)
                [ "$arrow" = '=>' ] && [ "$soname" = "${soname##*/}" ] || exit 1
                cp -L "$path" "$stage/$soname" ;;
        esac
    done < "$stage/deps"
    # qseecomd loads its listeners at runtime, outside DT_NEEDED.
    if [ "$name" = qseecomd ]; then
        for lib in libGPreqcancel libGPreqcancel_svc libdisplayconfig.qti libdrm \
            libdrmtime libgpt libops libqisl librpmb libspl libssd libtime_genoff \
            vendor.display.config@2.0; do
            cp -L "/vendor/lib64/$lib.so" "$stage/"
        done
    fi
    LD_LIBRARY_PATH="$stage:/system/lib64" /system/bin/linker64 --list "$stage/$name" > "$stage/deps"
    if grep -Eq ' => /(vendor|apex|mnt)/' "$stage/deps"; then exit 1; fi
    rm "$stage/deps"
    chmod 755 "$stage"
    chmod 644 "$stage"/*.so
    mv "$stage" "$base"
    trap - EXIT
fi
[ "$name" != wpa_supplicant ] || exit 0
export LD_LIBRARY_PATH="$base:/system/lib64"
exec "$base/$name"
