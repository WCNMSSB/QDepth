#!/bin/sh
# Simulate Android's boot property and timer without starting any device services.
set -eu
cd "$(dirname "$0")/.."
T=$(mktemp -d)
export T TEST_SHELL
trap 'rm -rf "$T"' EXIT
mkdir "$T/state"
cp module/service.sh "$T/start"
cat > "$T/paths.sh" <<'MOCK'
MODE=debug.q3depth.mode
STATE=$T/state
check_device() { return 0; }
getprop() {
    case "$1" in
        sys.boot_completed) if [ -f "$T/booted" ]; then echo 1; else echo 0; fi ;;
        "$MODE") cat "$T/mode" ;;
        *) exit 97 ;;
    esac
}
setprop() {
    [ "$1" = "$MODE" ] || exit 98
    [ "$EVENT" != propfail ] || return 1
    echo "$2" > "$T/mode"
}
resetprop() { [ "$EVENT" = propfail ] && return 1; exit 99; }
readlink() {
    case "$EVENT:$1" in
        unknown:*) echo "namespace read failed" >&2; return 1 ;;
        private:/proc/self/ns/mnt|sufail:/proc/self/ns/mnt) echo private ;;
        *) echo master ;;
    esac
}
su() {
    [ "$#" = 3 ] && [ "$1" = -mm ] && [ "$2" = -c ] &&
        [ "$3" = "sh '$T/q3.sh' boot" ] || exit 90
    echo su >> "$T/trace"
    if [ "$EVENT" = sufail ]; then echo "su denied" >&2; return 23; fi
    "${TEST_SHELL:-sh}" "$T/q3.sh" boot
}
sleep() {
    echo "sleep $1" >> "$T/trace"
    [ "$(getprop "$MODE")" = boot_wait ] || exit 91
    case "$1" in
        2) touch "$T/booted" ;;
        8) [ -e "$T/booted" ] || exit 92
           case "$EVENT" in
              manualoff) echo off > "$T/mode" ;;
              manualon) echo depth > "$T/mode" ;;
              disable|remove) touch "$T/$EVENT" ;;
           esac ;;
        *) exit 93 ;;
    esac
}
MOCK
cat > "$T/q3.sh" <<'MOCK'
[ "$1" = boot ] && [ "$(cat "$T/mode")" = boot_wait ] || exit 94
echo boot >> "$T/trace"
echo "boot stdout"
echo "boot stderr" >&2
if [ "$EVENT" = bootfail ]; then exit 17; fi
MOCK
test_boot() {
    EVENT=$1; export EVENT
    rm -f "$T/booted" "$T/remove" "$T/disable"
    : > "$T/trace"
    : > "$T/mode"
    echo "${2:-depth}" > "$T/state/mode"
    rc=0
    "${TEST_SHELL:-sh}" "$T/start" || rc=$?
    [ "$rc" = "${3:-0}" ] || { cat "$T/state/boot.log"; exit 1; }
}
test_boot ok
printf 'sleep 2\nsleep 8\nboot\n' > "$T/expect"
cmp "$T/trace" "$T/expect"
test_boot bootfail depth 17
cmp "$T/trace" "$T/expect"
grep -q 'boot stdout' "$T/state/boot.log"
grep -q 'boot stderr' "$T/state/boot.log"
grep -q '开机启用失败，返回码 17' "$T/state/boot.log"
printf 'sleep 2\nsleep 8\nsu\nboot\n' > "$T/expect"
for event in private unknown; do
    test_boot "$event"
    cmp "$T/trace" "$T/expect"
    grep -q '通过 su -mm' "$T/state/boot.log"
    grep -q 'boot stdout' "$T/state/boot.log"
    grep -q 'boot stderr' "$T/state/boot.log"
    if grep -q '开机启用失败' "$T/state/boot.log"; then exit 1; fi
done
grep -q 'namespace read failed' "$T/state/boot.log"
test_boot sufail depth 23
printf 'sleep 2\nsleep 8\nsu\n' > "$T/expect"
cmp "$T/trace" "$T/expect"
grep -q 'su denied' "$T/state/boot.log"
grep -q '开机启用失败，返回码 23' "$T/state/boot.log"
test_boot propfail depth 1
[ ! -s "$T/trace" ]
grep -q '开机启用失败，无法设置 boot_wait' "$T/state/boot.log"
printf 'sleep 2\nsleep 8\n' > "$T/expect"
for event in manualoff manualon disable remove; do
    test_boot "$event"
    cmp "$T/trace" "$T/expect"
done
test_boot ok off
[ ! -s "$T/trace" ] && [ ! -s "$T/mode" ] || exit 95
echo 'boot delay, namespace dispatch, logging and manual overrides passed'
