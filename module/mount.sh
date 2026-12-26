#!/system/bin/sh
# 保留原厂两个运行时符号链接，只读绑定。Magisk 的主页清单在 system，
# 仅当存在其他符合条件的应用时才需要额外的 ODM 清单。
q3_mount_state() {
    # Match a positive result for both states. An unreadable or empty
    # mountinfo must never be treated as proof that a path is unmounted.
    found=$(awk -v path="$1" '
        $5 == path { present=1 }
        END { if (NR) print present ? "mounted" : "absent" }' /proc/self/mountinfo) || return 1
    [ "$found" = "$2" ]
}
q3_unmounted() { q3_mount_state "$1" absent; }
q3_main_namespace() {
    init_ns=$(readlink /proc/1/ns/mnt 2>/dev/null)
    [ -n "$init_ns" ] && [ "$init_ns" = "$(readlink /proc/self/ns/mnt 2>/dev/null)" ] || {
        echo "无法确认当前处于主挂载命名空间。请用 Magisk su -mm -c 运行。"; return 1
    }
}
q3_live_owned() {
    q3_mount_state "$XR_DIR" mounted && [ -s "$XR_DIR/.q3depth" ] && [ -s "$STATE/live.token" ] &&
    cmp -s "$STATE/live.token" "$XR_DIR/.q3depth"
}
# The app library lives at a separate /data path for Android's app linker
# namespace. Bind only the /apps subtree of our sealed tmpfs. Never mount on
# a populated, non-private, symlinked or already-mounted destination.
q3_app_dir() (
    [ -n "$APP_LIB_DIR" ] && [ ! -L "$APP_LIB_DIR" ] && q3_unmounted "$APP_LIB_DIR" || return 1
    [ -e "$APP_LIB_DIR" ] || mkdir -m 0700 "$APP_LIB_DIR" || return 1
    [ -d "$APP_LIB_DIR" ] && [ "$(stat -c %u:%g:%a "$APP_LIB_DIR")" = 0:0:700 ] || return 1
    for f in "$APP_LIB_DIR"/* "$APP_LIB_DIR"/.[!.]* "$APP_LIB_DIR"/..?*; do
        if [ -e "$f" ] || [ -L "$f" ]; then return 1; fi
    done
    return 0
)
q3_app_owned() {
    [ -s "$STATE/live.token" ] && [ ! -L "$APP_LIB_DIR" ] &&
    awk -v path="$APP_LIB_DIR" '
        $5==path {
            count++
            if ($4=="/apps" && $6 ~ /(^|,)ro(,|$)/)
                for (i=7;i<=NF-3;i++)
                    if ($i=="-" && $(i+1)=="tmpfs" && $(i+2)=="tmpfs") ok=1
        }
        END {exit !(count==1 && ok)}' /proc/self/mountinfo &&
    [ -f "$APP_LIB_DIR/.q3depth" ] && [ ! -L "$APP_LIB_DIR/.q3depth" ] &&
    cmp -s "$STATE/live.token" "$APP_LIB_DIR/.q3depth"
}
q3_app_matches() (
    lib=$APP_LIB_DIR/libq3depth.so
    q3_app_owned && [ -f "$lib" ] && [ ! -L "$lib" ] &&
    [ "$(stat -c %u:%g:%a "$APP_LIB_DIR")" = 0:0:755 ] &&
    [ "$(stat -c %u:%g:%a "$lib")" = 0:0:644 ] &&
    cmp -s "$BASE$SYS_LIB" "$lib"
)
q3_release_app() {
    q3_unmounted "$APP_LIB_DIR" && return 0
    q3_app_owned && { umount "$APP_LIB_DIR" 2>/dev/null ||
        { q3_app_owned && umount -l "$APP_LIB_DIR"; }; } &&
    q3_unmounted "$APP_LIB_DIR"
}
q3_remove_live() {
    # Unpublish all JSON before detaching the library. Keep the token until
    # both mounts are gone so a failed second unmount can be retried.
    if q3_live_owned; then
        q3_main_namespace || return 1
        umount "$XR_DIR" 2>/dev/null || {
            q3_live_owned && umount -l "$XR_DIR" || {
                echo "临时挂载仍在使用，重启可解除。"; return 1
            }
        }
    elif [ -e "$LIVE_JSON" ] || [ -e "$XR_DIR/.q3depth" ]; then
        echo "发现来源不明的图层，保留原挂载。"
        return 1
    elif [ ! -s "$STATE/live.token" ]; then
        return 0
    elif ! q3_unmounted "$APP_LIB_DIR" && ! q3_app_owned; then
        echo "无法确认残留的应用库挂载，保留记录。"
        return 1
    fi
    q3_main_namespace && q3_unmounted "$XR_DIR" || {
        echo "本次无法确认临时图层是否已卸载，保留挂载记录。"; return 1
    }
    if grep -qx apps "$STATE/live.token" || q3_app_owned; then
        q3_release_app || {
            echo "额外应用库挂载异常或仍在使用，保留记录，请重试 off。"; return 1
        }
    fi
    rm -f "$STATE/live.token" || return 1
    echo "已卸载本次临时图层。"
}
q3_runtime_links() {
    for a in aarch64 armv7a-vfp; do
        file=active_runtime.$a.json
        [ -f "$1/$file" ] && [ "$(readlink "$1/$file")" = "/apex/com.meta.xr/$file" ] || return 1
    done
}
q3_stock_runtime() {
    [ -d "$XR_DIR" ] && [ ! -L "$XR_DIR" ] && q3_runtime_links "$XR_DIR" || return 1
    for f in "$XR_DIR"/* "$XR_DIR"/.[!.]* "$XR_DIR"/..?*; do
        [ -e "$f" ] || [ -L "$f" ] || continue
        case "${f##*/}" in active_runtime.aarch64.json|active_runtime.armv7a-vfp.json) ;; *) return 1 ;; esac
    done
    q3_unmounted "$XR_DIR"
}
q3_live_manifest() {
    sed "s|$SYS_LIB|$XR_DIR/libq3depth.so|g" "$BASE/layer.json"
}
# Query both Android VR entry point categories. A controller-only game may
# have no tracking permissions at all. Join these results with PackageManager
# data instead of assuming every arm64 process is an OpenXR client.
q3_vr_packages() (
    for category in com.oculus.intent.category.VR org.khronos.openxr.intent.category.IMMERSIVE_HMD; do
        components=$(cmd package query-activities --components --user 0 \
            -a android.intent.action.MAIN -c "$category" 2>/dev/null) || continue
        printf '%s\n' "$components" | awk -F/ '
            {sub(/^[[:space:]]+/,""); sub(/[[:space:]]+$/,"")}
            NF==2 && $1 ~ /^[A-Za-z][A-Za-z0-9_.]*$/ && $2 ~ /^[.A-Za-z_][A-Za-z_$.0-9]*$/ {print "Q3_VR",$1}'
    done
)
# Unique, installed arm64 apps. Keep the previous BODY_TRACKING grant path
# for clients with no launcher entry. Never change PackageManager grants.
q3_iobt_uids() (
    candidates=$({ q3_vr_packages; dumpsys package packages 2>/dev/null && echo Q3_DUMP_OK; } | awk -v vr="$VRUID" '
        function save() {
            if (uid ~ /^1[0-9][0-9][0-9][0-9]$/ && uid != vr) {
                seen[uid]++
                if (pkg ~ /^[A-Za-z][A-Za-z0-9_.]*$/ && pkg != "com.oculus.vrshell" &&
                    arm64 && installed && !shared && !disabled) {
                    if (!platform && (immersive[pkg] || xr)) allow[uid]="vr " pkg
                    else if (declared) allow[uid]="body " pkg
                }
            }
            uid=pkg=""
            arm64=installed=declared=shared=disabled=xr=platform=0
        }
        /^Q3_VR / {immersive[$2]=1; next}
        /^Q3_DUMP_OK$/ {complete=1}
        /^[^[:space:]]/ {
            save()
            packages=($0 ~ /^Packages:[[:space:]]*$/)
            if (packages) found=1
            next
        }
        !packages {next}
        $1=="Package" && $2 ~ /^\[.*\]$/ {
            save()
            pkg=substr($2,2,length($2)-2)
        }
        $1 ~ /^(appId|userId)=[0-9]+$/ {split($1,a,"="); uid=a[2]}
        $1 ~ /^sharedUser=/ {shared=1}
        $1 ~ /^primaryCpuAbi=/ {arm64=($1=="primaryCpuAbi=arm64-v8a")}
        $1 ~ /^(pkgFlags|flags)=/ && /(^|[[:space:]\[])SYSTEM([[:space:]\]]|$)/ {platform=1}
        $1=="User" && $2=="0:" && /[[:space:]]installed=true([[:space:]]|$)/ {
            installed=1
            if (/[[:space:]]((hidden|suspended)=true|enabled=[234])([[:space:]]|$)/) disabled=1
        }
        $1 ~ /^com[.]oculus[.]permission[.](HAND_TRACKING|USE_SCENE|HEADSET_CAMERA|PASSTHROUGH):?$/ ||
          $1 ~ /^org[.]khronos[.]openxr[.]permission[.]OPENXR(_SYSTEM)?:?$/ ||
          $1 ~ /^(android[.]hardware[.]vr[.]headtracking|android[.]software[.]xr[.]api[.]openxr|oculus[.]software[.]handtracking|com[.]oculus[.]feature[.]PASSTHROUGH)$/ {xr=1}
        $1=="com.oculus.permission.BODY_TRACKING" ||
          ($1=="com.oculus.permission.BODY_TRACKING:" && $2 ~ /^granted=true,?$/) {declared=1}
        END {
            if (!complete || !found) exit 1
            for (id in allow) if (seen[id]==1) print id,allow[id]
        }
    ') || return 1
    printf '%s\n' "$candidates" | while read -r app_id kind pkg; do
        if [ "$kind" = vr ]; then echo "$app_id"
        elif [ "$kind" = body ]; then
            grant=$(dumpsys package check-permission com.oculus.permission.BODY_TRACKING "$pkg" 0 2>/dev/null) &&
                [ "$grant" = 0 ] && echo "$app_id"
        fi
    done | sort -u
)
q3_app_manifest() {
    sed "s|$SYS_LIB|$APP_LIB_DIR/libq3depth.so|g" "$BASE/layer.json"
}
# Validate the sealed manifests themselves. In global mode every start
# refreshes the package set. Status only inspects the existing mount.
q3_iobt_mounted() (
    checked=0
    for f in "${1:-$XR_DIR}"/api_layers/implicit.d/*.json; do
        [ -e "$f" ] || [ -L "$f" ] || continue
        [ "${f##*/}" != q3depth.json ] || continue
        if [ "$checked" = 0 ]; then
            q3_app_matches || return 1
            checked=1
        fi
        case "${f##*/}" in q3iobt-*.json) ;; *) return 1 ;; esac
        app_id=${f##*/q3iobt-}
        app_id=${app_id%.json}
        case "$app_id" in 1[0-9][0-9][0-9][0-9]) ;; *) return 1 ;; esac
        [ "$app_id" != "${VRUID:-}" ] && [ -f "$f" ] && [ ! -L "$f" ] &&
            [ "$(stat -c %u:%g:%a "$f")" = "0:$app_id:640" ] &&
            q3_app_manifest | cmp -s - "$f" || return 1
        echo "$app_id"
    done
    [ "$checked" = 1 ] || ! grep -qx apps "$STATE/live.token"
)
q3_iobt_count() (
    q3_live_owned && q3_runtime_links "$XR_DIR" || { echo 0; return; }
    if [ -e "$LIVE_JSON" ]; then
        ref=$LIVE_JSON
        cmp -s "$BASE$SYS_LIB" "$XR_DIR/libq3depth.so" && q3_live_manifest | cmp -s - "$ref" ||
            { echo 0; return; }
    else
        ref=$SYS_JSON
        cmp -s "$BASE$SYS_LIB" "$SYS_LIB" && cmp -s "$BASE/layer.json" "$ref" ||
            { echo 0; return; }
    fi
    ids=$(q3_iobt_mounted) || { echo 0; return; }
    set -- $ids
    echo "$#"
)
q3_iobt_live_matches() (
    q3_live_owned && q3_runtime_links "$XR_DIR" &&
    [ ! -e "$LIVE_JSON" ] && [ ! -L "$LIVE_JSON" ] &&
    [ ! -e "$XR_DIR/libq3depth.so" ] && [ ! -L "$XR_DIR/libq3depth.so" ] &&
    [ "$(stat -c %g "$SYS_JSON")" = "$VRUID" ] &&
    cmp -s "$BASE/layer.json" "$SYS_JSON" && cmp -s "$BASE$SYS_LIB" "$SYS_LIB" &&
    ids=$(q3_iobt_mounted) && [ -n "$ids" ]
)
q3_live_matches() {
    q3_live_owned && q3_runtime_links "$XR_DIR" &&
    [ "$(stat -c %g "$LIVE_JSON")" = "$VRUID" ] &&
    [ "$(stat -c %g "$XR_DIR/libq3depth.so")" = "$VRUID" ] &&
    cmp -s "$BASE$SYS_LIB" "$XR_DIR/libq3depth.so" &&
    q3_live_manifest | cmp -s - "$LIVE_JSON" &&
    q3_iobt_mounted >/dev/null
}
q3_prepare_layer() (
    scope=${1:-global}
    refresh=${2:-0}
    case "$scope" in global|shell) ;; *) return 1 ;; esac
    if ! _q3p_user; then
        _id=$(am get-current-user 2>/dev/null)
        case "$_id" in ''|*[!0-9]*) echo "无法确认当前用户。"; return 1 ;; esac
    fi
    shell_uid "$_id" || return 1
    if [ ! -s "$BASE$SYS_LIB" ] || ! grep -Fq "\"$SYS_LIB\"" "$BASE/layer.json"; then
        echo "缺少本版图层库或清单，确认使用了匹配的 Q3Depth 安装包。"; return 1
    fi
    installed=0
    if [ -e "$SYS_JSON" ]; then
        if ! cmp -s "$SYS_JSON" "$BASE/layer.json" || ! cmp -s "$SYS_LIB" "$BASE$SYS_LIB" ||
            [ "$(stat -c %g "$SYS_JSON")" != "$VRUID" ]; then
            echo "已安装的图层版本或用户与当前不匹配。"
            return 1
        fi
        echo "检测到 Magisk 开机挂载。"
        installed=1
    else
        q3_main_namespace || return 1
    fi
    ids=
    scanned=0
    if q3_live_owned; then
        # A shared token alone also matches our older releases. Check version,
        # user, library and all auxiliary manifests before a scope change.
        if [ "$installed" = 1 ]; then q3_iobt_live_matches
        else q3_live_matches; fi || {
            echo "检测到另一版本、用户或不完整的临时图层，保留原挂载。"
            return 1
        }
        if [ "$refresh" != 1 ] && { [ "$scope" = global ] || [ "$(q3_iobt_count)" = 0 ]; }; then
            return 0
        fi
        if [ "$scope" = global ] && [ "$_id" = 0 ]; then
            # Resolve the new set while the old one is still available.
            # Do not disturb a verified mount on a failed package dump.
            ids=$(q3_iobt_uids) || {
                echo "无法刷新应用清单，保留已验证的原挂载。"
                return 0
            }
            scanned=1
            previous=$(q3_iobt_mounted) || return 1
            [ "$ids" != "$previous" ] || return 0
        fi
        q3_main_namespace && q3_iobt_off && q3_remove_live || return 1
    elif [ "$installed" = 1 ] || [ -s "$STATE/live.token" ]; then
        q3_remove_live || return 1
    fi
    if [ "$installed" = 0 ]; then
        q3_stock_runtime || { echo "无法确认 $XR_DIR 为原厂运行时目录，未覆盖任何文件。"; return 1; }
    fi
    if [ "$scope" = global ] && [ "$_id" = 0 ] && [ "$scanned" = 0 ]; then
        ids=$(q3_iobt_uids) || {
            echo "未能完整读取应用清单，本次仅启用主控室。"
            ids=
        }
    fi
    if [ -n "$ids" ]; then
        q3_main_namespace && q3_bind_live "$ids" && return 0
        [ ! -e "$XR_DIR/.q3depth" ] && [ ! -e "$STATE/live.token" ] || return 1
        echo "额外应用的透视清单未挂载，仅使用 VrShell 图层。"
    fi
    [ "$installed" = 1 ] || q3_bind_live ""
)
q3_bind_live() (
    ids=$1
    q3_stock_runtime || return 1
    staging=$STATE/live
    [ ! -L "$staging" ] && mkdir -p "$staging" && q3_unmounted "$staging" || {
        echo "临时构建目录 $staging 不可用或仍有挂载。"; return 1
    }
    # Allow one page per additional JSON even on 16 KiB builds.
    set -- $ids
    size=$((1 + $# / 48))
    mount -t tmpfs -o "mode=0755,size=${size}m,nodev,nosuid" tmpfs "$staging" || {
        echo "创建临时 tmpfs 失败。"; return 1
    }
    trap 'umount "$staging" || echo "临时构建目录仍有挂载 $staging"
          rm -f "$STATE/live.token.new"' EXIT
    dest=$staging/api_layers/implicit.d
    mkdir -p "$dest" || return 1
    for a in aarch64 armv7a-vfp; do
        ln -s "/apex/com.meta.xr/active_runtime.$a.json" "$staging/active_runtime.$a.json" || return 1
    done
    cat /proc/sys/kernel/random/uuid > "$STATE/live.token.new" && [ -s "$STATE/live.token.new" ] || return 1
    # Mark this transaction before publishing either mount. A plain Shell
    # bind must never try to unmount an unrelated directory under /data.
    if [ -n "$ids" ]; then echo apps >> "$STATE/live.token.new" || return 1; fi
    cp "$STATE/live.token.new" "$staging/.q3depth" &&
    chmod 0755 "$staging" "$staging/api_layers" &&
    chcon -h u:object_r:vendor_configs_file:s0 "$staging" "$staging"/active_runtime.*.json "$staging/api_layers" "$dest" ||
        { echo "无法准备临时目录或标签，未替换原目录。"; return 1; }
    if [ "$installed" = 0 ]; then
        ref=$dest/q3depth.json
        cp "$BASE$SYS_LIB" "$staging/libq3depth.so" &&
        q3_live_manifest > "$ref" &&
        chown 0:"$VRUID" "$dest" "$ref" "$staging/libq3depth.so" &&
        chmod 0750 "$dest" && chmod 0640 "$ref" "$staging/libq3depth.so" &&
        chcon u:object_r:vendor_configs_file:s0 "$ref" &&
        chcon u:object_r:system_lib_file:s0 "$staging/libq3depth.so" ||
            { echo "准备临时图层清单、库或用户权限失败。"; return 1; }
    fi
    if [ -n "$ids" ]; then
        # Keep the original Shell library private. Other apps get a separate
        # copy with no write access and a manifest restricted to their GID.
        apps=$staging/apps
        q3_app_dir && mkdir "$apps" &&
        cp "$STATE/live.token.new" "$apps/.q3depth" &&
        cp "$BASE$SYS_LIB" "$apps/libq3depth.so" &&
        chown 0:0 "$apps" "$apps/libq3depth.so" &&
        chmod 0755 "$dest" "$apps" && chmod 0644 "$apps/libq3depth.so" &&
        chcon u:object_r:system_lib_file:s0 "$apps" "$apps/libq3depth.so" || return 1
        for app_id in $ids; do
            app=$dest/q3iobt-$app_id.json
            q3_app_manifest > "$app" && chown 0:"$app_id" "$app" && chmod 0640 "$app" &&
                chcon u:object_r:vendor_configs_file:s0 "$app" || return 1
        done
    fi
    mount -t tmpfs -o remount,ro,nodev,nosuid tmpfs "$staging" || {
        echo "临时图层无法切换为只读。"; return 1
    }
    q3_runtime_links "$staging" && q3_stock_runtime || {
        echo "运行时链接或原厂目录已变化，取消挂载。"; return 1
    }
    mv -f "$STATE/live.token.new" "$STATE/live.token" || return 1
    if [ -n "$ids" ]; then
        # Check every staged manifest against the sealed library before
        # making the manifest directory visible to any application.
        q3_app_dir && mount -o bind "$apps" "$APP_LIB_DIR" &&
        actual=$(q3_iobt_mounted "$staging") && [ "$actual" = "$ids" ] || {
            echo "未能确认临时应用库或清单，未发布额外图层。"
            q3_remove_live
            return 1
        }
    fi
    if ! q3_stock_runtime || ! mount -o bind "$staging" "$XR_DIR"; then
        echo "无法绑定临时图层到 $XR_DIR。"
        q3_remove_live
        return 1
    fi
    verified=0
    if [ "$installed" = 1 ]; then
        q3_iobt_live_matches && [ "$(q3_iobt_mounted)" = "$ids" ] && verified=1
    else
        q3_live_matches && [ "$(q3_iobt_mounted)" = "$ids" ] && verified=1
    fi
    if [ "$verified" != 1 ]; then
        echo "挂载验证失败，尝试撤回本模块的挂载。"
        q3_remove_live
        return 1
    fi
    echo "已挂载只读 OpenXR 图层。主页 UID $VRUID，额外应用清单 $# 个。"
)
