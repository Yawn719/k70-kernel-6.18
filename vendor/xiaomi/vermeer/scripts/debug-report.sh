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
# The manager can survive a failed guest. Read the kernel snapshot once,
# independently of logcat retention and the optional mount diagnostics.
manager=$(getprop init.svc.vendor.qvirtmgr)
case "$manager" in
    running|stopped|stopping|restarting) ;;
    *) manager=unknown ;;
esac
if pidof qcrosvm >/dev/null 2>&1; then
    process=visible
else
    process=not_visible
fi
echo "qvirtmgr=$manager qcrosvm=$process"
guest=/sys/kernel/load_guestvm_cpusys_vm/boot_status
if snapshot=$(cat "$guest" 2>/dev/null) && [ -n "$snapshot" ]; then
    # Only report the driver's diagnostic fields, never arbitrary log lines.
    printf '%s\n' "$snapshot" | awk '
        NR == 1 {
            for (i = 1; i <= NF; i++) {
                if ($i ~ /^(stage|cleanup|event_stage|readback|auth_log|rm_log)=[a-z0-9_]+$/ ||
                    $i ~ /^(done|rc|vm_status|os_status|app_status|writer_timeout|shutdown_rc|dealloc_rc|query_rc|query_vm|query_os|query_app)=-?[0-9]+$/ ||
                    $i ~ /^(rpc|rm_error|cleanup_rpc|cleanup_error)=[0-9a-f]+$/) {
                    split($i, pair, "=")
                    field[pair[1]] = pair[2]
                    report = report " " $i
                }
            }
        }
        END {
            result = "unknown"
            if (field["done"] == "0")
                result = field["stage"] == "idle" ? "idle" : "pending"
            else if (field["done"] == "1" && "rc" in field) {
                if (field["rc"] == "0")
                    result = "start_accepted"
                else if (field["stage"] == "auth" && field["rpc"] == "5600000a" &&
                         field["rm_error"] == "00000008")
                    result = "auth_validation_failed"
                else
                    result = "failed"
            }
            print "guest_boot=" result report
        }'
else
    echo 'guest_boot=unavailable'
fi
# Limit output to board readiness messages, without arbitrary kernel log text.
logcat -b kernel -d -t 2000 2>/dev/null | grep -E 'K70GPU: probe_adreno_hw|K70CONN: (vermeer_fw_ready|firmware_mnt ready)|VERMEER FSTAB: (persist|qmcs) ro=' | tail -20
