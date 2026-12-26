#!/system/bin/sh
umask 077
BASE=$(cd "$(dirname "$0")" && pwd -P) || exit 1
. "$BASE/paths.sh"
. "$BASE/prefs.sh"
. "$BASE/runtime.sh"
. "$BASE/mount.sh"
[ "$(id -u)" = 0 ] || { echo "请在目标头显上以 Root 运行。"; exit 1; }
case "${1:-status}" in
    off|status) [ "$(getprop ro.product.device)" = "$DEVICE" ] || { echo "设备不匹配，需要 $DEVICE。"; exit 1; } ;;
    start|on|depth|reload|boot|rows|toggle) check_device || exit 1 ;;
    soft)
        [ "$#" = 1 ] || exit 2
        check_device || exit 1
        echo "0.3.12 已固定使用 Soft，无需切换。"
        exit 0 ;;
    *) echo "用法：sh q3.sh start [global|shell] 或 toggle|on|depth|reload|off|status|rows [bottom|top]"; exit 2 ;;
esac
if [ "${1:-}" = start ]; then
    case "$#:${2:-}" in
        1:|2:shell|2:global) ;;
        *) echo "用法：sh q3.sh start [global|shell]"; exit 2 ;;
    esac
fi
mkdir -p "$STATE" && chmod 0700 "$STATE" || exit 1
exec 9>"$STATE/lock" || exit 1
if [ "${1:-status}" = boot ]; then
    # A simultaneous status check must not cancel the one boot attempt.
    # The boot branch rechecks the mode after acquiring the lock.
    flock 9 9>&9 || exit 1
else
    flock -n 9 9>&9 || { echo "另一次操作还没结束，请稍后重试。"; exit 1; }
fi

q3_set_prop() {
    setprop "$1" "$2" 2>/dev/null || resetprop -n "$1" "$2" || return 1
    [ "$(getprop "$1")" = "$2" ]
}
q3_mode() { q3_set_prop "$MODE" "$1"; }
q3_scope() {
    if [ ! -e "$STATE/scope" ] && [ ! -L "$STATE/scope" ]; then
        echo global
    elif [ -f "$STATE/scope" ] && [ ! -L "$STATE/scope" ] && [ "$(cat "$STATE/scope")" = global ]; then
        echo global
    else
        # A damaged preference must not broaden access.
        echo shell
    fi
}
# Old versions use the same depth mode. Keep their rollback from reactivating
# 0312 in a third-party process that still has our library mapped.
q3_iobt_off() {
    [ "$(getprop "$IOBT")" != 0312 ] || q3_set_prop "$IOBT" off
}
q3_iobt_enable() {
    if [ "$1" = shell ]; then q3_iobt_off; return $?; fi
    count=$(q3_iobt_count 2>/dev/null) || count=
    case "$count" in
        ''|*[!0-9]*|0) q3_iobt_off ;;
        *) q3_set_prop "$IOBT" 0312 ;;
    esac
}
q3_rows() {
    case "$(getprop "$ROWS")" in
        top) echo top ;;
        *) echo bottom ;;
    esac
}
q3_set_rows() {
    case "${1:-}" in
        top|bottom) ;;
        '') q3_rows; return 0 ;;
        *) echo "用法：sh q3.sh rows bottom 或 sh q3.sh rows top"; return 2 ;;
    esac
    if ! q3_set_prop "$ROWS" "$1"; then
        echo "设置深度图行序失败。"
        return 1
    fi
    echo "深度图行序已设为 $1，下一帧有效深度图生效。重启头显后恢复默认 bottom。"
}
q3_pid() {
    # With several users, an arbitrary PID could refer to a different Shell.
    ids=$(pidof "$PKG" 2>/dev/null)
    case "$ids" in ''|*[!0-9]*) return 1 ;; esac
    echo "$ids"
}
q3_mapped() {
    grep -qs '/libq3depth[.]so$' "/proc/$1/maps"
}
q3_tracking_report() (
    case "$(q3_scope)" in
        shell) echo "透视范围设置 shell（主控室透视手臂，仅 VrShell）。" ;;
        global) echo "透视范围设置 global（全局透视手臂，含主控室和兼容应用）。" ;;
    esac
    count=$(q3_iobt_count 2>/dev/null) || count=
    case "$count" in
        ''|*[!0-9]*) echo "其他应用的透视图层清单数量未知。" ;;
        *) echo "已为 $count 个其他应用 UID 发布透视图层清单。这只表示具备加载条件。" ;;
    esac
    if [ "$(getprop "$MODE")" = depth ] && [ "$(getprop "$IOBT")" = 0312 ]; then
        echo "已允许其他符合条件的前台 OpenXR 应用使用透视手臂。追踪和透视取决于应用权限及运行时支持。"
    else
        echo "其他应用的透视手臂已关闭。"
    fi
    # DumpHelper on this build returns PackageManager's integer for user 0.
    # This is informational. Only OpenXR can confirm live joint data.
    grant=$(dumpsys package check-permission com.oculus.permission.BODY_TRACKING "$PKG" 0 2>/dev/null) || grant=
    case "$grant" in
        0) permission=已授权 ;;
        -1) permission=未授权 ;;
        *) permission=未知 ;;
    esac
    echo "主用户 VrShell 的 BODY_TRACKING 权限 $permission。实际追踪情况见下方会话日志。"
    # Body API service describes the whole headset. Do not print or retain
    # the rest of its dump. Conflicting snapshots are inconclusive.
    dumpsys activity service com.oculus.bodyapiservice 2>/dev/null | awk '
        /"iobt(_enabled)?"[[:space:]]*:[[:space:]]*true[[:space:]]*([,}]|$)/ {on=1}
        /"iobt(_enabled)?"[[:space:]]*:[[:space:]]*false[[:space:]]*([,}]|$)/ {off=1}
        END {
            if (on && !off) print "头显全局 IOBT 已启用（iobt=true）。请求可能来自其他应用。"
            else if (off && !on) print "头显全局 IOBT 当前未启用（iobt=false）。"
            else print "头显全局 IOBT 状态未知，未取得明确的服务报告。"
        }'
)
q3_process_report() (
    proc=/proc/$1
    echo "VrShell PID $1"
    if [ -d "$proc/root" ]; then
        for manifest in "$SYS_JSON" "$LIVE_JSON"; do
            if [ -f "$proc/root$manifest" ]; then
                echo "VrShell 命名空间可见 $manifest"
                if [ "$manifest" = "$SYS_JSON" ]; then lib=$SYS_LIB
                else lib=$XR_DIR/libq3depth.so; fi
                if [ ! -f "$proc/root$lib" ]; then
                    echo "VrShell 命名空间中缺少 $lib"
                elif ! cmp -s "$proc/root$lib" "$BASE$SYS_LIB"; then
                    echo "VrShell 可见的图层库与当前安装包不一致。"
                fi
                # Root can inspect paths in the process namespace, but this alone
                # doesn't establish that the app can open or execute the file.
                uid=$(awk '$1=="Uid:" {print $2; exit}' "$proc/status" 2>/dev/null)
                group=$(stat -c %g "$proc/root$manifest" 2>/dev/null)
                echo "VrShell UID ${uid:-未知}，清单所属组 ${group:-未知}"
                if [ -n "$uid" ] && [ -n "$group" ] && [ "$uid" != "$group" ]; then
                    echo "清单组与 VrShell UID 不符，请检查安装用户。"
                fi
            elif [ -f "$manifest" ]; then
                echo "当前脚本能看到 $manifest，VrShell 命名空间中未确认可见。"
            fi
        done
        if [ ! -f "$proc/root$SYS_JSON" ] && [ ! -f "$proc/root$LIVE_JSON" ]; then
            echo "未在 VrShell 命名空间找到图层清单。"
        fi
    else
        echo "无法检查 VrShell 挂载命名空间，进程可能已退出或读取受限。"
    fi
    mapped=0
    if [ ! -r "$proc/maps" ]; then
        echo "无法读取 VrShell 的映射列表。"
    else
        if grep -qs '/libopenxr_loader[.]so$' "$proc/maps"; then
            echo "已确认 OpenXR Loader 映射。"
        else
            echo "未找到独立的 libopenxr_loader.so 映射，Loader 也可能位于 APK 内。"
        fi
        if q3_mapped "$1"; then
            mapped=1
            echo "当前 VrShell 已映射 libq3depth.so，仍需检查会话和实际画面。"
        else
            echo "当前 VrShell 未映射 libq3depth.so。"
        fi
    fi
    # The runtime uses other log tags for the reasons behind XR error -37.
    # Keep only the relevant lines, always restricted to this VrShell PID.
    logs=$(logcat -d --pid="$1" '*:V' 2>/dev/null |
        grep -Ei 'Q3Depth|OpenXR-Loader|ApiLayerInterface|implicit[.]d|xrAcquireEnvironmentDepthImageMETAImpl:|xrStartEnvironmentDepthProviderMETAImpl:|No depth frame available yet' |
        tail -n 200)
    if [ -n "$logs" ]; then
        echo "本 PID 的 OpenXR 和 Q3Depth 最近日志"
        printf '%s\n' "$logs" | tail -n 30
    else
        echo "未读到本 PID 的 Loader 或 Q3Depth 日志。"
    fi
    [ "$mapped" = 1 ] || return 3
    if [ "$(getprop "$MODE")" = boot_wait ]; then
        return 3
    fi
    [ "$(getprop "$MODE")" = depth ] || { echo "未启用深度模式。"; return 3; }
    printf '%s\n' "$logs" | q3_log_report 0 || return 3
)
# The game branch uses the same route checks and translates only known
# diagnostics. Never print package names, raw game logs or a process list.
q3_log_report() (
    # Logcat may be truncated. A successful submit is evidence of sampling,
    # even when the initial sampler log has already rotated out.
    awk -v game="$1" -v rows="$(q3_rows)" -v expectedFilter="$FILTER" '
        function sides(mask) {
            return mask==3 ? "双臂" : mask==2 ? "右臂" : mask==1 ? "左臂" : "无"
        }
        function pads(mask) {
            return mask==3 ? "左右手柄" : mask==2 ? "右手柄" : mask==1 ? "左手柄" : "无"
        }
        function field(key,    i) {
            for (i=1;i<=NF;i++) if (index($i,key "=")==1) return substr($i,length(key)+2)
            return ""
        }
        function resetProjection(keepTouch) {
            level=order=0
            submission=body=controller=handHint=submittedFidelity=""
            hint=detail=resetReason=""
            if (!keepTouch) touch=""
        }
        /xrAcquireEnvironmentDepthImageMETAImpl:/ {
            if (/Depth provider not in running state/) detail="运行时报告深度服务还未运行。"
            if (/Must be called between/) detail="运行时报告取图超出了允许的帧区间。"
            if (/Already acquired/) detail="运行时报告当前帧已有取图请求。"
        }
        /Q3Depth/ {
            # A PID can be reused across hot switches. If negotiation has
            # rotated out of logcat, report the observed route only.
            if (/OpenXR layer negotiation OK/) otherVersion=!/\(Q3Depth 0[.]3[.]12\)/
            resetSession=/OpenXR layer negotiation OK|(VrShell|Game) (OpenXR layer ready|session ready)|IOBT tracking-only session ready/
            if (resetSession) {
                trackingOnly=/IOBT tracking-only session ready/
                backend=""
                resetProjection()
                request=""
                tracking=""
            }
            if (otherVersion) next
            if (/session ready,/ && /GLES=1/) backend="OpenGL ES"
            else if (/session ready,/ && /Vulkan=1/) backend="Vulkan"
            if (/Game layer inactive:/) {
                resetProjection()
                trackingOnly=0
                backend=""
                if (/device or UID/) hint="设备、固件或应用用户不在支持范围内。"
                else if (/scope or mode/) hint="应用未读到当前版本的全局启用设置。"
                else if (/graphics or extension support/) hint="应用缺少支持的图形接口或 OpenXR 扩展。"
            }
            if (/session ready,/ && /Vulkan=0/ && !/GLES=1/) hint="未提供可用的 Vulkan 或 OpenGL ES 会话。"
            else if (/session ready,/ && /supportsEnvironmentDepth=0/) hint="运行时未提供环境深度。"
            # Touch samples are periodic. They do not imply that any
            # controller contributed to a submitted foreground.
            if (/Touch actions=/) {
                actions=field("actions")
                spaces=field("appSpaces")
                grip=field("grip")
                aim=field("aim")
                opaque=field("opaque")
                touch=""
                if (actions ~ /^[0-9]+$/ && spaces ~ /^[0-9]+$/) {
                    touch="最近 Touch 采样记录了 " actions " 个姿态动作和 " spaces " 个应用空间。"
                    if (grip ~ /^[0-3]$/ && aim ~ /^[0-3]$/ && opaque ~ /^[0-3]$/) {
                        touch=touch "握持候选 " pads(grip) "，指向候选 " pads(aim) "。"
                        if (opaque!=0) touch=touch pads(opaque) "使用来源未明的应用姿态作搜索起点。"
                    } else if (field("sync")=="0" || field("recent")=="0")
                        touch=touch "该次未取得可用的同步输入。"
                }
            }
            if (/IOBT request=high /) {
                requestResult=field("result")
                if (requestResult=="0") request="运行时已接受高精度请求，实际精度以关节数据为准。"
                else if (requestResult ~ /^-?[0-9]+$/) request="高精度请求未确认成功，返回码 " requestResult "。"
            }
            if (/IOBT state=/) {
                tracking=field("state")
                fidelity=field("fidelity")
                arms=field("arms")
                result=field("result")
                if (tracking=="paused") {
                    request=""
                    resetProjection()
                }
                if (tracking!="active" || fidelity!=submittedFidelity) body=""
            }
            if (/Shell environment depth provider created|Depth stream ready:|Depth swapchain [0-9]/) {
                level=0
                hint=""
                detail=""
                order=0
            }
            if (/Shell depth pending:/) {
                level=0
                hint="正在等待系统准备深度图。"
                if (/running=0/) hint=hint "深度服务尚未启动。"
                if (/swapchain=0/) hint=hint "尚无深度交换链。"
            }
            if (/Depth skipped:|Shell depth stopped:|Shell depth hand removal=1/) {
                level=0
                hint=""
                order=0
            }
            if (/Depth skipped: no active hand/) hint="尚未跟踪到手、手臂或手柄。请把前臂或手柄移到头显前方。"
            code=$NF ~ /^\(-?[0-9]+\)$/ ? $NF : ""
            if (/Depth skipped: xrCreateEnvironmentDepthProviderMETA/) hint="创建深度服务失败 " code
            if (/Depth skipped: xrCreateEnvironmentDepthSwapchainMETA/) hint="创建深度交换链失败 " code
            if (/Depth skipped: xrStartEnvironmentDepthProviderMETA/) hint="启动深度服务失败 " code
            if (/Depth skipped: xrAcquireEnvironmentDepthImageMETA/) hint="请求深度图失败 " code
            if (/Depth order error .*attempts=|Depth skipped: (Shell )?xrAcquireEnvironmentDepthImageMETA \(-37\)/) {
                level=0
                order=1
                if (/backoff=/) hint="连续 8 次取图顺序错误 (-37)，已暂停模块取图，600 帧后再试。"
                else if (/retry=/) hint="取图顺序错误 (-37)，保留当前服务，12 帧后重试。"
                else if (/Shell xrAcquire/) hint="系统取图顺序错误 (-37)，本帧不再请求。"
                else hint="取图顺序错误 (-37)，请确认当前加载版本。"
            }
            if (/Depth skipped: depth frame not available yet/) hint="运行时暂未返回深度图，预热时可能出现。"
            if (/Depth skipped: depth outside current tracking interval/) {
                level=1
                hint="深度图的采集时间与当前定位不匹配，已跳过该帧。"
            }
            if (/Depth skipped: Vulkan/) hint="Vulkan 深度读取失败。"
            if (/Depth skipped: GLES/) hint="无法读取 OpenGL ES 深度。请确认应用使用 ES 3.1 以上且提交帧时 EGL 上下文有效。"
            if (/Shell depth hand removal=1|Shell removes hand depth/) hint="系统已开启移除手部深度，模块暂停取图。"
            if (/Shell depth hand removal=0/) hint=""
            if (/Depth API sampled |Depth input rows=/) {
                level=1
                hint=""
                order=0
                detail=""
            }
            if (/Depth skipped: no matching foreground pixels/) {
                level=1
                hint="深度图中没有匹配的手、手臂或手柄前景。"
            }
            if (/Soft unavailable:/) {
                level=0
                hint="该帧无法使用 Soft，等待新的前景提交。"
                if (/alpha blend or swapchain API/) hint="缺少显式混合扩展或交换链接口，无法使用 Soft。"
                else if (/need two free layers/) hint="空闲图层不足，Soft 需要两个空闲图层。"
                else if (/opaque mode required/) hint="本帧不满足 Soft 的不透明环境混合要求。"
                else if (/xrEndFrame rejected mask/) hint="运行时拒绝了 Soft 遮罩。"
                else if (/no compatible RGBA8/) hint="运行时无兼容的双眼遮罩格式。"
                else if (/Vulkan/) hint="Soft 的 Vulkan 遮罩渲染失败。"
                else if (/GLES/) hint="Soft 的 OpenGL ES 遮罩渲染失败。"
                else if (/wait mask/) hint="等待双眼遮罩交换链超时或失败。"
            }
            if (/Depth mask submitted, pixels /) {
                resetProjection(1)
                filterName=field("filter")
                route=field("route")
                controller=field("controller")
                handHint=field("handHint")
                if (handHint=="") handHint="0"
                # handHint must be a subset of the two controller bits.
                if (!otherVersion && field("edge")=="soft" && controller ~ /^[0-3]$/ &&
                    handHint ~ /^[0-3]$/ && (handHint=="0" || handHint==controller || controller=="3") &&
                    filterName==expectedFilter && route=="soft") {
                    submission=filterName
                    level=field("rows")==rows ? 2 : 1
                    body=field("body")
                    submittedFidelity=field("fidelity")
                } else {
                    submission="other"
                    level=1
                }
            }
            if (/Depth API unavailable|disabling projected layer|Depth mask projection failed/) {
                level=0
                if (/Depth API unavailable/) hint="会话缺少环境深度或必要的绘制接口。"
                else hint="本次无法提交透视图层。"
            }
            if (/Depth skipped: xr|Depth mask projection failed/ && /[ (]-(1000118003|1000710000)[) ,]/) {
                level=0
                hint="运行时拒绝了环境深度或透视权限。请检查应用获准使用的权限。"
            }
            if (/Projection reset: (LOCAL recentered|camera paused)/) {
                resetProjection()
                resetReason=/LOCAL recentered/ ? "本地坐标系已重新定位" : "透视相机已暂停"
            }
            if (/Camera state=[0-3] /) {
                resetProjection()
                hint="透视状态已更新，等待新的前景提交。"
                if (/Camera state=1 /) hint="透视相机暂时出错，已暂停投影，等待系统恢复。"
                if (/Camera state=2 /) hint="透视相机需要重新初始化，等待应用重建透视。"
                if (/Camera state=3 /) hint="透视相机报告本次会话无法恢复，请重载主页。"
            }
        }
        END {
            if (game) {
                if (backend!="" && !otherVersion) print "应用图形接口为 " backend "。"
                if (otherVersion) print "应用加载了其他版本。请完全退出后重新打开。"
                else if (trackingOnly) print "应用会话仅请求身体追踪，不提交透视图层。"
                else if (level==2) print "应用日志有 Soft 前景提交记录。"
                else if (hint!="") print "应用反馈为 " hint
                else print "应用日志尚未确认 Soft 前景提交。"
                exit 0
            }
            if (trackingOnly) print "VrShell 本次会话仅请求身体追踪，不提交手臂遮挡。"
            failure=(result ~ /^-[0-9]+$/ ? "，返回码 " result : "")
            if (request!="") print "VrShell IOBT " request
            if (tracking=="active") {
                if (fidelity=="high") print "VrShell IOBT 已返回高精度身体关节。"
                else if (fidelity=="low") print "VrShell 已降级到低精度身体追踪，未确认 IOBT 高精度。"
                else print "VrShell 已返回身体关节，精度未知。"
                if (arms ~ /^[1-3]$/) print "可独立定位" sides(arms) "。"
                else if (arms=="0") print "当前没有可独立定位的手臂。"
            }
            else if (tracking=="paused") print "VrShell IOBT 请求已暂停。"
            else if (tracking=="inactive") print "VrShell 身体追踪尚未激活。"
            else if (tracking=="waiting") print "VrShell 正在等待身体追踪" failure "。"
            else if (tracking=="low-confidence") print "VrShell 身体追踪置信度不足，本帧跳过身体关节。"
            else if (tracking=="no-joints") print "VrShell 尚未取得能独立定位手臂的身体关节。"
            else if (tracking=="unavailable" || tracking=="error")
                print "VrShell 身体追踪暂不可用" failure "。" (trackingOnly ? "" : "仍可使用有效的手部或手柄追踪。")
            else if (request=="" && body=="") print "当前日志未确认 VrShell 的 IOBT 状态。"
            if (touch!="") print touch
            if (level==2) {
                if (body ~ /^[1-3]$/) {
                    precision=submittedFidelity=="high" ? "高精度 IOBT" : submittedFidelity=="low" ? "低精度身体关节" : "精度未知的身体关节"
                    print "最近前景提交中，" sides(body) "使用了" precision "定位。"
                } else if (body=="0" && controller=="0") print "最近前景提交只使用手部追踪。"
                # Subtraction clears only the hinted bits, even on awk
                # implementations without bitwise functions.
                tracked=controller-handHint
                if (tracked) print "最近前景提交中，" pads(tracked) "的姿态参与了前景定位。"
                if (handHint!=0)
                    print "最近前景提交中，" pads(handHint) "的搜索区域由手腕和掌心位置结合手柄输入信息估算，未使用握持或指向姿态。"
            }
            if (resetReason!="") print resetReason "，投影已重置，等待新的前景提交。"
            if (hint!="") print hint
            if (order && detail!="") print detail
            if (level==2 && submission==expectedFilter) print "最近提交使用 Soft，filter=" submission " route=soft。"
            else if (otherVersion) print "最近协商的图层版本与 0.3.12 不符，请确认加载的版本。"
            else if (submission=="other") print "最近记录不符合 0.3.12 的提交格式，请确认加载的版本。"
            else if (submission!="") print "此前提交的 filter=" submission " 记录不能确认当前状态。"
            else print "本次会话尚无可确认的前景提交记录。"
            if (level==2) print "当前行序有深度前景提交记录。请在头显中确认指尖方向和手臂位置。"
            if (level==1) print "已读取深度像素，尚未确认当前行序的前景提交。请伸手并检查加载的版本。"
            if (level==0) print "当前尚未确认从 Depth API 读到像素。只加载图层或建立会话不足以确认。"
            exit (level==2 ? 0 : 3)
        }' || return 3
)
# Inspect only processes with a published per-UID manifest. Check the UID
# again before reading this module's own log tag. These are snapshots, not
# proof of a focused foreground game. Status never launches or stops apps.
q3_game_report() (
    [ "$(q3_scope)" = global ] && [ "$(getprop "$IOBT")" = 0312 ] &&
        [ "$(getprop "$MODE")" = depth ] && q3_live_owned || return 0
    ids=$(q3_iobt_mounted 2>/dev/null) && [ -n "$ids" ] || return 0
    active=$(ps -A -o UID,PID 2>/dev/null | awk -v ids="$ids" '
        BEGIN {n=split(ids,a); for (i=1;i<=n;i++) allow[a[i]]=1}
        NF==2 && $1 in allow && $2 ~ /^[0-9]+$/ {print $1,$2}')
    [ -n "$active" ] || return 0
    total=0
    mapped=0
    missing=0
    results=
    while read -r uid pid; do
        proc=/proc/$pid
        [ "$(awk '$1=="Uid:" {print $2; exit}' "$proc/status" 2>/dev/null)" = "$uid" ] || continue
        [ -r "$proc/maps" ] || continue
        total=$((total + 1))
        if ! awk -v lib="$APP_LIB_DIR/libq3depth.so" '$NF==lib && $2~/x/ {ok=1} END {exit !ok}' "$proc/maps" 2>/dev/null; then
            if [ -d "$proc/root" ] && { [ ! -f "$proc/root$XR_DIR/api_layers/implicit.d/q3iobt-$uid.json" ] ||
                [ ! -f "$proc/root$APP_LIB_DIR/libq3depth.so" ]; }; then missing=$((missing + 1)); fi
            continue
        fi
        mapped=$((mapped + 1))
        # Limit logcat work on headsets with several background XR clients.
        [ "$mapped" -le 6 ] || continue
        line=$(logcat -d --pid="$pid" 'Q3Depth:I' '*:S' 2>/dev/null | tail -n 200 | q3_log_report 1)
        results="$results
$line"
    done <<Q3_APPS
$active
Q3_APPS
    [ "$total" -gt 0 ] || return 0
    echo "已发布清单的其他应用中，检查了 $total 个运行进程，$mapped 个已映射本版图层路径。"
    if [ "$missing" -gt 0 ]; then echo "部分进程未看到本版图层清单或应用库，请完全退出后重新打开应用。"; fi
    if [ "$mapped" = 0 ]; then echo "未确认其他应用加载本版图层。请检查 OpenXR 兼容性，并在全局模式下重新打开应用。"; fi
    printf '%s\n' "$results" | awk 'NF && !seen[$0]++'
)
q3_report() (
    current=$(getprop "$MODE")
    echo "设备 $(getprop ro.product.device) / $(getprop ro.build.version.incremental) / Horizon OS $(getprop ro.hzos.build.display_name)"
    echo "当前模式 ${current:-未启用投影}"
    if [ "$current" = boot_wait ]; then
        if grep -q '^开机启用失败' "$STATE/boot.log" 2>/dev/null; then
            echo "开机启用失败。请查看 $STATE/boot.log。"
        else
            echo "正在等待启动。系统报告开机完成后再等 8 秒启用取图。"
        fi
    fi
    echo "0.3.12 深度图行序设置 $(q3_rows)（bottom 为修正方向，top 为旧方向）"
    echo "0.3.12 主控室只使用 Soft，不再切换到旧轮廓。实际提交情况见下方日志。"
    if [ -f "$SYS_JSON" ]; then echo "当前脚本可见 Magisk 图层清单"
    elif q3_live_owned; then echo "当前脚本可见临时图层挂载"
    else echo "当前脚本未检测到本模块的图层挂载"; fi
    for feature in horizonos.software.environment_occlusion com.oculus.software.body_tracking; do
        echo "$feature = $(pm has-feature "$feature" 2>/dev/null)"
    done
    q3_tracking_report
    if [ -z "${1:-}" ]; then q3_game_report; fi
    pid=$(q3_pid)
    verified=0
    if [ -n "$pid" ]; then
        q3_process_report "$pid" && verified=1
    else
        echo "无法确定唯一的 VrShell 进程。"
    fi
    if [ -n "${1:-}" ]; then
        if [ "$1" != "$pid" ] || [ "$pid" != "$(q3_pid)" ]; then
            echo "检测期间 VrShell 进程发生变化，请查看 status。"; return 1
        fi
        case "$current" in
            depth)
                if [ "$verified" != 1 ]; then
                    echo "已重载界面。返回 3 表示尚未确认前景，伸手 10 秒后用 status 查看结果。"
                    return 3
                fi ;;
        esac
    fi
    return 0
)
q3_reload() {
    old=$(pidof "$PKG" 2>/dev/null)
    echo "正在重新加载 VrShell，画面可能短暂变黑。"
    am start -S -W --user current -a android.intent.action.MAIN -c android.intent.category.HOME -n "$PKG/.HomeActivity" ||
        am start --user current -a android.intent.action.MAIN -c android.intent.category.HOME -n "$PKG/.HomeActivity" || return 1
    current=$(getprop "$MODE")
    now=
    for i in 1 2 3 4 5 6 7 8 9 10; do
        sleep 1
        candidate=$(q3_pid)
        case " $old " in *" $candidate "*) continue ;; esac
        [ -n "$candidate" ] || continue
        now=$candidate
        case "$current" in depth) q3_mapped "$now" || continue ;; esac
        sleep 1
        break
    done
    if [ -z "$now" ]; then
        echo "未确认 VrShell 进程已重新启动。不重复强制停止。"
        return 1
    fi
    echo "VrShell 新进程 $now"
    q3_report "$now" && return 0
    check=$?
    # Missing logs or a slow start alone are inconclusive. A loader error
    # naming this layer is a reason to undo the temporary mount immediately.
    if [ "$check" = 3 ] && ! q3_mapped "$now" &&
        logcat -d --pid="$now" 2>/dev/null | grep -i 'q3depth' |
        grep -Eiq 'dlopen failed|failed to load|not accessible|failed negotiation|cannot locate'; then
        echo "OpenXR 加载本模块失败。"
        return 1
    fi
    return "$check"
}
q3_off() {
    rc=0
    echo off > "$STATE/mode" || rc=1
    q3_mode off || rc=1
    q3_iobt_off || rc=1
    # Unmount first so a fresh session cannot load a temporary layer.
    q3_remove_live || rc=1
    # Only 0.1/0.2 wrote native occlusion preferences. Preserve the ability
    # to restore existing backups when updating a previously active module.
    if [ -d "$STATE/runtime.$(_q3r_boot)" ]; then runtime_restore || rc=1; fi
    for backup in "$STATE"/prefs.*; do
        [ -f "$backup" ] || continue
        prefs_restore || rc=1
        break
    done
    echo "可用 reload 让 VrShell 重读偏好。临时挂载繁忙时重启即可清除。"
    return "$rc"
}
q3_checked_reload() {
    q3_reload && return 0
    error=$?
    if [ "$error" = 1 ] && q3_live_owned; then
        echo "未能正常重载，正在撤回本次临时图层并还原设置。"
        q3_off || echo "部分设置未能还原，请检查 status。"
        if q3_unmounted "$XR_DIR"; then
            # A single launch request, never a second force-stop.
            am start --user current -a android.intent.action.MAIN -c android.intent.category.HOME -n "$PKG/.HomeActivity" || :
        fi
    fi
    return "$error"
}
q3_enable() {
    scope=$(q3_scope)
    refresh=0
    if [ "${1:-}" = toggle ] || { [ "${1:-}" = start ] && [ -n "${2:-}" ]; }; then
        scope=$2
        refresh=1
    elif [ "$scope" = global ] && [ "${1:-}" = start ]; then
        # Refresh a saved global selection too, e.g. after installing a game.
        refresh=1
    elif [ "$scope" = shell ] && [ "$(q3_iobt_count)" != 0 ]; then
        refresh=1
    fi
    previous_token=
    if q3_live_owned; then previous_token=$(cat "$STATE/live.token" 2>/dev/null); fi
    if [ -L "$STATE/scope" ] || [ -d "$STATE/scope" ] || [ -L "$STATE/scope.new" ] ||
        ! echo "$scope" > "$STATE/scope.new"; then
        echo "无法保存透视范围，保留原挂载。"
        return 1
    fi
    if ! q3_prepare_layer "$scope" "$refresh"; then
        rm -f "$STATE/scope.new"
        echo "未能接入 OpenXR，未启用 Depth API。请检查固件、安装版本和用户。"
        return 1
    fi
    if ! { echo depth > "$STATE/mode.new" &&
           q3_iobt_enable "$scope" && q3_mode depth &&
           mv -f "$STATE/scope.new" "$STATE/scope" && mv -f "$STATE/mode.new" "$STATE/mode"; }; then
        rm -f "$STATE/mode.new" "$STATE/scope.new"
        if q3_live_owned && { [ -z "$previous_token" ] ||
            [ "$previous_token" != "$(cat "$STATE/live.token" 2>/dev/null)" ]; }; then
            echo "模式写入失败，正在撤回新建的临时挂载并还原设置。"
            q3_off || echo "请检查 status 并重试 off。"
        else
            echo "模式写入失败，请执行 off 还原。"
        fi
        return 1
    fi
    echo "已启用透视手臂，固定使用 Soft。主控室和兼容游戏只使用 Soft，不再切换到旧轮廓。"
}
q3_toggle() {
    # Check under q3.sh's lock so concurrent taps cannot both select the same
    # destination. Do not force-stop any app.
    [ ! -e "$BASE/disable" ] && [ ! -e "$BASE/remove" ] ||
        { echo "模块已停用或待卸载。"; return 1; }
    q3_main_namespace || return 1
    [ "$(am get-current-user)" = 0 ] || { echo "请先切换到主用户。"; return 1; }
    previous_mode=$(cat "$STATE/mode" 2>/dev/null)
    if [ "$(q3_scope)" = global ]; then next_scope=shell
    else next_scope=global; fi
    q3_enable toggle "$next_scope" || return 1
    if [ "$next_scope" = shell ]; then
        echo "已切换到「主控室透视手臂」。仅在 VrShell 显示。"
    else
        echo "已切换到「全局透视手臂」。主控室和兼容的 OpenXR 应用均可使用。"
        count=$(q3_iobt_count)
        if [ "$count" = 0 ]; then
            echo "暂未发布其他应用清单。当前仅主控室可用，请检查应用兼容性和挂载状态。"
        else
            echo "已为 $count 个应用 UID 发布清单。实际效果取决于运行时和权限。"
        fi
    fi
    echo "选择已保存。请重新打开游戏以应用变更，无需重启头显。"
    case "$previous_mode" in
        off|native)
            echo "之前已关闭透视手臂。若主控室仍未显示手臂，请重载主页，画面可能短暂变黑。"
            echo "su -mm -c 'sh /data/adb/modules/q3depth/q3.sh reload'" ;;
    esac
    echo "再次点击「操作」可切回原范围。"
}
case "${1:-status}" in
    status) q3_report ;;
    toggle) q3_toggle ;;
    rows) q3_set_rows "${2:-}" ;;
    off) q3_off ;;
    reload) q3_checked_reload ;;
    boot)
        [ ! -e "$BASE/disable" ] && [ ! -e "$BASE/remove" ] || exit 0
        [ "$(getprop "$MODE")" = boot_wait ] || exit 0
        case "$(cat "$STATE/mode" 2>/dev/null)" in off|native) exit 0 ;; esac
        q3_main_namespace || exit 1
        q3_enable ;;
    on|start|depth)
        q3_enable "$@" || exit 1
        if [ "$1" = start ]; then q3_checked_reload || exit "$?"
        else echo "首次启用或还原后，使用 reload 重新加载 VrShell。"; fi ;;
esac
