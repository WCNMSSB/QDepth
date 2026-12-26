#!/system/bin/sh
# Defaults for the original local build. tools/build.py sets these in the ZIP.
DEVICE=eureka
BUILD=52433670017700520
FILTER=q3-soft
PKG=com.oculus.vrshell
STATE=/data/adb/q3depth
SYS_JSON=/system/etc/openxr/1/api_layers/implicit.d/q3depth.json
XR_DIR=/odm/etc/openxr/1
LIVE_JSON=$XR_DIR/api_layers/implicit.d/q3depth.json
SYS_LIB=/system/lib64/libq3depth.so
APP_LIB_DIR=/data/q3depth-0312-lib
MODE=debug.q3depth.mode
ROWS=debug.q3depth.rows
IOBT=debug.q3depth.iobt
check_device() {
    [ "$(getprop ro.product.device)" = "$DEVICE" ] &&
    [ "$(getprop ro.build.version.incremental)" = "$BUILD" ] || {
        echo "仅适用于 $DEVICE / $BUILD。检测到 $(getprop ro.product.device) / $(getprop ro.build.version.incremental)。"
        return 1
    }
}
shell_uid() {
    VRUID=$(cmd package list packages -U --user "$1" "$PKG" | awk '
        $1=="package:com.oculus.vrshell" { for (i=2; i<=NF; i++) if ($i ~ /^uid:[0-9]+$/) {sub(/^uid:/,"",$i); print $i} }')
    case "$VRUID" in ''|*[!0-9]*) echo "无法确认用户 $1 的 VrShell UID。"; return 1 ;; esac
    [ "$VRUID" -ge 10000 ] && [ "$((VRUID / 100000))" = "$1" ] || {
        echo "VrShell UID 非预期，跳过投影层。"; return 1
    }
}
