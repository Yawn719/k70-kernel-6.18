#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run with adb shell sh -s < camera_buffers.sh on a rooted Vermeer.
# Only report buffer metadata. Never open /proc/PID/fd/N or read pixels.
set -eu
[ "$(getprop ro.product.odm.device)" = vermeer ] || exit 1
[ "$(id -u)" = 0 ] || exit 1
camera=$(getprop init.svc_debug_pid.vendor.camera-provider)
codec=$(pidof media.hwcodec)
case "$camera:$codec" in *[!0-9:]*|:*|*:) exit 1 ;; esac
for pid in "$camera" "$codec"; do
    [ -r "/proc/$pid/fdinfo" ] || exit 1
done
# Use one grep per process so a disappearing fd doesn't abort the scan.
snapshot() {
    grep -HE '^(ino|size|exp_name|name):' /proc/"$1"/fdinfo/* 2>/dev/null || :
}
last=
for i in $(seq 1 60); do
    [ "$(getprop init.svc_debug_pid.vendor.camera-provider)" = "$camera" ] || exit 1
    [ "$(pidof media.hwcodec)" = "$codec" ] || exit 1
    summary=$(
        { snapshot "$camera"; snapshot "$codec"; } |
        awk -F: -v cam="/proc/$camera/" '
        {
            key=$1
            value=$3
            sub(/^[ \t]+/, "", value)
            if ($2=="ino") ino[key]=value
            if ($2=="size") size[key]=value
            if ($2=="exp_name") heap[key]=value
            if ($2=="name" && value ~ /^MAP_[a-zA-Z0-9_]+$/) label[key]=value
        }
        END {
            for (k in heap) {
                if (!(k in ino) || size[k]+0 < 1048576) continue
                id=ino[k]
                if (index(k,cam)==1) camera[id]=1
                else codec[id]=1
                info[id]=size[k] " " heap[k] " " label[k]
            }
            for (id in codec)
                count[((id in camera) ? "shared " : "codec-only ") info[id]]++
            for (k in count) print k, count[k]
        }' | sort
    )
    if [ "$summary" != "$last" ]; then
        echo "sample $i"
        echo "$summary"
        if [ -z "$last" ]; then
            dumpsys media.camera | grep -E 'Dims:|Combined usage:' || :
        fi
        last=$summary
    fi
    sleep 0.4
done
