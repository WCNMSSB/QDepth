#!/bin/sh
set -eu
. "$(dirname "$0")/../module/prefs.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
STATE=$work/state
BUILD=52433670017700520
mkdir "$STATE"
a=debug_mr_occlusions_override
b=mr_hands_occlusion_detection
c=debug_disable_hand_mesh
d=mr_occlusion_enabled
u=10

# Stub all access. A failed command can still exit 0 on this firmware.
oculuspreferences() {
    case "$1" in
        --get)
            [ "$2" = current_user ] || return 1
            if [ -f "$work/switched" ]; then
                echo "[current_user : 11] retrieved successfully"
                return 0
            fi
            echo "[current_user : $u] retrieved successfully" ;;
        --getc)
            if [ -f "$work/bad.$2" ]; then
                rm "$work/bad.$2"
                echo 'unparseable'
            else
                echo "[$2 : $(cat "$work/$u.$2")] retrieved (user ${read_user:-$u}) successfully"
            fi ;;
        --setc)
            case "$2" in "$a"|"$b"|"$c") ;; *) return 1 ;; esac
            echo "$u $2 $3" >> "$work/log"
            if [ "${fail:-}" = "$2" ]; then echo 'Failed to store'; return 0; fi
            echo "$3" > "$work/$u.$2"
            if [ "${switch:-}" = "$2" ]; then touch "$work/switched"; fi
            if [ "${bad:-}" = "$2" ] && [ "$3" = true ]; then touch "$work/bad.$2"; fi
            echo "Set [$2 : $3] stored (user $u) successfully" ;;
        *) return 1 ;;
    esac
}
initial() {
    echo 0 > "$work/$u.$a"
    echo false > "$work/$u.$b"
    echo true > "$work/$u.$c"
    echo false > "$work/$u.$d"
}
check() {
    [ "$(cat "$work/$u.$a")" = "$1" ] && [ "$(cat "$work/$u.$b")" = "$2" ] &&
    [ "$(cat "$work/$u.$c")" = "$3" ] && [ "$(cat "$work/$u.$d")" = false ] ||
    { echo "Unexpected values for user $u"; exit 1; }
}
expect_error() {
    if "$@"; then echo "Unexpected success $*"; exit 1; fi
}
initial
prefs_status
read_user=11
expect_error prefs_apply
unset read_user
[ ! -e "$work/log" ]
switch=$a
expect_error prefs_apply
unset switch
check 1 false true
rm "$work/switched"
prefs_restore
check 0 false true
fail=$b
expect_error prefs_apply
unset fail
check 0 false true
[ ! -e "$STATE/prefs.$u" ]
bad=$b
expect_error prefs_apply
unset bad
check 0 false true
[ ! -e "$STATE/prefs.$u" ]
prefs_apply
check 1 true false
cp "$STATE/prefs.$u" "$work/copy"
before=$(wc -l < "$work/log")
prefs_apply
cmp "$STATE/prefs.$u" "$work/copy"
[ "$(wc -l < "$work/log")" = "$before" ]
u=11
initial
echo true > "$work/$u.$b"
prefs_apply
[ "$(wc -l < "$STATE/prefs.$u")" -eq 2 ]
prefs_restore
check 0 true true
u=10
echo 2 > "$work/$u.$a"
prefs_restore
check 2 false true
[ ! -e "$STATE/prefs.$u" ]
prefs_apply
fail=$c
expect_error prefs_restore
unset fail
[ -e "$STATE/prefs.$u" ]
[ "$(wc -l < "$STATE/prefs.$u")" -eq 1 ]
prefs_restore
check 2 false true
echo 'unrecognized true' > "$STATE/prefs.$u"
expect_error prefs_apply
expect_error prefs_restore
check 2 false true
echo "prefs tests passed"
