#!/system/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Run synchronously so Skyward cannot start recovery writeback before BLKROSET.
engine=/system/bin/update_engine_sideload.vermeer
case " $* " in
    *" --payload=file://"*) ;;
    *) exec "$engine" "$@" ;;
esac

restore_boot_partitions() {
    # Require the engine's own install plan and final success from this run.
    grep -Fq '] Update successfully applied, waiting to reboot.' "$1" || return 1
    source=$(sed -n 's/^source_slot: //p' "$1" | sort -u)
    target=$(sed -n 's/^target_slot: //p' "$1" | sort -u)
    case "$(getprop ro.boot.slot_suffix):$source:$target" in
        _a:A:B) slot=b ;;
        _b:B:A) slot=a ;;
        *) return 1 ;;
    esac

    # Check all by-name links against the kernel partition names before changes.
    set --
    for part in recovery boot init_boot vendor_boot; do
        name=${part}_$slot
        node=$(readlink -f "/dev/block/by-name/$name") || return 1
        [ -b "$node" ] && grep -Fxq "PARTNAME=$name" "/sys/class/block/${node##*/}/uevent" || return 1
        set -- "$@" "$node"
    done
    for node do
        case "$(blockdev --getro "$node")" in
            0) continue ;;
            1) blockdev --setrw "$node" && [ "$(blockdev --getro "$node")" = 0 ] || return 1 ;;
            *) return 1 ;;
        esac
    done
    echo "Vermeer: recovery boot init_boot vendor_boot writable on _$slot" >&2
}

# Preserve stdout, --status_fd and the engine exit code. Skyward consumes stderr
# live. Never use its shared log, which can contain an earlier successful OTA.
work=$(mktemp -d /skyward/.ota-XXXXXX) || exec "$engine" "$@"
trap 'rm -f "$work/pipe" "$work/log"; rmdir "$work"' EXIT
if ! mkfifo "$work/pipe"; then
    rmdir "$work"
    exec "$engine" "$@"
fi
tee "$work/log" < "$work/pipe" >&2 &
reader=$!
"$engine" "$@" 2>"$work/pipe" &
child=$!
trap 'kill -TERM "$child" 2>/dev/null; wait "$child"; exit 143' HUP INT TERM
wait "$child"
result=$?
trap - HUP INT TERM
wait "$reader"
copied=$?
if [ "$result" = 0 ]; then
    if [ "$copied" != 0 ] || ! restore_boot_partitions "$work/log"; then
        echo "Vermeer: could not confirm writable OTA boot partitions" >&2
    fi
fi
exit "$result"
