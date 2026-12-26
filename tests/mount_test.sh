#!/bin/sh
# Only use a private tree. Fake both namespaces, all mounts, SELinux and uid/gid.
set -eu
umask 077
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
BASE=$work/base
STATE=$work/private
XR_DIR=$work/odm
APP_LIB_DIR=$work/app-lib
LIVE_JSON=$XR_DIR/api_layers/implicit.d/q3depth.json
SYS_JSON=$work/system.json
SYS_LIB=/system/lib64/libq3depth.so
info=$work/proc/self/mountinfo
mkdir -p "$BASE/system/lib64" "$STATE" "$XR_DIR" "$work/apex" \
    "$work/proc/self/ns" "$work/proc/1/ns" "$work/proc/sys/kernel/random"
cp module/layer.json "$BASE/"
echo stub > "$BASE$SYS_LIB"
for arch in aarch64 armv7a-vfp; do
    item=active_runtime.$arch.json
    echo runtime > "$work/apex/$item"
    ln -s "$work/apex/$item" "$XR_DIR/$item"
done
echo fake-id > "$work/proc/sys/kernel/random/uuid"
ln -s 'mnt:[1]' "$work/proc/1/ns/mnt"
ln -s 'mnt:[1]' "$work/proc/self/ns/mnt"
sed "s|/proc/|$work/proc/|g;s|/apex/com.meta.xr/|$work/apex/|g" module/mount.sh > "$work/mount.sh"
. "$work/mount.sh"
_q3p_user() { _id=0; [ "$failure" != prefs ]; }
am() { [ "$1" = get-current-user ] && echo 0; }
shell_uid() { [ "$1" = 0 ] || return 1; VRUID=10127; }
q3_iobt_off() { [ "$failure" != app_off ] && echo off >> "$work/stops"; }
stat() {
    case "$2" in
        %g) echo 10127 ;;
        %u:%g:%a)
            case "$3" in
                "$APP_LIB_DIR"|"$APP_LIB_DIR/libq3depth.so")
                    group=0
                    [ "$failure" != dir_owner ] || group=50 ;;
                *)
                    app=${3##*/q3iobt-}
                    group=${app%.json}
                    [ "$failure" != app_group ] || group=0 ;;
            esac
            echo "0:$group:$(command stat -c %a "$3")" ;;
        *) return 1 ;;
    esac
}
chown() {
    case "$1" in
        0:10127) return 0 ;;
        0:0) [ "$2" = "$STATE/live/apps" ] && [ "$3" = "$2/libq3depth.so" ] ;;
        0:10112|0:19999|0:1020[1-6]|0:1021[2-5])
            [ "${2##*/}" = "q3iobt-${1#0:}.json" ] && [ "$failure" != app_owner ] ;;
        *) echo "$*" > "$work/unexpected"; return 1 ;;
    esac
}
cmd() {
    case "$*" in
        'package query-activities --components --user 0 -a android.intent.action.MAIN -c com.oculus.intent.category.VR')
            echo 'com.test.oculus/.Main'
            echo '    com.test.indented/.MainActivity   '
            echo 'com.test.oculus/.AlsoMain'
            echo 'com.test.platform/.VrSystem'
            echo 'com.test.armv7/.Launcher'
            echo 'com.test.other/.Launcher'
            echo 'com.test.shared/.Launcher'
            echo 'com.test.hidden/.Launcher'
            echo 'com.test.disabled/.Launcher'
            echo 'com.test.dupe1/.Launcher'
            echo 'com.oculus.vrshell/.HomeActivity'
            [ "$failure" != query ] ;;
        'package query-activities --components --user 0 -a android.intent.action.MAIN -c org.khronos.openxr.intent.category.IMMERSIVE_HMD')
            echo 'com.test.openxr/com.test.openxr.MainActivity'
            echo 'com.test.oculus/.Main'
            echo '    com.test.indented/.MainActivity   '
            [ "$failure" != query ] ;;
        *) echo "$*" > "$work/unexpected"; return 1 ;;
    esac
}
dumpsys() {
    case "$*" in
        'package packages')
            echo scan >> "$work/scans"
            [ -e "$work/packages" ] || return 1
            cat "$work/packages"
            [ "$failure" != truncated ] ;;
        'package check-permission com.oculus.permission.BODY_TRACKING '*)
            [ "$5" = 0 ] || return 1
            case "$4" in
                com.test.ok|com.test.last) echo 0 ;;
                com.test.denied) echo -1 ;;
                com.test.unknown) echo "0 not confirmed" ;;
                com.test.failed) echo 0; return 1 ;;
                *) echo "$*" > "$work/unexpected"; return 1 ;;
            esac ;;
        *) echo "$*" > "$work/unexpected"; return 1 ;;
    esac
}
chcon() { [ "$failure" != labels ]; }
mount() {
    echo "$*" >> "$work/events"
    case "$*" in
        "-t tmpfs -o mode=0755,size=1m,nodev,nosuid tmpfs $STATE/live")
            echo "1 2 3 4 $STATE/live rw" >> "$info" ;;
        "-t tmpfs -o remount,ro,nodev,nosuid tmpfs $STATE/live")
            [ "$failure" != readonly ] && touch "$work/ro" ;;
        "-o bind $STATE/live/apps $APP_LIB_DIR")
            [ -e "$work/ro" ] && [ "$failure" != app_bind ] || return 1
            [ ! -e "$XR_DIR/.q3depth" ] && [ ! -e "$work/data_under" ] || exit 93
            mv "$APP_LIB_DIR" "$work/data_under"
            cp -a "$STATE/live/apps" "$APP_LIB_DIR"
            echo "14 1 0:5 /apps $APP_LIB_DIR ro,nosuid,nodev - tmpfs tmpfs ro" >> "$info"
            if [ "$failure" = app_lib ]; then echo corrupt > "$APP_LIB_DIR/libq3depth.so"; fi ;;
        "-o bind $STATE/live $XR_DIR")
            [ "$failure" != bind ] && [ -e "$work/ro" ] || return 1
            if [ -d "$STATE/live/apps" ]; then
                q3_app_matches || { echo "app not verified" > "$work/unexpected"; return 1; }
                [ "$failure" != odm_after_app ] || return 1
            fi
            mv "$XR_DIR" "$work/original"
            cp -a "$STATE/live" "$XR_DIR"
            echo "1 2 3 4 $XR_DIR ro" >> "$info"
            if [ "$failure" = corrupt ]; then echo broken > "$LIVE_JSON"; fi ;;
        *) echo "$*" > "$work/unexpected"; return 1 ;;
    esac
}
umount() {
    echo "umount $*" >> "$work/events"
    case "$*" in
        "$STATE/live")
            rm -rf "$STATE/live" "$work/ro"
            sed -i "\\| $STATE/live |d" "$info" ;;
        "$APP_LIB_DIR"|"-l $APP_LIB_DIR")
            [ ! -e "$XR_DIR/.q3depth" ] || { echo "order" > "$work/unexpected"; return 1; }
            [ "$failure" != app_umount ] || return 1
            [ "$failure" != app_busy ] || [ "$1" = -l ] || return 1
            [ -d "$work/data_under" ] || { echo "foreign" > "$work/unexpected"; return 1; }
            rm -rf "$APP_LIB_DIR"
            mv "$work/data_under" "$APP_LIB_DIR"
            sed -i "\\| $APP_LIB_DIR |d" "$info" ;;
        "$XR_DIR"|"-l $XR_DIR")
            [ "$failure" != odm_umount ] || return 1
            [ "$failure" != busy ] || [ "$1" = -l ] || return 1
            [ -d "$work/original" ] || return 1
            rm -rf "$XR_DIR"
            mv "$work/original" "$XR_DIR"
            sed -i "\\| $XR_DIR |d" "$info" ;;
        *) echo "$*" > "$work/unexpected"; return 1 ;;
    esac
}
must_fail() {
    if "$@"; then echo "Unexpected success $*"; exit 1; fi
}
failure=
must_fail q3_prepare_layer 2>/dev/null
: > "$info"
must_fail q3_prepare_layer
echo "1 2 3 4 / ro" > "$info"
touch "$XR_DIR/.other"
must_fail q3_prepare_layer
rm "$XR_DIR/.other"
[ ! -e "$work/events" ]
for failure in labels readonly bind corrupt; do
    must_fail q3_prepare_layer
    q3_stock_runtime
    [ ! -e "$STATE/live.token.new" ] && [ ! -e "$STATE/live.token" ] || exit 1
    [ ! -e "$work/ro" ] && [ ! -e "$work/original" ] || exit 1
done
failure=prefs
q3_prepare_layer
q3_live_owned
grep -Fq "\"$XR_DIR/libq3depth.so\"" "$LIVE_JSON"
cmp "$BASE$SYS_LIB" "$XR_DIR/libq3depth.so"
[ ! -e "$work/ro" ]
cp "$work/events" "$work/copy"
q3_prepare_layer
cmp "$work/events" "$work/copy"
# An incompatible existing manifest must not be silently accepted.
echo invalid >> "$LIVE_JSON"
must_fail q3_prepare_layer
must_fail q3_prepare_layer shell 1
must_fail q3_prepare_layer global 1
[ ! -e "$work/stops" ]
cmp "$work/events" "$work/copy"
# Do not detach a private copy and lose the token for the global bind.
ln -sfn 'mnt:[2]' "$work/proc/self/ns/mnt"
must_fail q3_remove_live
q3_live_owned
ln -sfn 'mnt:[1]' "$work/proc/self/ns/mnt"
echo foreign > "$STATE/live.token"
must_fail q3_remove_live
cmp "$work/events" "$work/copy"
echo fake-id > "$STATE/live.token"
failure=busy
q3_remove_live
grep -Fq "umount -l $XR_DIR" "$work/events"
[ ! -e "$STATE/live.token" ]
q3_stock_runtime
[ ! -e "$work/unexpected" ]
# Realistic packages dump, with per-user grants and no "requested"
# section for some packages. Include non-matches that must not be queried.
pkg() {
    echo "  Package [$1] (c1):"
    echo "    appId=$2"
    echo "    primaryCpuAbi=${3:-arm64-v8a}"
    echo "    User 0: ceDataInode=477 installed=${4:-true} hidden=false"
    echo "    User 1: ceDataInode=478 installed=true hidden=false"
    echo "    install permissions:"
    echo "      com.oculus.permission.${5:-BODY_TRACKING}: granted=true, userId=0"
}
{
    echo 'Packages:'
    pkg com.test.last 19999
    pkg com.test.denied 10102
    pkg com.test.failed 10103
    pkg com.test.unknown 10104
    pkg com.oculus.vrshell 10127
    pkg com.test.other 10105 arm64-v8a false
    pkg com.test.x86 10106 x86_64
    pkg com.test.armv7 10107 armeabi-v7a
    pkg com.test.null 10108 null
    pkg com.test.wrong 10109 arm64-v8a true BODY_TRACKING_EXTRA
    pkg com.test.bad 1000
    pkg com.test.high 20000
    pkg com.test.shared 10110
    echo '    sharedUser=SharedUserSetting{aaaa}'
    pkg com.test.dupe1 10111
    pkg com.test.dupe2 10111
    echo '  Package [com.test.ok] (def):'
    echo '    userId=10112'
    echo '    primaryCpuAbi=arm64-v8a'
    echo '    requested permissions:'
    echo '      com.oculus.permission.BODY_TRACKING'
    echo '    User 0: installed=true'
    echo 'Hidden system packages:'
    pkg com.test.system 10113
} > "$work/packages"
failure=
VRUID=10127
dest=$XR_DIR/api_layers/implicit.d
[ "$(q3_iobt_uids)" = "$(printf '10112\n19999')" ]
# Controller-only titles need no body permission. Include VR activities
# and XR-specific declarations, excluding platform services and flat apps.
mv "$work/packages" "$work/legacy"
{
    sed '/^Hidden system packages:/,$d' "$work/legacy"
    pkg com.test.oculus 10201 arm64-v8a true INTERNET
    pkg com.test.openxr 10202 arm64-v8a true INTERNET
    pkg com.test.hands 10203 arm64-v8a true HAND_TRACKING
    pkg com.test.scene 10204 arm64-v8a true USE_SCENE
    pkg com.test.passthrough 10205 arm64-v8a true PASSTHROUGH
    pkg com.test.vr 10206 arm64-v8a true INTERNET
    echo '    android.hardware.vr.headtracking'
    pkg com.test.auth 10212 arm64-v8a true INTERNET
    echo '    org.khronos.openxr.permission.OPENXR'
    pkg com.test.sysxr 10213 arm64-v8a true INTERNET
    echo '    org.khronos.openxr.permission.OPENXR_SYSTEM: granted=true'
    pkg com.test.api 10214 arm64-v8a true INTERNET
    echo '    android.software.xr.api.openxr'
    pkg com.test.indented 10215 arm64-v8a true INTERNET
    pkg com.test.flat 10207 arm64-v8a true INTERNET
    echo '    org.khronos.openxr.permission.OPENXR_FAKE'
    echo '    android.software.xr.api.openxrextra'
    pkg com.test.flat2 10216 arm64-v8a true INTERNET
    pkg com.test.fake 10208 arm64-v8a true HAND_TRACKING_EXTRA
    pkg com.test.platform 10209 arm64-v8a true HAND_TRACKING
    echo '    pkgFlags=[ SYSTEM HAS_CODE ]'
    pkg com.test.hidden 10210 arm64-v8a true USE_SCENE | sed 's/hidden=false/hidden=true/g'
    pkg com.test.disabled 10211 arm64-v8a true HAND_TRACKING | sed 's/hidden=false/hidden=false enabled=2/g'
} > "$work/packages"
[ "$(q3_iobt_uids)" = "$(printf '10112\n10201\n10202\n10203\n10204\n10205\n10206\n10212\n10213\n10214\n10215\n19999')" ]
failure=query
[ "$(q3_iobt_uids)" = "$(printf '10112\n10203\n10204\n10205\n10206\n10212\n10213\n10214\n19999')" ]
failure=
q3_prepare_layer global 1
[ "$(q3_iobt_count)" = 12 ]
q3_remove_live
mv "$work/legacy" "$work/packages"
[ "$(q3_iobt_count)" = 0 ]
rmdir "$APP_LIB_DIR"
for failure in truncated dir_owner app_owner app_group app_bind app_lib odm_after_app; do
    q3_prepare_layer
    q3_live_matches
    [ "$(q3_iobt_count)" = 0 ]
    [ "$(command stat -c %a "$dest")" = 750 ]
    [ "$(command stat -c %a "$XR_DIR/libq3depth.so")" = 640 ]
    q3_unmounted "$APP_LIB_DIR"
    q3_remove_live
done
failure=
# Preserve other directories, private files, symlinks and unrelated mounts.
[ -d "$APP_LIB_DIR" ] && [ "$(command stat -c %a "$APP_LIB_DIR")" = 700 ]
echo keep > "$APP_LIB_DIR/.private"
q3_prepare_layer
[ "$(q3_iobt_count)" = 0 ]
q3_remove_live
[ "$(cat "$APP_LIB_DIR/.private")" = keep ]
mv "$APP_LIB_DIR" "$work/private-data"
ln -s "$work/private-data" "$APP_LIB_DIR"
q3_prepare_layer
[ "$(q3_iobt_count)" = 0 ]
q3_remove_live
[ -L "$APP_LIB_DIR" ] && [ "$(cat "$APP_LIB_DIR/.private")" = keep ]
rm "$APP_LIB_DIR"
mkdir -m 0755 "$APP_LIB_DIR"
q3_prepare_layer
[ "$(q3_iobt_count)" = 0 ]
q3_remove_live
[ "$(command stat -c %a "$APP_LIB_DIR")" = 755 ]
chmod 0700 "$APP_LIB_DIR"
cp "$info" "$work/stock"
echo "50 1 0:9 / $APP_LIB_DIR rw - ext4 other rw" >> "$info"
q3_prepare_layer
[ "$(q3_iobt_count)" = 0 ]
q3_remove_live
grep -q 'ext4 other' "$info"
cp "$work/stock" "$info"
q3_prepare_layer
q3_live_matches
must_fail q3_iobt_live_matches
[ "$(q3_iobt_count)" = 2 ]
[ "$(command stat -c %a "$dest")" = 755 ]
[ "$(command stat -c %a "$LIVE_JSON")" = 640 ]
[ "$(command stat -c %a "$XR_DIR/libq3depth.so")" = 640 ]
grep -Fq ""$XR_DIR/libq3depth.so"" "$LIVE_JSON"
q3_app_matches
cmp "$STATE/live.token" "$APP_LIB_DIR/.q3depth"
for app in 10112 19999; do grep -Fq ""$APP_LIB_DIR/libq3depth.so"" "$dest/q3iobt-$app.json"; done
# A replaced or stacked mount must never be detached. If ODM is already
# gone, keep the token and allow retrying just the second unmount.
cp "$info" "$work/good"
sed -i 's| /apps | /foreign |' "$info"
must_fail q3_app_owned
[ "$(q3_iobt_count)" = 0 ]
must_fail q3_remove_live
q3_stock_runtime
[ -s "$STATE/live.token" ] && [ -d "$work/data_under" ] || exit 1
grep ' /apps ' "$work/good" > "$work/entry"
cat "$work/stock" "$work/entry" "$work/entry" > "$info"
must_fail q3_app_owned
must_fail q3_remove_live
cat "$work/stock" "$work/entry" > "$info"
echo foreign > "$APP_LIB_DIR/.q3depth"
must_fail q3_remove_live
must_fail q3_prepare_layer
cp "$STATE/live.token" "$work/new-token"
echo older > "$STATE/live.token"
must_fail q3_remove_live
must_fail q3_prepare_layer
[ "$(cat "$STATE/live.token")" = older ]
cp "$work/new-token" "$STATE/live.token"
cp "$STATE/live.token" "$APP_LIB_DIR/.q3depth"
failure=app_umount
must_fail q3_remove_live
[ -s "$STATE/live.token" ]
failure=app_busy
q3_remove_live
grep -Fq "umount -l $APP_LIB_DIR" "$work/events"
[ ! -e "$STATE/live.token" ] && [ ! -e "$work/data_under" ] || exit 1
q3_prepare_layer
failure=odm_umount
must_fail q3_remove_live
q3_live_owned
q3_app_matches
failure=
cp "$work/events" "$work/copy"
q3_prepare_layer
cmp "$work/events" "$work/copy"
# Refresh requires current ownership and a valid layer. If the in-process
# switch fails, the temporary mount remains intact.
failure=app_off
must_fail q3_prepare_layer shell 1
cmp "$work/events" "$work/copy"
[ "$(q3_iobt_count)" = 2 ]
failure=
cp "$work/scans" "$work/before"
q3_prepare_layer shell 1
q3_live_matches
cmp "$work/scans" "$work/before"
[ "$(cat "$work/stops")" = off ]
[ "$(q3_iobt_count)" = 0 ]
[ ! -e "$dest/q3iobt-10112.json" ] && [ ! -e "$dest/q3iobt-19999.json" ]
[ "$(command stat -c %a "$dest")" = 750 ]
[ "$(command stat -c %a "$XR_DIR/libq3depth.so")" = 640 ]
cp "$work/events" "$work/copy"
q3_prepare_layer shell 0
cmp "$work/events" "$work/copy"
q3_prepare_layer global 1
q3_live_matches
[ "$(q3_iobt_count)" = 2 ]
# Unchanged verified sets must not interrupt running apps. An incomplete
# dump must not be mistaken for removing every package.
cp "$work/events" "$work/copy"
q3_prepare_layer global 1
failure=truncated
q3_prepare_layer global 1
failure=
mv "$work/packages" "$work/old_packages"
q3_prepare_layer global 1
[ "$(q3_iobt_count)" = 2 ]
cmp "$work/events" "$work/copy"
# A complete dump without eligible apps must remove the old manifests.
printf 'Packages:\n' > "$work/packages"
q3_prepare_layer global 1
[ "$(q3_iobt_count)" = 0 ]
mv "$work/old_packages" "$work/packages"
q3_prepare_layer global 1
[ "$(q3_iobt_count)" = 2 ]
cp "$work/events" "$work/copy"
chmod 0644 "$dest/q3iobt-10112.json"
must_fail q3_prepare_layer
must_fail q3_prepare_layer shell 1
cmp "$work/events" "$work/copy"
[ "$(q3_iobt_count)" = 0 ]
q3_remove_live
q3_stock_runtime
# Magisk/hot-switch equivalent, using only the fixture's library.
SYS_LIB=$work/installed.so
cp "$BASE/system/lib64/libq3depth.so" "$SYS_LIB"
mkdir -p "$BASE$work"
cp "$SYS_LIB" "$BASE$SYS_LIB"
sed -i "s|/system/lib64/libq3depth.so|$SYS_LIB|" "$BASE/layer.json"
cp "$BASE/layer.json" "$SYS_JSON"
# Magisk upgrades keep the data directory, but reboot removes all tmpfs
# mounts. Retire legacy tokens only after entering init's namespace.
cp "$work/events" "$work/copy"
for release in 037 038 039 0310 0311; do
    echo "old-$release" > "$STATE/live.token"
    if [ "$release" != 037 ]; then echo apps >> "$STATE/live.token"; fi
    ln -sfn 'mnt:[2]' "$work/proc/self/ns/mnt"
    must_fail q3_prepare_layer shell 0
    [ -s "$STATE/live.token" ]
    ln -sfn 'mnt:[1]' "$work/proc/self/ns/mnt"
    q3_prepare_layer shell 0
    [ ! -e "$STATE/live.token" ]
    cmp "$work/events" "$work/copy"
done
failure=app_owner
q3_prepare_layer
q3_stock_runtime
[ "$(q3_iobt_count)" = 0 ]
failure=
printf 'old-0311\napps\n' > "$STATE/live.token"
q3_prepare_layer
q3_iobt_live_matches
grep -qx 'fake-id' "$STATE/live.token"
must_fail q3_live_matches
[ "$(q3_iobt_count)" = 2 ]
[ ! -e "$LIVE_JSON" ] && [ ! -e "$XR_DIR/libq3depth.so" ] || exit 1
q3_app_matches
for app in 10112 19999; do grep -Fq ""$APP_LIB_DIR/libq3depth.so"" "$dest/q3iobt-$app.json"; done
echo wrong > "$APP_LIB_DIR/libq3depth.so"
must_fail q3_iobt_live_matches
[ "$(q3_iobt_count)" = 0 ]
cp "$BASE$SYS_LIB" "$APP_LIB_DIR/libq3depth.so"
q3_iobt_live_matches
cp "$work/scans" "$work/before"
q3_prepare_layer shell 1
q3_stock_runtime
[ "$(q3_iobt_count)" = 0 ]
q3_prepare_layer shell 0
q3_stock_runtime
cmp "$work/scans" "$work/before"
cmp "$BASE/layer.json" "$SYS_JSON"
cmp "$BASE$SYS_LIB" "$SYS_LIB"
q3_prepare_layer global 1
q3_iobt_live_matches
[ "$(q3_iobt_count)" = 2 ]
cp "$work/events" "$work/copy"
rm "$work/packages"
q3_prepare_layer
cmp "$work/events" "$work/copy"
[ "$(q3_iobt_count)" = 2 ]
touch "$dest/foreign.json"
must_fail q3_iobt_live_matches
must_fail q3_prepare_layer shell 1
must_fail q3_prepare_layer global 1
[ "$(q3_iobt_count)" = 0 ]
rm "$dest/foreign.json"
echo changed > "$SYS_LIB"
[ "$(q3_iobt_count)" = 0 ]
must_fail q3_iobt_live_matches
must_fail q3_prepare_layer
must_fail q3_prepare_layer shell 1
cp "$BASE$SYS_LIB" "$SYS_LIB"
echo changed > "$dest/q3iobt-10112.json"
must_fail q3_iobt_live_matches
must_fail q3_prepare_layer
must_fail q3_prepare_layer global 1
cmp "$work/events" "$work/copy"
q3_remove_live
q3_stock_runtime
q3_prepare_layer
q3_stock_runtime
[ "$(q3_iobt_count)" = 0 ]
[ ! -e "$work/unexpected" ] && [ ! -e "$work/data_under" ] || exit 1
[ "$(command stat -c %a "$APP_LIB_DIR")" = 700 ]
[ "$(cat "$work/private-data/.private")" = keep ]
echo 'temporary OpenXR mount, IOBT per-UID manifests and namespace tests passed'
