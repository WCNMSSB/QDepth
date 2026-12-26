#!/bin/sh
set -eu
. "$(dirname "$0")/../module/runtime.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
STATE=$work/state
props=$work/props
mkdir "$props" "$STATE"
boot=01931b83-ad76-48e0-b734-c47dbb86fbca
_q3r_boot() { echo "$boot"; }
a=debug.oculus.compositorOcclusion.enable
b=debug.oculus.ptHandOverlay
c=debug.oculus.ptOcclusion
d=debug.oc_shell.max_env_occlusion
getprop() {
    if [ "$#" = 0 ]; then
        for path in "$props/$a" "$props/$b" "$props/$c" "$props/$d"; do
            [ -f "$path" ] || continue
            printf '[%s]: [%s]\n' "${path##*/}" "$(cat "$path")"
        done
    elif [ -f "$props/$1" ]; then
        cat "$props/$1"
    else
        echo
    fi
}
setprop() {
    case "$1" in "$a"|"$b"|"$c"|"$d") ;; *) echo "$1" > "$work/unexpected"; return 1 ;; esac
    echo "$1 $2" >> "$work/log"
    if [ "${fail:-}" = "$1" ]; then return 1; fi
    if [ "${ignore:-}" = "$1" ]; then return 0; fi
    printf '%s\n' "$2" > "$props/$1"
}
resetprop() {
    [ "$1" = -n ] || return 1
    shift
    if [ "$1" = --delete ]; then
        [ -z "${no_delete:-}" ] || return 1
        rm -f "$props/$2"
    else
        setprop "$@"
    fi
}
expect_error() {
    if "$@"; then echo "Unexpected success $*"; exit 1; fi
}
initial() {
    echo false > "$props/$a"
    rm -f "$props/$b"
    echo > "$props/$c"
    echo 0.25 > "$props/$d"
}
check_initial() {
    [ "$(getprop "$a")" = false ]
    [ ! -e "$props/$b" ]
    [ -f "$props/$c" ] && [ -z "$(getprop "$c")" ] || exit 1
    [ "$(getprop "$d")" = 0.25 ]
}
initial
runtime_status
fail=$c
expect_error runtime_apply
unset fail
check_initial
ignore=$d
expect_error runtime_apply
unset ignore
check_initial
runtime_apply
[ "$(getprop "$a")" = 1 ]
[ "$(getprop "$b")" = 1 ]
[ "$(getprop "$c")" = 1 ]
[ "$(getprop "$d")" = 1.0 ]
before=$(wc -l < "$work/log")
runtime_apply
[ "$before" = "$(wc -l < "$work/log")" ]
no_delete=1
expect_error runtime_restore
unset no_delete
[ -f "$STATE/runtime.$boot/$b" ]
runtime_restore
check_initial
echo 1 > "$props/$a"
runtime_apply
[ ! -e "$STATE/runtime.$boot/$a" ]
echo 0.7 > "$props/$d"
runtime_restore
[ "$(getprop "$d")" = 0.7 ]
[ "$(getprop "$a")" = 1 ]
initial
runtime_apply
boot=9ed7101e-25a4-4850-97c5-b6df388914ef
runtime_restore
[ "$(getprop "$d")" = 1.0 ]
initial
echo 0.89 > "$props/$d"
runtime_apply
runtime_restore
[ "$(getprop "$d")" = 0.89 ]
[ ! -e "$work/unexpected" ]
echo "runtime tests passed"
