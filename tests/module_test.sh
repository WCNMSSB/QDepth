#!/bin/sh
# Host-only fixture. Replace all device operations and use a private temporary tree.
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
mkdir -p "$dir/base" "$dir/props" "$dir/orig" "$dir/tmpfs" "$dir/prefs"
cp module/*.sh module/layer.json "$dir/base/"
mkdir -p "$dir/base/system/lib64"
echo stub > "$dir/base/system/lib64/libq3depth.so"
printf '0\n' > "$dir/prefs/debug_mr_occlusions_override"
printf 'true\n' > "$dir/prefs/mr_hands_occlusion_detection"
printf 'false\n' > "$dir/prefs/debug_disable_hand_mesh"
printf 'false\n' > "$dir/prefs/mr_occlusion_enabled"
echo eureka > "$dir/props/ro.product.device"
echo 52433670017700520 > "$dir/props/ro.build.version.incremental"
sed -i "s|^STATE=.*|STATE=$dir/private|;s|^SYS_JSON=.*|SYS_JSON=$dir/absent|;s|^XR_DIR=.*|XR_DIR=$dir/orig|;s|^APP_LIB_DIR=.*|APP_LIB_DIR=$dir/app_lib|" "$dir/base/paths.sh"
cat > "$dir/mock" <<'MOCK'
id() { echo 0; }
cmd() { echo "package:com.oculus.vrshell uid:10127"; }
getprop() {
    if [ "${1:-}" = debug.q3depth.edge ]; then echo "unexpected old edge read" > "$dir/error"; return 1; fi
    if [ "$#" = 0 ]; then
        set +f
        for path in "$dir"/props/*; do
            printf '[%s]: [%s]\n' "${path##*/}" "$(cat "$path")"
        done
    elif [ -f "$dir/props/$1" ]; then cat "$dir/props/$1"; else echo; fi
}
setprop() {
    if [ "$1" = debug.q3depth.mode ] && [ "$2" = depth ] && [ -e "$dir/reject" ]; then return 1; fi
    if [ "$1" = debug.q3depth.iobt ] && [ "$2" = 0312 ] && [ -e "$dir/reject_iobt" ]; then return 1; fi
    if [ "$1" = debug.q3depth.rows ] && [ -e "$dir/reject" ]; then return 1; fi
    if [ "$1" = debug.q3depth.edge ]; then echo "unexpected old edge write" > "$dir/error"; return 1; fi
    echo "$2" > "$dir/props/$1"
}
resetprop() { [ "$2" = --delete ] && rm -f "$dir/props/$3"; }
oculuspreferences() {
    case "$1" in
        --get) echo "[current_user : 0] retrieved successfully" ;;
        --getc) read -r value < "$dir/prefs/$2" || return 1
            echo "[$2 : $value] retrieved (user 0) successfully" ;;
        --setc) echo "$3" > "$dir/prefs/$2"; echo "Set [$2 : $3] stored (user 0) successfully" ;;
        *) return 1 ;;
    esac
}
# No bind, SELinux, device or service command ever reaches the host.
mount() { echo "unexpected mount" > "$dir/error"; return 1; }
umount() { echo "unexpected umount" > "$dir/error"; return 1; }
chcon() { return 1; }
chown() { return 1; }
am() {
    if [ "$1" = get-current-user ]; then echo "${MOCK_USER:-0}"; return 0; fi
    [ "$1" = start ] && [ -e "$dir/restart" ] || return 1
    echo "$*" >> "$dir/am.log"
    echo 222 > "$dir/pid"
}
sleep() { :; }
pidof() { [ -f "$dir/pid" ] && cat "$dir/pid"; }
pm() { echo false; }
dumpsys() {
    case "$*" in
        'package check-permission com.oculus.permission.BODY_TRACKING com.oculus.vrshell 0')
            cat "$dir/permission" ;;
        'activity service com.oculus.bodyapiservice')
            cat "$dir/bodyservice" ;;
        *) echo "unexpected dumpsys" > "$dir/error"; return 1 ;;
    esac
}
ps() {
    [ "$*" = "-A -o UID,PID" ] && [ -f "$dir/game" ] || return 1
    printf 'UID PID\n10101 777\n10102 778\n10103 779\n10104 780\n'
}
logcat() {
    if [ "$2" = --pid=777 ]; then
        [ "$3" = 'Q3Depth:I' ] && [ "$4" = '*:S' ] || exit 97
        cat "$dir/game_log"
        return 0
    fi
    if [ "$2" != --pid=222 ]; then echo "unrelated logs" > "$dir/error"; exit 96; fi
    [ "$2" = --pid=222 ] && [ -f "$dir/logcat" ] || return 1
    cat "$dir/logcat"
}
MOCK
sed -i "s|/proc/|$dir/proc/|g" "$dir/base/q3.sh"
cat "$dir/mock" "$dir/base/q3.sh" > "$dir/base/run"
export dir
invoke() { "${TEST_SHELL:-sh}" "$dir/base/run" "$@"; }
: > "$dir/permission"
: > "$dir/bodyservice"
echo 'q3_iobt_count() { cat "$dir/iobt_count"; }' >> "$dir/base/mount.sh"
echo unexpected > "$dir/orig/other.json"
echo wrong > "$dir/props/ro.product.device"
if invoke on; then exit 1; fi
[ ! -d "$dir/private" ]
echo eureka > "$dir/props/ro.product.device"
echo wrong > "$dir/props/ro.build.version.incremental"
if invoke on; then exit 1; fi
if invoke soft; then exit 1; fi
[ ! -e "$dir/props/debug.q3depth.edge" ]
[ ! -d "$dir/private" ]
echo 52433670017700520 > "$dir/props/ro.build.version.incremental"
# An old property is neither read nor overwritten, even by the compatibility command.
echo hard > "$dir/props/debug.q3depth.edge"
invoke soft > "$dir/output"
grep -q '已固定使用 Soft' "$dir/output"
ret=0
invoke hard > "$dir/output" || ret=$?
[ "$ret" = 2 ]
if grep -Eiq 'hard|soft' "$dir/output"; then exit 1; fi
[ ! -d "$dir/private" ]
ret=0
invoke on || ret=$?
[ "$ret" = 1 ]
[ ! -e "$dir/error" ]
[ ! -e "$dir/private/mode" ]
[ ! -e "$dir/props/debug.oculus.ptHandOverlay" ]
[ "$(cat "$dir/prefs/debug_mr_occlusions_override")" = 0 ]
invoke status
# Old backups still restore on upgrade, but start must never write new ones.
echo "debug_mr_occlusions_override 0" > "$dir/private/prefs.0"
echo 1 > "$dir/prefs/debug_mr_occlusions_override"
invoke off
[ "$(cat "$dir/prefs/debug_mr_occlusions_override")" = 0 ]
[ ! -e "$dir/props/debug.oculus.ptHandOverlay" ]
[ "$(cat "$dir/props/debug.q3depth.mode")" = off ]
[ ! -e "$dir/error" ]
# The mount path has its own isolated tests. Here emulate a successful mount
# in the script namespace and different outcomes in VrShell's namespace.
cat >> "$dir/base/mount.sh" <<'EOF'
q3_main_namespace() { [ ! -e "$dir/private_namespace" ]; }
q3_prepare_layer() {
    echo "$1 $2" > "$dir/prepare"
    [ ! -e "$dir/wrong_layer" ] || return 1
    if [ "$1" = shell ]; then echo 0 > "$dir/iobt_count"; fi
    return 0
}
EOF
# A completed timer respects a manual off. A subsequent normal boot enables
# depth without reloading Home, even if a concurrent status held the lock.
echo boot_wait > "$dir/props/debug.q3depth.mode"
invoke boot
[ "$(cat "$dir/private/mode")" = off ]
echo depth > "$dir/private/mode"
touch "$dir/private_namespace"
if invoke boot; then exit 1; fi
[ "$(cat "$dir/props/debug.q3depth.mode")" = boot_wait ]
rm "$dir/private_namespace"
invoke status > "$dir/output"
grep -q '正在等待启动' "$dir/output"
echo '开机启用失败，返回码 23。' > "$dir/private/boot.log"
invoke status > "$dir/output"
grep -q '开机启用失败。请查看 .*boot.log' "$dir/output"
if grep -q '正在等待启动' "$dir/output"; then exit 1; fi
echo 'flock() { [ "$1" = 9 ] || return 1; }' >> "$dir/base/mount.sh"
invoke boot
sed -i '$d' "$dir/base/mount.sh"
[ "$(cat "$dir/props/debug.q3depth.mode")" = depth ]
[ "$(cat "$dir/private/scope")" = global ]
[ "$(cat "$dir/prepare")" = 'global 0' ]
[ ! -e "$dir/props/debug.q3depth.iobt" ]
[ ! -f "$dir/am.log" ]
mkdir -p "$dir/proc/222/root$dir" "$dir/proc/222/root/system/lib64"
cp "$dir/base/layer.json" "$dir/absent"
echo 'Uid: 10127' > "$dir/proc/222/status"
echo '/apk/libopenxr_loader.so' > "$dir/proc/222/maps"
echo 'OpenXR-Loader: failed to load API layer' > "$dir/logcat"
touch "$dir/restart"
restart() {
    expected=$1
    shift
    echo 111 > "$dir/pid"
    status=0
    invoke "$@" > "$dir/output" || status=$?
    [ "$status" = "$expected" ] || { cat "$dir/output"; exit 1; }
}
restart 3 start
grep -q 'VrShell 命名空间中未确认可见' "$dir/output"
grep -q '当前 VrShell 未映射' "$dir/output"
grep -q 'failed to load API layer' "$dir/output"
cp "$dir/absent" "$dir/proc/222/root$dir/absent"
cp "$dir/base/system/lib64/libq3depth.so" "$dir/proc/222/root/system/lib64/"
echo '/system/lib64/libq3depth.so' >> "$dir/proc/222/maps"
echo 'Q3Depth: Native only.' > "$dir/logcat"
restart 3 reload
grep -q '当前 VrShell 已映射' "$dir/output"
grep -q '0.3.12 深度图行序设置 bottom' "$dir/output"
grep -q '主控室只使用 Soft' "$dir/output"
[ "$(cat "$dir/props/debug.q3depth.edge")" = hard ]
grep -q '本次会话尚无可确认的前景提交记录' "$dir/output"
grep -q '尚未确认从 Depth API 读到像素' "$dir/output"
grep -q 'BODY_TRACKING 权限 未知' "$dir/output"
grep -q '全局 IOBT 状态未知' "$dir/output"
grep -q '其他应用的透视图层清单数量未知' "$dir/output"
# A device report or accepted request cannot attest to joint data or a submit.
echo 2 > "$dir/iobt_count"
echo -1 > "$dir/permission"
echo '{"iobt" : true, "unused":"do-not-print"}' > "$dir/bodyservice"
echo 'Q3Depth: IOBT request=high owner=module result=0' > "$dir/logcat"
restart 3 start
grep -q '2 个其他应用 UID' "$dir/output"
grep -q '已允许其他符合条件的前台 OpenXR 应用使用透视手臂' "$dir/output"
grep -q '透视范围设置 global' "$dir/output"
[ "$(cat "$dir/props/debug.q3depth.iobt")" = 0312 ]
[ "$(cat "$dir/prepare")" = 'global 1' ]
grep -q 'BODY_TRACKING 权限 未授权' "$dir/output"
grep -q '全局 IOBT 已启用' "$dir/output"
grep -q '运行时已接受高精度请求' "$dir/output"
if grep -Eq 'do-not-print|已返回高精度|使用了高精度' "$dir/output"; then exit 1; fi
# The preference is committed only after a successful mount, and applies
# to later plain starts and reboots as well as on/depth.
cp "$dir/am.log" "$dir/scope.before"
restart 2 start invalid
restart 2 start shell global
touch "$dir/wrong_layer"
restart 1 start shell
rm "$dir/wrong_layer"
cmp "$dir/am.log" "$dir/scope.before"
[ "$(cat "$dir/private/scope")" = global ]
[ "$(cat "$dir/props/debug.q3depth.iobt")" = 0312 ]
[ ! -e "$dir/private/scope.new" ]
restart 3 start shell
[ "$(cat "$dir/props/debug.q3depth.edge")" = hard ]
[ "$(cat "$dir/prepare")" = 'shell 1' ]
grep -q '透视范围设置 shell' "$dir/output"
grep -q '其他应用的透视手臂已关闭' "$dir/output"
[ "$(cat "$dir/private/scope")" = shell ]
[ "$(cat "$dir/props/debug.q3depth.iobt")" = off ]
invoke off
restart 3 start
[ "$(cat "$dir/prepare")" = 'shell 0' ]
echo boot_wait > "$dir/props/debug.q3depth.mode"
invoke boot
[ "$(cat "$dir/prepare")" = 'shell 0' ]
[ "$(cat "$dir/props/debug.q3depth.iobt")" = off ]
echo damaged > "$dir/private/scope"
invoke on
[ "$(cat "$dir/prepare")" = 'shell 0' ]
echo 2 > "$dir/iobt_count"
restart 3 start global
[ "$(cat "$dir/props/debug.q3depth.edge")" = hard ]
[ "$(cat "$dir/prepare")" = 'global 1' ]
[ "$(cat "$dir/private/scope")" = global ]
[ "$(cat "$dir/props/debug.q3depth.iobt")" = 0312 ]
grep -q '透视范围设置 global' "$dir/output"
echo 0 > "$dir/iobt_count"
# Magisk toggle changes the live scope without a forced restart or edge reset.
cp "$dir/am.log" "$dir/toggle.before"
for blocked in disable remove; do
    touch "$dir/base/$blocked"
    if invoke toggle; then exit 1; fi
    rm "$dir/base/$blocked"
done
touch "$dir/private_namespace"
if invoke toggle; then exit 1; fi
rm "$dir/private_namespace"
if MOCK_USER=1 invoke toggle; then exit 1; fi
[ "$(cat "$dir/private/scope")" = global ]
# An upgrade from a disabled module retains mode=off across reboot, while
# Android's volatile property is empty. Never restart Home from the button.
echo off > "$dir/private/mode"
rm "$dir/props/debug.q3depth.mode"
invoke toggle > "$dir/output"
grep -q '已切换到「主控室透视手臂」' "$dir/output"
grep -q '请重载主页' "$dir/output"
grep -Fq "su -mm -c 'sh /data/adb/modules/q3depth/q3.sh reload'" "$dir/output"
[ "$(cat "$dir/private/mode")" = depth ]
[ "$(cat "$dir/props/debug.q3depth.mode")" = depth ]
[ "$(cat "$dir/private/scope")" = shell ]
[ "$(cat "$dir/props/debug.q3depth.iobt")" = off ]
[ "$(cat "$dir/prepare")" = 'shell 1' ]
invoke toggle > "$dir/output"
grep -q '已切换到「全局透视手臂」' "$dir/output"
grep -q '暂未发布其他应用清单' "$dir/output"
if grep -q '请重载主页' "$dir/output"; then exit 1; fi
invoke toggle >/dev/null
echo 2 > "$dir/iobt_count"
invoke toggle > "$dir/output"
grep -q '已为 2 个应用 UID' "$dir/output"
[ "$(cat "$dir/prepare")" = 'global 1' ]
[ "$(cat "$dir/private/scope")" = global ]
[ "$(cat "$dir/props/debug.q3depth.iobt")" = 0312 ]
[ "$(cat "$dir/props/debug.q3depth.edge")" = hard ]
cmp "$dir/am.log" "$dir/toggle.before"
echo 0 > "$dir/iobt_count"
echo 0 > "$dir/permission"
echo '  "iobt_enabled":false' > "$dir/bodyservice"
echo 'Q3Depth: IOBT state=active owner=module fidelity=low arms=1 result=0' >> "$dir/logcat"
echo 'Q3Depth: Depth mask submitted, pixels L=10 R=0, rows=bottom edge=soft filter=q3-soft scene=reference body=1 fidelity=low controller=0 route=soft' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '0 个其他应用 UID' "$dir/output"
grep -q 'BODY_TRACKING 权限 已授权' "$dir/output"
grep -q '全局 IOBT 当前未启用' "$dir/output"
grep -q '已降级到低精度' "$dir/output"
grep -q '左臂使用了低精度身体关节' "$dir/output"
if grep -Eq '已返回高精度|使用了高精度' "$dir/output"; then exit 1; fi
echo '"iobt":true' >> "$dir/bodyservice"
echo 'Q3Depth: IOBT state=active owner=app fidelity=high arms=3 result=0' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '全局 IOBT 状态未知' "$dir/output"
grep -q '已返回高精度身体关节' "$dir/output"
grep -q '可独立定位双臂' "$dir/output"
if grep -Eq '使用了高精度|使用了低精度' "$dir/output"; then exit 1; fi
echo '{"requested_iobt":true, "iobt":"true"}' > "$dir/bodyservice"
echo 'Q3Depth: Depth mask submitted, pixels L=0 R=20, rows=bottom edge=soft filter=q3-soft scene=reference body=2 fidelity=high controller=0 route=soft' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '全局 IOBT 状态未知' "$dir/output"
grep -q '右臂使用了高精度 IOBT' "$dir/output"
echo 'Q3Depth: IOBT state=low-confidence owner=app fidelity=high arms=0 result=0' >> "$dir/logcat"
echo 'Q3Depth: Depth mask submitted, pixels L=20 R=0, rows=bottom edge=soft filter=q3-soft scene=reference body=0 fidelity=high controller=0 route=soft' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '身体追踪置信度不足' "$dir/output"
grep -q '只使用手部追踪' "$dir/output"
if grep -Eq '已返回高精度|使用了高精度' "$dir/output"; then exit 1; fi
echo 'Q3Depth: IOBT state=paused owner=none fidelity=unknown arms=0 result=0' >> "$dir/logcat"
restart 3 reload
grep -q 'IOBT 请求已暂停' "$dir/output"
if grep -Eq '运行时已接受高精度请求|当前行序有深度前景提交记录' "$dir/output"; then exit 1; fi
echo 'Q3Depth: IOBT request=high owner=app result=-8' >> "$dir/logcat"
echo 'Q3Depth: IOBT state=unavailable owner=none fidelity=unknown arms=0 result=-1000710000' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '高精度请求未确认成功，返回码 -8' "$dir/output"
grep -q '身体追踪暂不可用，返回码 -1000710000' "$dir/output"
echo 'Q3Depth: VrShell session ready, layer limit=16' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '日志未确认 VrShell 的 IOBT 状态' "$dir/output"
if grep -Eq '高精度请求未确认成功|身体追踪暂不可用' "$dir/output"; then exit 1; fi
echo 'Q3Depth: Depth mask submitted, pixels L=50 R=100, rows=bottom edge=soft filter=q3-soft scene=reference body=3 fidelity=high controller=0 route=soft' >> "$dir/logcat"
echo 'Q3Depth: IOBT tracking-only session ready' >> "$dir/logcat"
echo 'Q3Depth: IOBT state=waiting owner=none fidelity=unknown arms=0 result=-10' >> "$dir/logcat"
restart 3 reload
grep -q '本次会话仅请求身体追踪' "$dir/output"
grep -q '正在等待身体追踪，返回码 -10' "$dir/output"
if grep -Eq '最近提交使用|使用了高精度' "$dir/output"; then exit 1; fi
echo 'Q3Depth: VrShell session ready, layer limit=16' > "$dir/logcat"
restart 3 reload
echo 'Q3Depth: Shell depth pending: running=0 swapchain=0' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '深度服务尚未启动。尚无深度交换链' "$dir/output"
echo 'Q3Depth: Shell depth pending: running=1 swapchain=0' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '尚无深度交换链' "$dir/output"
if grep -q '深度服务尚未启动' "$dir/output"; then exit 1; fi
echo 'Q3Depth: Depth skipped: xrCreateEnvironmentDepthSwapchainMETA (-10)' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '创建深度交换链失败 (-10)' "$dir/output"
echo 'Q3Depth: Shell depth pending: running=0 swapchain=1' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '深度服务尚未启动' "$dir/output"
if grep -q '尚无深度交换链' "$dir/output"; then exit 1; fi
echo 'Q3Depth: Depth skipped: xrStartEnvironmentDepthProviderMETA (-2)' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '启动深度服务失败 (-2)' "$dir/output"
echo 'Q3Depth: Depth stream ready: provider=Shell start=module swapchain=Shell' >> "$dir/logcat"
echo 'Q3Depth: Depth skipped: depth frame not available yet (1000291000)' >> "$dir/logcat"
restart 3 reload
grep -q '运行时暂未返回深度图' "$dir/output"
echo 'Q3Depth: Depth skipped: xrAcquireEnvironmentDepthImageMETA (-2)' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '请求深度图失败 (-2)' "$dir/output"
echo 'Q3Depth: Depth mask submitted, pixels L=123 R=0, rows=bottom edge=soft filter=q3-soft scene=reference body=0 fidelity=unknown controller=0 route=soft' >> "$dir/logcat"
echo 'OpenXR: xrAcquireEnvironmentDepthImageMETAImpl: Depth provider not in running state.' >> "$dir/logcat"
echo 'Q3Depth: Depth order error (-37): source=module provider=module age=24 attempts=1 retry=12' >> "$dir/logcat"
restart 3 reload
grep -q '保留当前服务，12 帧后重试' "$dir/output"
grep -q '运行时报告深度服务还未运行' "$dir/output"
echo 'OpenXR: xrAcquireEnvironmentDepthImageMETAImpl: Must be called between xrBeginFrame() and xrEndFrame().' >> "$dir/logcat"
echo 'Q3Depth: Depth order error (-37): source=module provider=module age=108 attempts=8 backoff=600' >> "$dir/logcat"
restart 3 reload
grep -q '600 帧后再试' "$dir/output"
grep -q '超出了允许的帧区间' "$dir/output"
echo 'Q3Depth: Depth API sampled 256x256 x2, index=1, provider=Shell' >> "$dir/logcat"
restart 3 reload
grep -q '已读取深度像素' "$dir/output"
if grep -Eq '请求深度图失败|600 帧后再试|超出了允许的帧区间' "$dir/output"; then exit 1; fi
echo 'Q3Depth: Depth mask submitted, pixels L=110 R=88' >> "$dir/logcat"
restart 3 reload
grep -q '尚未确认当前行序' "$dir/output"
echo 'Q3Depth: Depth mask submitted, pixels L=110 R=88, rows=bottom edge=soft filter=q3-soft scene=reference body=0 fidelity=unknown controller=0 route=soft' >> "$dir/logcat"
restart 0 reload
grep -q '有深度前景提交记录' "$dir/output"
grep -q '最近提交使用 Soft' "$dir/output"
[ "$(cat "$dir/private/mode")" = depth ]
[ "$(cat "$dir/prefs/debug_mr_occlusions_override")" = 0 ]
[ ! -e "$dir/props/debug.oculus.ptHandOverlay" ]
grep -q 'VrShell 命名空间可见' "$dir/output"
# A live orientation switch changes only the depth row hint. Status must
# not present a previous orientation's submission as a match.
[ "$(invoke rows)" = bottom ]
cp "$dir/am.log" "$dir/before"
invoke rows top
[ "$(invoke rows)" = top ]
invoke status > "$dir/output"
grep -q '尚未确认当前行序' "$dir/output"
echo 'Q3Depth: Depth input rows=top' >> "$dir/logcat"
echo 'Q3Depth: Depth mask submitted, pixels L=123 R=0, rows=top edge=soft filter=q3-soft scene=reference body=0 fidelity=unknown controller=0 route=soft' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '当前行序有深度前景提交记录' "$dir/output"
ret=0
invoke rows garbage || ret=$?
[ "$ret" = 2 ] && [ "$(invoke rows)" = top ] || exit 1
touch "$dir/reject"
if invoke rows bottom; then exit 1; fi
[ "$(invoke rows)" = top ]
rm "$dir/reject"
invoke rows bottom
[ "$(invoke rows)" = bottom ]
# An unsupported route or an incomplete submission cannot confirm a projection.
for legacy in 'edge=hard filter=raw route=direct-mr controller=0' 'edge=soft filter=q3-soft route=soft' \
              'edge=soft filter=contour route=soft controller=0' 'edge=soft filter=q3-soft route=contour controller=1' \
              'edge=soft filter=q3-soft route=soft controller=4' 'edge=soft bands=1 filter=contour' \
              'edge=soft filter=q3-soft route=soft controller=1 handHint=2' \
              'edge=soft filter=q3-soft route=soft controller=3 handHint=4' \
              'edge=soft filter=contour route=contour controller=3 handHint=0'; do
    echo "Q3Depth: Depth mask submitted, pixels L=110 R=88, rows=bottom $legacy body=3 fidelity=high" >> "$dir/logcat"
    invoke status > "$dir/output"
    grep -q '不符合 0.3.12 的提交格式' "$dir/output"
    if grep -Eq '当前行序有深度前景提交记录|最近提交使用|使用了高精度|自动切换|软边回退' "$dir/output"; then exit 1; fi
done
echo 'Q3Depth: Depth skipped: xrAcquireEnvironmentDepthImageMETA (-37)' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '取图顺序错误 (-37)' "$dir/output"
grep -q '尚未确认从 Depth API 读到像素' "$dir/output"
if grep -q '当前行序有深度前景提交记录' "$dir/output"; then exit 1; fi
echo 'Q3Depth: VrShell session ready, layer limit=16' >> "$dir/logcat"
echo 'Q3Depth: Depth skipped: no active hand tracker (0)' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '尚未跟踪到手' "$dir/output"
grep -q '本次会话尚无可确认的前景提交记录' "$dir/output"
if grep -q '最近提交使用' "$dir/output"; then exit 1; fi
cmp "$dir/am.log" "$dir/before"
[ "$(cat "$dir/props/debug.q3depth.mode")" = depth ]
# Only a successful submission confirms the filter. Handle PID reuse,
# changing row order and a rejected SDK Soft submission.
arms='Q3Depth: Depth mask submitted, pixels L=110 R=88, rows=bottom edge=soft filter=q3-soft scene=reference body=3 fidelity=high controller=0 route=soft'
sdk='Q3Depth: Depth mask submitted, pixels L=110 R=88, rows=bottom edge=soft filter=q3-soft scene=reference body=2 fidelity=high controller=1 route=soft ageMs=10'
echo 'Q3Depth: OpenXR layer negotiation OK (Q3Depth 0.3.11)' >> "$dir/logcat"
echo "$arms" >> "$dir/logcat"
restart 3 reload
grep -q '最近协商的图层版本与 0.3.12 不符' "$dir/output"
if grep -q '最近提交使用' "$dir/output"; then exit 1; fi
echo 'Q3Depth: OpenXR layer negotiation OK (Q3Depth 0.3.12)' >> "$dir/logcat"
echo 'Q3Depth: VrShell session ready, layer limit=16' >> "$dir/logcat"
echo 'Q3Depth: Soft stereo mask 960x960, format=37, images=3' >> "$dir/logcat"
echo 'Q3Depth: Touch actions=2 appSpaces=3 profile=0,2 grip=3 aim=1 opaque=2' >> "$dir/logcat"
restart 3 reload
grep -q '最近 Touch 采样记录了 2 个姿态动作和 3 个应用空间' "$dir/output"
grep -q '握持候选 左右手柄，指向候选 左手柄' "$dir/output"
grep -q '右手柄使用来源未明的应用姿态' "$dir/output"
if grep -Eq '最近提交使用|手柄的姿态参与' "$dir/output"; then exit 1; fi
echo "$sdk" >> "$dir/logcat"
restart 0 reload
grep -q '最近提交使用 Soft，filter=q3-soft route=soft' "$dir/output"
grep -q '握持候选 左右手柄' "$dir/output"
grep -q '左手柄的姿态参与' "$dir/output"
grep -q '右臂使用了高精度 IOBT' "$dir/output"
if grep -q '最近提交使用 Soft 单层几何平滑' "$dir/output"; then exit 1; fi
echo 'Q3Depth: Touch actions=2 appSpaces=0 sync=0 recent=1' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '该次未取得可用的同步输入' "$dir/output"
grep -q '左手柄的姿态参与' "$dir/output"
if grep -Eq '握持候选|指向候选' "$dir/output"; then exit 1; fi
invoke rows top
restart 3 reload
grep -q '此前提交的 filter=q3-soft' "$dir/output"
invoke rows bottom
for reason in 'xrEndFrame rejected mask' 'need two free layers' 'alpha blend or swapchain API' 'opaque mode required' 'wait mask' unknown; do
    echo "$sdk" >> "$dir/logcat"
    echo "Q3Depth: Soft unavailable: $reason (-2)" >> "$dir/logcat"
    restart 3 reload
    case "$reason" in
        xrEndFrame*) grep -q '运行时拒绝了 Soft 遮罩' "$dir/output" ;;
        need*) grep -q '需要两个空闲图层' "$dir/output" ;;
        alpha*) grep -q '缺少显式混合扩展' "$dir/output" ;;
        opaque*) grep -q '不透明环境混合要求' "$dir/output" ;;
        wait*) grep -q '等待双眼遮罩交换链' "$dir/output" ;;
        *) grep -q '该帧无法使用 Soft' "$dir/output" ;;
    esac
    if grep -Eq '最近提交使用|手柄的姿态参与' "$dir/output"; then exit 1; fi
done
echo "$arms" >> "$dir/logcat"
restart 0 reload
grep -q '最近提交使用 Soft，filter=q3-soft route=soft' "$dir/output"
if grep -Eq '该帧无法使用|手柄的姿态参与' "$dir/output"; then exit 1; fi
grep -q '双臂使用了高精度 IOBT' "$dir/output"
echo 'Q3Depth: Depth skipped: no active hand tracker (0)' >> "$dir/logcat"
restart 3 reload
grep -q '此前提交的 filter=q3-soft' "$dir/output"
if grep -q '最近提交使用' "$dir/output"; then exit 1; fi
echo 'Q3Depth: Depth skipped: depth outside current tracking interval (0)' >> "$dir/logcat"
invoke status > "$dir/output"
grep -q '采集时间与当前定位不匹配' "$dir/output"
if grep -q '最近提交使用' "$dir/output"; then exit 1; fi
for event in 'LOCAL recentered' 'camera paused'; do
    echo 'Q3Depth: Depth mask submitted, pixels L=110 R=88, rows=bottom edge=soft filter=q3-soft scene=reference body=3 fidelity=high controller=3 route=soft' >> "$dir/logcat"
    restart 0 reload
    grep -q '双臂使用了高精度 IOBT' "$dir/output"
    grep -q '左右手柄的姿态参与' "$dir/output"
    if [ "$event" = 'LOCAL recentered' ]; then reason='本地坐标系已重新定位'
    else reason='透视相机已暂停'; fi
    echo "Q3Depth: Projection reset: $event" >> "$dir/logcat"
    echo 'Q3Depth: Depth stream ready: provider=Shell start=module swapchain=Shell' >> "$dir/logcat"
    restart 3 reload
    grep -q "$reason，投影已重置，等待新的前景提交" "$dir/output"
    grep -q '尚无可确认的前景提交记录' "$dir/output"
    if grep -Eq '当前行序有深度前景提交记录|最近提交使用|使用了高精度|手柄的姿态参与|最近 Touch 采样' "$dir/output"; then exit 1; fi
    echo "$arms" >> "$dir/logcat"
    restart 0 reload
    grep -q '最近提交使用 Soft' "$dir/output"
    if grep -q '投影已重置' "$dir/output"; then exit 1; fi
done
for camera in 1 2 3 0; do
    echo "Q3Depth: Camera state=$camera flags=0" >> "$dir/logcat"
    invoke status > "$dir/output"
    case "$camera" in
        1) grep -q '等待系统恢复' "$dir/output" ;;
        2) grep -q '等待应用重建透视' "$dir/output" ;;
        3) grep -q '本次会话无法恢复' "$dir/output" ;;
        0) grep -q '等待新的前景提交' "$dir/output" ;;
    esac
    if grep -Eq '当前行序有深度前景提交记录|手柄的姿态参与|最近提交使用' "$dir/output"; then exit 1; fi
done
echo 'Q3Depth: Depth mask submitted, pixels L=110 R=0, rows=bottom edge=soft filter=q3-soft scene=reference body=0 fidelity=unknown controller=1 route=soft' >> "$dir/logcat"
restart 0 reload
grep -q '左手柄的姿态参与' "$dir/output"
if grep -Eq '只使用手部追踪|等待新的前景提交|使用了高精度' "$dir/output"; then exit 1; fi
echo 'Q3Depth: Depth mask submitted, pixels L=0 R=88, rows=bottom edge=soft filter=q3-soft scene=reference body=2 fidelity=low controller=2 route=soft' >> "$dir/logcat"
restart 0 reload
grep -q '右臂使用了低精度身体关节' "$dir/output"
grep -q '右手柄的姿态参与' "$dir/output"
if grep -q '只使用手部追踪' "$dir/output"; then exit 1; fi
# The hint bits are per hand, independent of periodic Touch samples.
both='Q3Depth: Depth mask submitted, pixels L=110 R=88, rows=bottom edge=soft filter=q3-soft scene=reference body=0 fidelity=unknown controller=3 route=soft ageMs=12'
for mask in 1 2 3 0; do
    echo "$both handHint=$mask" >> "$dir/logcat"
    restart 0 reload
    case "$mask" in
        1) hinted=左手柄; tracked=右手柄 ;;
        2) hinted=右手柄; tracked=左手柄 ;;
        3) hinted=左右手柄; tracked= ;;
        0) hinted=; tracked=左右手柄 ;;
    esac
    if [ -n "$hinted" ]; then
        grep -q "最近前景提交中，${hinted}的搜索区域由手腕和掌心位置结合手柄输入信息估算，未使用握持或指向姿态" "$dir/output"
    elif grep -q '手柄的搜索区域' "$dir/output"; then exit 1; fi
    if [ -n "$tracked" ]; then
        grep -q "最近前景提交中，${tracked}的姿态参与" "$dir/output"
    elif grep -q '手柄的姿态参与' "$dir/output"; then exit 1; fi
    if grep -q '只使用手部追踪' "$dir/output"; then exit 1; fi
done
echo "$sdk handHint=1" >> "$dir/logcat"
restart 0 reload
grep -q '最近前景提交中，左手柄的搜索区域' "$dir/output"
grep -q '右臂使用了高精度 IOBT' "$dir/output"
if grep -q '手柄的姿态参与' "$dir/output"; then exit 1; fi
echo 'Q3Depth: Depth mask submitted, pixels L=110 R=88, rows=bottom edge=soft filter=q3-soft scene=reference body=0 fidelity=unknown controller=0 route=soft' >> "$dir/logcat"
restart 0 reload
grep -q '只使用手部追踪' "$dir/output"
grep -q '最近提交使用 Soft' "$dir/output"
if grep -Eq '手柄的姿态参与|手柄的搜索区域' "$dir/output"; then exit 1; fi
echo 'Q3Depth: xrEndFrame -2, disabling projected layer for this session' >> "$dir/logcat"
invoke soft
restart 3 reload
[ "$(cat "$dir/props/debug.q3depth.edge")" = hard ]
restart 3 start
[ "$(cat "$dir/props/debug.q3depth.edge")" = hard ]
[ "$(cat "$dir/props/debug.q3depth.iobt")" = off ]
grep -q '其他应用的透视手臂已关闭' "$dir/output"
grep -q '主控室只使用 Soft' "$dir/output"
echo 1 > "$dir/iobt_count"
invoke on
[ "$(cat "$dir/props/debug.q3depth.iobt")" = 0312 ]
invoke status >/dev/null
# Only approved UIDs get a game report. No raw app logs, UID list or
# false success from old mapped versions or a PID reused by another app.
cat >> "$dir/base/mount.sh" <<'EOF'
q3_live_owned() { [ -e "$dir/game" ]; }
q3_iobt_mounted() { printf '10101\n10102\n10103\n'; }
EOF
touch "$dir/game"
for pid in 777 778 779 780; do
    mkdir -p "$dir/proc/$pid/root"
    echo "Uid: $((pid+9324))" > "$dir/proc/$pid/status"
    echo "0 r-x 0 0 1 $dir/app_lib/libq3depth.so" > "$dir/proc/$pid/maps"
done
echo "Uid: 10105" > "$dir/proc/779/status"
echo "0 r-x 0 0 1 /old/libq3depth.so" > "$dir/proc/778/maps"
echo 'Q3Depth: Game session ready, layer limit=16 Vulkan=1' > "$dir/game_log"
echo "$sdk" >> "$dir/game_log"
echo 'Q3Depth: do-not-print' >> "$dir/game_log"
invoke status > "$dir/output"
grep -q '检查了 2 个运行进程，1 个已映射本版图层路径' "$dir/output"
grep -q '部分进程未看到本版图层清单' "$dir/output"
grep -q '应用日志有 Soft 前景提交记录' "$dir/output"
if grep -Eq 'do-not-print|当前行序有深度前景提交记录' "$dir/output"; then exit 1; fi
echo 'Q3Depth: Soft unavailable: need two free layers (0)' >> "$dir/game_log"
invoke status > "$dir/output"
grep -q '应用反馈.*需要两个空闲图层' "$dir/output"
if grep -q '应用日志有 Soft' "$dir/output"; then exit 1; fi
echo 'Q3Depth: OpenXR layer negotiation OK (Q3Depth 0.3.11)' >> "$dir/game_log"
echo "$sdk" >> "$dir/game_log"
invoke status > "$dir/output"
grep -q '应用加载了其他版本' "$dir/output"
if grep -q '应用日志有 Soft' "$dir/output"; then exit 1; fi
echo 'Q3Depth: OpenXR layer negotiation OK (Q3Depth 0.3.12)' >> "$dir/game_log"
echo 'Q3Depth: IOBT tracking-only session ready' >> "$dir/game_log"
invoke status > "$dir/output"
grep -q '应用会话仅请求身体追踪' "$dir/output"
echo 'Q3Depth: Game session ready, layer limit=16, Vulkan=0, GLES=1, supportsEnvironmentDepth=1' > "$dir/game_log"
invoke status > "$dir/output"
grep -q '应用图形接口为 OpenGL ES' "$dir/output"
if grep -q '未提供可用的 Vulkan' "$dir/output"; then exit 1; fi
echo 'Q3Depth: Depth skipped: xrCreateEnvironmentDepthProviderMETA (-1000118003)' >> "$dir/game_log"
invoke status > "$dir/output"
grep -q '运行时拒绝了环境深度或透视权限' "$dir/output"
echo 'Q3Depth: Depth skipped: GLES 3.1 reader or current EGL context (0)' >> "$dir/game_log"
invoke status > "$dir/output"
grep -q '无法读取 OpenGL ES 深度' "$dir/output"
echo 'Q3Depth: Game layer inactive: scope or mode' >> "$dir/game_log"
invoke status > "$dir/output"
grep -q '应用未读到当前版本的全局启用设置' "$dir/output"
echo 'Q3Depth: Game layer inactive: graphics or extension support' >> "$dir/game_log"
invoke status > "$dir/output"
grep -q '缺少支持的图形接口或 OpenXR 扩展' "$dir/output"
: > "$dir/proc/777/maps"
invoke status > "$dir/output"
grep -q '未确认其他应用加载本版图层' "$dir/output"
rm "$dir/game"
invoke off
[ "$(cat "$dir/props/debug.q3depth.iobt")" = off ]
for token in 038 039 0310 0311 other; do
    echo "$token" > "$dir/props/debug.q3depth.iobt"
    invoke off
    [ "$(cat "$dir/props/debug.q3depth.iobt")" = "$token" ]
done
restart 0 reload
echo 222 > "$dir/pid"
status=0
invoke reload || status=$?
[ "$status" = 1 ]
[ ! -e "$dir/error" ]
cat >> "$dir/base/mount.sh" <<'EOF'
q3_live_owned() { [ -f "$dir/owned" ]; }
q3_remove_live() { rm -f "$dir/owned"; }
q3_unmounted() { [ ! -f "$dir/owned" ]; }
EOF
touch "$dir/owned"
echo '/apk/libopenxr_loader.so' > "$dir/proc/222/maps"
echo 'OpenXR-Loader: XR_APILAYER_LOCAL_q3depth failed to load with message dlopen failed' > "$dir/logcat"
: > "$dir/am.log"
restart 1 start
[ ! -e "$dir/owned" ]
[ "$(cat "$dir/private/mode")" = off ]
[ "$(cat "$dir/prefs/debug_mr_occlusions_override")" = 0 ]
[ ! -e "$dir/props/debug.oculus.ptHandOverlay" ]
[ "$(grep -c 'start -S' "$dir/am.log")" = 1 ]
[ "$(grep -c 'start --user' "$dir/am.log")" = 1 ]
echo 'q3_prepare_layer() { touch "$dir/owned"; }' >> "$dir/base/mount.sh"
touch "$dir/reject_iobt"
: > "$dir/am.log"
restart 1 start
[ ! -e "$dir/owned" ] && [ ! -s "$dir/am.log" ] || exit 1
[ "$(cat "$dir/props/debug.q3depth.iobt")" = off ]
rm "$dir/reject_iobt" "$dir/absent"
touch "$dir/reject"
: > "$dir/am.log"
restart 1 start
[ ! -e "$dir/owned" ] && [ ! -s "$dir/am.log" ] || exit 1
[ "$(cat "$dir/private/mode")" = off ]
[ "$(cat "$dir/props/debug.q3depth.iobt")" = off ]
[ "$(cat "$dir/prefs/debug_mr_occlusions_override")" = 0 ]
[ ! -e "$dir/props/debug.oculus.ptHandOverlay" ]
echo 'module guard, rollback and per-process diagnostics tests passed'
