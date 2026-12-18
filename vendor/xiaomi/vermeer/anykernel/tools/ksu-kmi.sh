# SPDX-License-Identifier: GPL-2.0-only
# Return 0 for a match, 1 for a different KMI, 2 for ambiguous metadata.
match_ksu() {
    local target digest magic identity series
    target=$(cat target.kmi) || return 2
    [ "$target" != unknown ] || return 2
    digest=$(sha256sum "$1") || return 2
    [ "${digest%% *}" != "$(cat known-ksu.sha256)" ] || return 0
    magic=$(strings "$1" | sed -n 's/^vermagic=\([^ ]*\) .*/\1/p')
    identity=$(echo "$magic" | sed -nE 's/^([0-9]+\.[0-9]+)\.[0-9]+-(android[0-9]+-[0-9]+)(-.*)?$/\1-\2/p')
    if [ -n "$identity" ]; then
        [ "$identity" = "$target" ]
        return
    fi
    series=$(echo "$magic" | sed -nE 's/^([0-9]+\.[0-9]+)\.[0-9]+.*$/\1/p')
    [ -n "$series" ] && [ "$series" != "${target%%-*}" ] && return 1
    return 2
}
