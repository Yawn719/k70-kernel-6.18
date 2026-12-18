# SPDX-License-Identifier: GPL-2.0-only
properties() { '
kernel.string=Redmi K70 (vermeer) Android 17
do.devicecheck=1
do.modules=0
do.cleanup=1
do.cleanuponabort=1
device.name1=vermeer
supported.versions=
supported.patchlevels=
supported.vendorpatchlevels=
'; }

BLOCK=boot
IS_SLOT_DEVICE=1
SLOT_SELECT=active
. tools/ak3-core.sh

# Never use AK3's unsuffixed fallback or the inactive OTA slot.
[ ! -d /postinstall/tmp ] || abort 'OTA postinstall is unsupported'
case "$SLOT" in _a|_b) ;; *) abort 'Unknown active slot' ;; esac
slot_prop=$(getprop ro.boot.slot)
[ -z "$slot_prop" ] || [ "_$slot_prop" = "$SLOT" ] || abort 'Conflicting slot properties'
byname=${BLOCK%/*}
[ "${BLOCK##*/}" = "boot$SLOT" ] || abort 'Missing slotted boot'
parts='vendor_boot init_boot boot'

# Resolve and pin the actual device nodes before taking temporary backups.
sha256sum -c SHA256SUMS || abort 'Payload checksum failure'
mkdir targets backup || abort 'Cannot prepare workspace'
for part in $parts; do
    node=$(readlink -f "$byname/$part$SLOT") || abort "Missing $part$SLOT"
    [ -b "$node" ] && [ -w "$node" ] &&
        grep -Fxq "PARTNAME=$part$SLOT" "/sys/class/block/${node##*/}/uevent" ||
        abort "Invalid partition $part$SLOT"
    size=$(blockdev --getsize64 "$node") || abort "Cannot size $part"
    expected=$(cat "$part.size") || abort "Missing size for $part"
    # Vermeer has 192 MiB physical boot partitions with 96 MiB OTA images.
    case "$part:$expected:$size" in
        boot:100663296:201326592) ;;
        *) [ "$size" = "$expected" ] || abort "Size mismatch for $part" ;;
    esac
    ln -s "$node" "targets/$part" || abort 'Cannot pin partition'
done
for part in $parts; do
    dd if="targets/$part" of="backup/$part" bs=1048576 &&
        cmp "targets/$part" "backup/$part" || abort "Backup failed for $part"
done

ui_print "Patching active slot $SLOT"
ash tools/patch.sh || abort 'Patch failed. No partition was written.'
for part in $parts; do
    [ "$(stat -c %s "$part.img")" = "$(stat -c %s "backup/$part")" ] || abort "Invalid output for $part"
done

if [ "${VERMEER_DRY_RUN:-0}" = 1 ]; then
    sha256sum boot.img vendor_boot.img init_boot.img || abort 'Cannot hash prepared images'
    ui_print 'Dry run complete. No partition was written.'
    exit 0
fi

write_checked() {
    dd if="$1" of="targets/$2" bs=1048576 && sync && cmp "$1" "targets/$2"
}

written=
for part in $parts; do
    ui_print "Flashing $part$SLOT"
    written="$part $written"
    if ! write_checked "$part.img" "$part"; then
        ui_print 'Write or verification failed, attempting restore'
        for old in $written; do
            write_checked "backup/$old" "$old" || ui_print "RESTORE FAILED for $old$SLOT"
        done
        abort 'Installation failed. Check all three partitions before rebooting.'
    fi
done
ui_print "Verified all three images on $SLOT"
