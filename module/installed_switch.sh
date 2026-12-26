#!/system/bin/sh
# Called by the checked 0312 launcher under its fd 8 lock. Existing Magisk
# mounts only. Never open the system targets or installed module for writing.
umask 077
BASE=/data/adb/q3depth-test-0312
ACTIVE=/data/adb/modules/q3depth
PENDING=/data/adb/modules_update/q3depth
ACTION=$1
SCOPE=${2:-}
if [ -n "$SCOPE" ] || [ "$#" -gt 2 ]; then
    [ "$ACTION" = start ] && [ "$#" = 2 ] || exit 2
    case "$SCOPE" in shell|global) ;; *) echo "范围仅支持 shell 或 global。"; exit 2 ;; esac
fi
. "$BASE/paths.sh"
. "$BASE/prefs.sh"
. "$BASE/mount.sh"
fail() { echo "停止。$*" >&2; exit 1; }
q3_run() {
    if [ "$1" = "$BASE" ] && [ "$2" = start ] && [ -n "$SCOPE" ]; then
        sh "$1/q3.sh" start "$SCOPE" 8>&-
    else
        sh "$1/q3.sh" "$2" 8>&-
    fi
}
regular() { [ -f "$1" ] && [ ! -L "$1" ]; }
# The active version must be the exact release being replaced, including all
# scripts executed during rollback. Magisk copies layer.json into system/.
installed_release() (
    [ ! -L "$ACTIVE" ] && cd "$ACTIVE" || exit 1
    for f in paths.sh prefs.sh runtime.sh mount.sh q3.sh layer.json system/lib64/libq3depth.so; do
        regular "$f" || exit 1
    done
    if sha256sum -c - >/dev/null 2>&1 <<'END_032'
a35abc00ef5f56de693482d78700e845a4a1dc9487036936f79e160ef1b41543  q3.sh
c997def21230d8c20bf42c345348dcd443db8734331b326e6a90dadfc6d4e7ea  paths.sh
dc2efb255e4b449f85df5e337ad584615b2883c9195d09b33b056f17396aa008  prefs.sh
09a52c25fc1ac10760be378ec25a8e63be7eb10da90fa060a46c2d0b58c5c887  runtime.sh
563b8a38841ad395af15a2ea2c775ffaded94980421a0d0f411eb0f5cacf0016  mount.sh
ee4ca902a8f04e156918c334467d92d8c8add51cf79f6d0cd4b8d0ff3f85717b  layer.json
94d7306f8beb1c603ec930a15675468bb497808d66173f7fbdec5098436ecdb3  system/lib64/libq3depth.so
END_032
    then echo 0.3.2
    elif sha256sum -c - >/dev/null 2>&1 <<'END_033'
651455be3a0d8be113ec7f5b545bab2dfe953a2f8a89e83d55c95486580cf7c9  q3.sh
c997def21230d8c20bf42c345348dcd443db8734331b326e6a90dadfc6d4e7ea  paths.sh
dc2efb255e4b449f85df5e337ad584615b2883c9195d09b33b056f17396aa008  prefs.sh
09a52c25fc1ac10760be378ec25a8e63be7eb10da90fa060a46c2d0b58c5c887  runtime.sh
563b8a38841ad395af15a2ea2c775ffaded94980421a0d0f411eb0f5cacf0016  mount.sh
cacd2dc75db13fea22a69fc4359cf81dd686fa2ea74e165f1193f217681e9479  layer.json
4df4a215faaa18b8c498eca76402c4117433cbef7a02f7acf7c7f16daa4beaca  system/lib64/libq3depth.so
END_033
    then echo 0.3.3
    elif sha256sum -c - >/dev/null 2>&1 <<'END_034'
f279981291db0611609ae1f97a8c08692b5570d259679be306384cf9de5e9c75  q3.sh
f71448821f74f258cca9b88652a37b2b55beaad5a5ec26431417692bb4605c34  paths.sh
dc2efb255e4b449f85df5e337ad584615b2883c9195d09b33b056f17396aa008  prefs.sh
09a52c25fc1ac10760be378ec25a8e63be7eb10da90fa060a46c2d0b58c5c887  runtime.sh
563b8a38841ad395af15a2ea2c775ffaded94980421a0d0f411eb0f5cacf0016  mount.sh
56821920f0fb2072f1e2c8f281bd9a121db6a64be918fa618f26d7a11ed26f04  layer.json
4a85cad6c83ea1a335d4ff35b8b77726f0b9de8faa6d463552eeaf3ff5db77f2  system/lib64/libq3depth.so
END_034
    then echo 0.3.4
    elif sha256sum -c - >/dev/null 2>&1 <<'END_035'
f2c48d885e23747c5fd2b228b85390312feb1eb7666b7f790c160d7b1d4c2bbe  q3.sh
f71448821f74f258cca9b88652a37b2b55beaad5a5ec26431417692bb4605c34  paths.sh
dc2efb255e4b449f85df5e337ad584615b2883c9195d09b33b056f17396aa008  prefs.sh
09a52c25fc1ac10760be378ec25a8e63be7eb10da90fa060a46c2d0b58c5c887  runtime.sh
563b8a38841ad395af15a2ea2c775ffaded94980421a0d0f411eb0f5cacf0016  mount.sh
432e420f91588b588ce72ea70424c257f4734b67f16af47a6e36725107145620  layer.json
d7a6a9496b1744cee8982cf96ae68609d43d26fc16c3300e00752a044bb34a02  system/lib64/libq3depth.so
END_035
    then echo 0.3.5
    elif sha256sum -c - >/dev/null 2>&1 <<'END_036'
6bdffbe293ad8103055e266cea4d9694714bf4c898e9121567b5d8952d2877cc  q3.sh
f71448821f74f258cca9b88652a37b2b55beaad5a5ec26431417692bb4605c34  paths.sh
dc2efb255e4b449f85df5e337ad584615b2883c9195d09b33b056f17396aa008  prefs.sh
09a52c25fc1ac10760be378ec25a8e63be7eb10da90fa060a46c2d0b58c5c887  runtime.sh
563b8a38841ad395af15a2ea2c775ffaded94980421a0d0f411eb0f5cacf0016  mount.sh
66183c5dab4f26454d120e21ac9e130fc2fd4095246dbf5fac2ac495d8d1ebcb  layer.json
bf82354902c26133d35c715e73f087667bb710de9ec9b2708cce4bae3ab97d85  system/lib64/libq3depth.so
END_036
    then echo 0.3.6
    elif sha256sum -c - >/dev/null 2>&1 <<'END_037'
57db33da3bbab7c02182c3081672ee1fe2e50a86f7ea1afef503c1ed671a8e45  q3.sh
f71448821f74f258cca9b88652a37b2b55beaad5a5ec26431417692bb4605c34  paths.sh
dc2efb255e4b449f85df5e337ad584615b2883c9195d09b33b056f17396aa008  prefs.sh
09a52c25fc1ac10760be378ec25a8e63be7eb10da90fa060a46c2d0b58c5c887  runtime.sh
563b8a38841ad395af15a2ea2c775ffaded94980421a0d0f411eb0f5cacf0016  mount.sh
5f23c1304e26cbdf8c00fbe305c0a47edce2c619b6183dcd9b817b91202c9734  layer.json
150cf22cbdae911d67ed75db45e246eb3a4fa464c36cc91006c884119a3a5439  system/lib64/libq3depth.so
END_037
    then echo 0.3.7
    elif sha256sum -c - >/dev/null 2>&1 <<'END_038'
0e3e71b0f0871fdaff5f5c7fb24c68b64e3aeb0ff73dc104e1bcb5179ce326e4  q3.sh
6ef77004a952a7f3fff96bd637bb6735650f21ae50528e6a723a0a67fed5ad89  paths.sh
dc2efb255e4b449f85df5e337ad584615b2883c9195d09b33b056f17396aa008  prefs.sh
09a52c25fc1ac10760be378ec25a8e63be7eb10da90fa060a46c2d0b58c5c887  runtime.sh
945bdf7031b61961faa20b4db9e28c8ee29c0db5661b34cd7ce112ab41416f82  mount.sh
f62a28b3d19132a99f0839568848469f997eb283b7fddc82dd7854eb26e9f245  layer.json
607c916dcfaca6a187f73528ccd3e19e70f169fdd3c65651dc2ca0141fe36fad  system/lib64/libq3depth.so
END_038
    then echo 0.3.8
    elif sha256sum -c - >/dev/null 2>&1 <<'END_039'
6137aa7b571ef0f7de450e24ac29433256c850eb7f88cb17aad1de3b281dd412  q3.sh
86988f8a2d977c1aca7bac3b27df8e760c563836adfa7465ae8d8565319b828c  paths.sh
dc2efb255e4b449f85df5e337ad584615b2883c9195d09b33b056f17396aa008  prefs.sh
09a52c25fc1ac10760be378ec25a8e63be7eb10da90fa060a46c2d0b58c5c887  runtime.sh
d87614dbf40ccff1c1e418535f5ac04af3ca6c35aac6f2d757de13c817c43931  mount.sh
867fddc0ef541875d11b5dc09cba6b3f82927855cebf1371e1cfe68f8c1a8e7d  layer.json
fd48630ce79ed1068f018ee0149abb0284566cb9f9fd58b23bbc1f459dbe2861  system/lib64/libq3depth.so
END_039
    then echo 0.3.9
    elif sha256sum -c - >/dev/null 2>&1 <<'END_0310'
9891b7e5790d1aea98f79297b2c59609b5575b9117065069b5ffc207a5d3ffdb  q3.sh
fb27b2eab6febf55a7c7dd5f5c09babc7c6d3817ce6d057bdfd4542e716cd8ee  paths.sh
dc2efb255e4b449f85df5e337ad584615b2883c9195d09b33b056f17396aa008  prefs.sh
09a52c25fc1ac10760be378ec25a8e63be7eb10da90fa060a46c2d0b58c5c887  runtime.sh
d87614dbf40ccff1c1e418535f5ac04af3ca6c35aac6f2d757de13c817c43931  mount.sh
6c41aa7cab1d0e3340d3d1166fd9a5bd1d3db419bf57661cf83e9ed4c6412760  layer.json
89574384338f4d7bf47abab9fc34a9bc0ec5085936e05d3e37eee2f4144a5539  system/lib64/libq3depth.so
END_0310
    then echo 0.3.10
    elif sha256sum -c - >/dev/null 2>&1 <<'END_0311'
52ba63e4f0dd107e9bfb05a2b1aa0b13578affb99dec63c2ae1169ae03aa0cc2  q3.sh
254761009c1d4e77a53dff22ce2248a6f6207cc8d3ae20d976f751d88ba380b3  paths.sh
dc2efb255e4b449f85df5e337ad584615b2883c9195d09b33b056f17396aa008  prefs.sh
09a52c25fc1ac10760be378ec25a8e63be7eb10da90fa060a46c2d0b58c5c887  runtime.sh
d87614dbf40ccff1c1e418535f5ac04af3ca6c35aac6f2d757de13c817c43931  mount.sh
a0c5633a33978aa37840620f2f44efbe8d06dea8475da6064f95df5cf8dd631a  layer.json
9daac56055ba4a783dda00c13323cc2686db5e418fcc77fbe60d17c106b8296f  system/lib64/libq3depth.so
END_0311
    then echo 0.3.11
    else exit 1; fi
)
pair_matches() {
    regular "$1$SYS_JSON" && regular "$1$SYS_LIB" &&
    cmp -s "$1$SYS_JSON" "$2/layer.json" && cmp -s "$1$SYS_LIB" "$2$SYS_LIB"
}
file_id() { stat -c '%d:%i' "$1"; }
mount_id() {
    awk '$1=="mnt_id:" && $2 ~ /^[0-9]+$/ {print $2; ok=1} END {exit !ok}' /proc/self/fdinfo/7 7<"$1"
}
read_only() {
    awk -v path="$1" -v id="$2" '$1==id && $5==path && $6 ~ /(^|,)ro(,|$)/ {ok=1} END {exit !ok}' /proc/self/mountinfo
}
permissions() {
    [ "$(stat -c '%u:%g:%a' "$1")" = "0:$VRUID:640" ] &&
    [ "$(stat -c '%u:%g:%a' "$2")" = "0:0:644" ]
}
# Toybox matches a remount against /proc/mounts by source AND target.
# File binds list the backing device instead of the source pathname. Seal
# our own tmpfs first so both files inherit ro, as in the ODM launcher.
stage_owned() (
    [ -d "$STAGE" ] && [ ! -L "$STAGE" ] && regular "$REC/stage.id" &&
        read -r id file < "$REC/stage.id" &&
        [ "$(mount_id "$STAGE")" = "$id" ] && [ "$(file_id "$STAGE")" = "$file" ] || exit 1
    awk -v path="$STAGE" -v id="$id" '
        $1==id && $4=="/" && $5==path {
            for (i=7;i<=NF-3;i++)
                if ($i=="-" && $(i+1)=="tmpfs" && $(i+2)=="tmpfs") ok=1
        }
        END {exit !ok}' /proc/self/mountinfo
)
stage_ready() {
    stage_owned && read_only "$STAGE" "$(mount_id "$STAGE")"
}
prepare_files() (
    mkdir -m 700 "$STAGE" && q3_unmounted "$STAGE" || exit 1
    lower=$(mount_id "$STAGE") || exit 1
    mount -t tmpfs -o mode=0700,size=1m,nodev,nosuid tmpfs "$STAGE" ||
        fail "创建临时内存目录失败。"
    id=$(mount_id "$STAGE") && [ "$id" != "$lower" ] && file=$(file_id "$STAGE") &&
        printf '%s %s\n' "$id" "$file" > "$REC/stage.id" && stage_owned ||
        fail "未能确认新建的临时挂载。"
    cp "$BASE/layer.json" "$STAGE/q3depth.json" &&
    cp "$BASE$SYS_LIB" "$STAGE/libq3depth.so" &&
    chown 0:"$VRUID" "$STAGE/q3depth.json" && chmod 0640 "$STAGE/q3depth.json" &&
    chown 0:0 "$STAGE/libq3depth.so" && chmod 0644 "$STAGE/libq3depth.so" &&
    chcon u:object_r:system_file:s0 "$STAGE/q3depth.json" &&
    chcon u:object_r:system_lib_file:s0 "$STAGE/libq3depth.so" &&
    permissions "$STAGE/q3depth.json" "$STAGE/libq3depth.so" &&
    cmp -s "$BASE/layer.json" "$STAGE/q3depth.json" &&
    cmp -s "$BASE$SYS_LIB" "$STAGE/libq3depth.so" && stage_owned ||
        fail "临时文件、权限或标签校验失败。"
    mount -t tmpfs -o remount,ro,nodev,nosuid tmpfs "$STAGE" && stage_ready ||
        fail "临时内存目录未能切换为只读，系统文件尚未绑定。"
    echo "0312 临时目录已验证为只读。"
)
release_stage() {
    [ ! -L "$STAGE" ] || return 1
    if ! q3_unmounted "$STAGE"; then
        stage_owned && umount "$STAGE" && q3_unmounted "$STAGE" || return 1
    fi
    [ ! -e "$STAGE" ] || rmdir "$STAGE"
}
bind_one() (
    target=$1
    src=$STAGE/${target##*/}
    entry=$REC/$2
    stage_ready && old=$(mount_id "$target") && before=$(file_id "$target") &&
        after=$(file_id "$src") && [ "$before" != "$after" ] || exit 1
    printf '%s %s %s -\n' "$old" "$before" "$after" > "$entry" || exit 1
    mount -o bind "$src" "$target" || fail "绑定 $target 失败。"
    new=$(mount_id "$target") && [ "$new" != "$old" ] &&
        [ "$(file_id "$target")" = "$after" ] || fail "绑定后 $target 的挂载身份不符。"
    printf '%s %s %s %s\n' "$old" "$before" "$after" "$new" > "$entry.tmp" &&
        mv "$entry.tmp" "$entry" || exit 1
    [ "$(mount_id "$target")" = "$new" ] && read_only "$target" "$new" &&
        [ "$(file_id "$target")" = "$after" ] && cmp -s "$src" "$target" ||
        fail "绑定后 $target 的只读或内容校验失败。"
)
# Inspect both records before changing either mount. Check identity again
# immediately before unmount, including before the lazy fallback.
inspect_one() (
    target=$1
    entry=$REC/$2
    if [ ! -e "$entry" ]; then
        [ "$3" != active ] && [ ! -L "$entry" ] && cmp -s "$target" "$ACTIVE$target"
        exit $?
    fi
    regular "$entry" && read -r old before after new < "$entry" || exit 1
    now=$(mount_id "$target") && file=$(file_id "$target") || exit 1
    if [ "$old" = "$now" ] && [ "$before" = "$file" ]; then
        [ "$3" != active ] && cmp -s "$target" "$ACTIVE$target"
        exit $?
    fi
    [ "$now" != "$old" ] && [ "$file" = "$after" ] &&
        [ "$(file_id "$STAGE/${target##*/}")" = "$after" ] &&
        { [ "$now" = "$new" ] || { [ "$new" = - ] && [ "$transaction" = 1 ]; }; } || exit 1
    case "$3" in
        active) read_only "$target" "$now" ;;
        restore)
            umount "$target" 2>/dev/null || {
                [ "$(mount_id "$target")" = "$now" ] &&
                    [ "$(file_id "$target")" = "$after" ] && umount -l "$target" || exit 1
            }
            [ "$(mount_id "$target")" = "$old" ] && [ "$(file_id "$target")" = "$before" ] ;;
        check) exit 0 ;;
    esac
)
inspect_pair() {
    [ ! -L "$STAGE" ] || return 1
    if [ "$1" = active ]; then stage_ready || return 1
    elif ! q3_unmounted "$STAGE"; then stage_owned || return 1
    fi
    inspect_one "$SYS_JSON" manifest "$1" && inspect_one "$SYS_LIB" library "$1"
}
restore() {
    inspect_pair check && inspect_pair restore && pair_matches '' "$ACTIVE" || {
        echo "挂载已变化或仍在使用，保留现场与切换记录。"
        return 1
    }
    release_stage || { echo "系统文件已恢复，临时内存目录待释放，保留记录。"; return 1; }
    rm -f "$REC/manifest" "$REC/library" "$REC/manifest.tmp" "$REC/library.tmp" \
        "$REC/stage.id" && rmdir "$REC" || return 1
    echo "已撤回临时切换，系统路径恢复到 $installed。"
}
abort_switch() {
    trap - EXIT HUP INT TERM
    [ "$transaction" = 1 ] || return 0
    if [ "$launched" = 1 ] && ! q3_run "$BASE" off; then
        # Leave the 0312 trial recoverable until its app mounts are gone.
        echo "未确认已停用 0.3.12，保留本次切换记录。请重试 off 或 rollback。" >&2
        return 1
    fi
    restore || return 1
    if [ "$launched" = 1 ] || [ "$retired" = 1 ]; then
        if [ "$previous" = depth ]; then q3_run "$ACTIVE" start
        else q3_run "$ACTIVE" reload; fi
    fi
}
# Check the process's actual file mapping as well as the current namespace.
mapped() (
    pid=$(pidof "$PKG" 2>/dev/null)
    case "$pid" in ''|*[!0-9]*) exit 1 ;; esac
    proc=/proc/$pid
    [ "$(awk '$1=="Uid:" {print $2; exit}' "$proc/status")" = "$VRUID" ] &&
        pair_matches "$proc/root" "$BASE" || exit 1
    ino=$(stat -c %i "$SYS_LIB") && dev=$(stat -c %d "$SYS_LIB") || exit 1
    # Linux dev_t encoded by stat, compared against /proc/PID/maps major:minor.
    device=$(printf '%02x:%02x' "$(((dev>>8)&4095))" "$(((dev&255)|((dev>>12)&1048320)))")
    awk -v ino="$ino" -v device="$device" '
        $NF ~ /\/libq3depth[.]so$/ && $2 ~ /x/ && $4==device && $5==ino {ok=1}
        END {exit !ok}' "$proc/maps" && [ "$(pidof "$PKG" 2>/dev/null)" = "$pid" ]
)
case "$ACTION" in start|status|off|rollback) ;; *) exit 2 ;; esac
[ "$(id -u)" = 0 ] && check_device && q3_main_namespace &&
    [ "$(am get-current-user)" = 0 ] && shell_uid 0 || fail "设备、主用户或挂载命名空间不匹配。"
if _q3p_user && [ "$_id" != 0 ]; then fail "请切回主用户。"; fi
[ ! -L "$BASE" ] && [ ! -L "$ACTIVE" ] && regular "$SYS_JSON" &&
    regular "$SYS_LIB" && permissions "$SYS_JSON" "$SYS_LIB" ||
    fail "系统清单或图层库的权限或用户不匹配。"
boot=$(cat /proc/sys/kernel/random/boot_id) || exit 1
case "$boot" in ''|*[!a-fA-F0-9-]*) fail "开机 ID 异常。" ;; esac
REC=$BASE/switch.$boot
STAGE=$REC/files
[ ! -L "$REC" ] || fail "切换记录异常。"
transaction=0
launched=0
retired=0
if pair_matches "$ACTIVE" "$BASE" && pair_matches '' "$BASE" && [ ! -e "$REC" ]; then
    version=0312
    runner=$BASE
elif installed=$(installed_release) && pair_matches "$ACTIVE" "$ACTIVE"; then
    if [ -d "$REC" ]; then
        inspect_pair check || fail "挂载身份已变化，保留原文件。"
        version=temporary
        runner=$BASE
    elif pair_matches '' "$ACTIVE"; then
        version=original
        runner=$ACTIVE
    else
        # A trial over Magisk owns both binds under its own per-boot record.
        # Don't stack another trial or call a script from an earlier unpack.
        for trial in 0311 0310 039 038 037 036 035 034 033a 033; do
            if [ -d "/data/adb/q3depth-test-$trial/switch.$boot" ]; then
                fail "发现本次开机的 $trial 临时切换记录。请先用 Q3Depth-$trial.sh rollback 撤回，确认恢复后再用 Q3Depth-0312.sh start。"
            fi
        done
        fail "系统文件与已安装的 $installed 不一致，未改动挂载。"
    fi
else fail "未找到本项目发布的 0.3.2 至 0.3.12，未改动挂载。"; fi
# Since 038, application-only binds can coexist with the Magisk layer.
# Use only the version identified by installed_release and its own path.
prior_apps=0
prior_dir=
case "$version:${installed:-}" in
    original:0.3.8) prior_dir=${APP_LIB_DIR%-0312-lib}-038-lib ;;
    original:0.3.9) prior_dir=${APP_LIB_DIR%-0312-lib}-039-lib ;;
    original:0.3.10) prior_dir=${APP_LIB_DIR%-0312-lib}-0310-lib ;;
    original:0.3.11) prior_dir=${APP_LIB_DIR%-0312-lib}-0311-lib ;;
esac
prior_app_matches() (
    BASE=$ACTIVE
    APP_LIB_DIR=$prior_dir
    q3_iobt_live_matches
)
prior_app_bound() (
    APP_LIB_DIR=$prior_dir
    q3_app_owned
)
# Require both the mount token and this version's manifest/library pair.
[ ! -e "$LIVE_JSON" ] && [ ! -L "$LIVE_JSON" ] || fail "存在临时 ODM 主页图层，暂不切换。"
if [ -e "$XR_DIR/.q3depth" ] || [ -e "$STATE/live.token" ]; then
    if [ ! -e "$XR_DIR/.q3depth" ] && q3_unmounted "$XR_DIR"; then
        # Reboot removes temporary mounts. If only the app bind survived a
        # failed cleanup, take it down under q3.sh's normal lock.
        if [ -n "$prior_dir" ] && prior_app_bound; then
            prior_apps=1
        fi
    elif [ -n "$prior_dir" ]; then
        prior_app_matches || fail "旧版应用清单或临时挂载来源不明，暂不切换。"
        prior_apps=1
    else
        q3_iobt_live_matches || fail "额外应用清单或临时挂载来源不明，暂不切换。"
    fi
fi
echo "检测到 Magisk 开机图层 ${installed:-0.3.12}。"
case "$ACTION" in
    status)
        q3_run "$runner" status || exit $?
        if [ "$version" != original ] && mapped; then echo "已确认 VrShell 映射 0.3.12 图层库。"; fi
        exit 0 ;;
    start|rollback)
        for mod in "$ACTIVE" "$PENDING"; do
            [ ! -e "$mod/disable" ] && [ ! -e "$mod/remove" ] || fail "模块已停用或待卸载。"
        done ;;
esac
case "$ACTION" in
    off|rollback)
        [ "$ACTION" != rollback ] || [ "$version" != 0312 ] || fail "当前已正式安装 0.3.12，没有临时绑定可回退。"
        if [ "$version" = temporary ]; then
            q3_run "$BASE" off && restore || exit 1
            runner=$ACTIVE
        elif [ "$ACTION" = off ]; then
            [ "$version" = 0312 ] || fail "0.3.12 未挂载，保留当前设置。"
            q3_run "$BASE" off || exit 1
        fi
        if [ "$ACTION" = rollback ]; then q3_run "$ACTIVE" start
        else q3_run "$runner" reload; fi
        exit $? ;;
esac
if [ "$version" = original ]; then
    previous=$(getprop "$MODE")
    mkdir -m 700 "$REC" || fail "临时目录不可用。"
    transaction=1
    trap 'abort_switch' EXIT
    trap 'exit 1' HUP INT TERM
    prepare_files && pair_matches '' "$ACTIVE" || fail "准备临时图层失败。"
    if [ "$prior_apps" = 1 ]; then
        q3_run "$ACTIVE" off || fail "$installed 应用挂载未能正常撤回，保留旧版。"
        retired=1
        [ ! -e "$STATE/live.token" ] && q3_unmounted "$XR_DIR" &&
            q3_unmounted "$prior_dir" ||
            fail "旧版应用图层仍在使用。"
    fi
    echo "本次开机临时切换为 0.3.12，保留已安装的 $installed。"
    bind_one "$SYS_LIB" library && bind_one "$SYS_JSON" manifest || fail "临时只读绑定失败。"
else
    echo "系统路径已是 0.3.12，不重复挂载。"
fi
if [ "$version" != 0312 ]; then
    inspect_pair active || fail "临时切换记录不完整，请先使用 off 撤回。"
fi
pair_matches '' "$BASE" && permissions "$SYS_JSON" "$SYS_LIB" || fail "新版图层校验失败。"
launched=1
rc=0
q3_run "$BASE" start || rc=$?
case "$rc" in 0|3) ;; *) fail "启动失败，返回码 $rc。" ;; esac
mapped || fail "未确认新进程映射 0.3.12 的图层库。"
transaction=0
trap - EXIT HUP INT TERM
echo "已确认 VrShell 映射 0.3.12 图层库。伸手后用 status 确认前景。"
exit "$rc"
