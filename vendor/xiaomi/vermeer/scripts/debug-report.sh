#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run via adb shell with the current shell's existing permissions.
echo "kernel=$(uname -r) slot=$(getprop ro.boot.slot_suffix) boot_completed=$(getprop sys.boot_completed)"
base=/sys/kernel/vermeer_debug
if [ -r "$base/mounts" ]; then
    cat "$base/mounts" "$base/firmware" || exit 1
    echo "capture=$(cat "$base/capture")"
else
    echo 'Vermeer diagnostics unavailable or access denied. Showing current mounts only.'
    awk '$2 ~ /^\/(metadata|system|vendor|vendor_dlkm|odm|data|vendor\/firmware_mnt|mnt\/vendor\/(mi_product|mi_ext|persist|qmcs))$/ {print $2, $3}' /proc/mounts
fi
# Limit output to board readiness messages, without arbitrary kernel log text.
logcat -b kernel -d -t 2000 2>/dev/null | grep -E 'K70GPU: probe_adreno_hw|K70CONN: (vermeer_fw_ready|firmware_mnt ready)|VERMEER FSTAB: (persist|qmcs) ro=' | tail -20
