#!/system/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
if [ "$#" -eq 0 ]; then
    # The ramdisk profile is checked before init. Goodix and ath12k are built in.
    sed -i -e 's/^load = \["goodix_core", "xiaomi_touch"\]/load = []/' \
        -e 's/^modules = \["qca_cld3_kiwi_v2"\]/modules = []/' \
        -e '/^writes = .*cnss\/fs_ready/c\writes = []' /skyward/device.toml
    exit 0
fi

# Skyward mounts vendor and system after its UI process starts.
i=0
until [ -x "$1" ] && [ -d /mnt/system/system/lib64 ] &&
    [ -r /apex/com.android.vndk.v33/lib64/libbase.so ]; do
    [ "$i" -lt 100 ] || exit 1
    sleep 0.2
    i=$((i + 1))
done
export LD_LIBRARY_PATH=/system/lib64:/vendor/lib64:/vendor/lib64/hw:/apex/com.android.vndk.v33/lib64:/mnt/system/system/lib64:/mnt/system/system/lib64/bootstrap
exec "$1"
