#!/system/bin/sh
BASE=$(cd "$(dirname "$0")" && pwd -P) || exit 1
. "$BASE/paths.sh"
umask 077
check_device || exit 0
mkdir -p "$STATE" || exit 1
# Negotiate extensions early. Delay only our own work, never Home or its render thread.
[ ! -e "$BASE/disable" ] && [ ! -e "$BASE/remove" ] || exit 0
case "$(cat "$STATE/mode" 2>/dev/null)" in
    off|native) exit 0 ;;
esac
case "$(getprop "$MODE")" in
    depth|off) exit 0 ;;
esac
exec > "$STATE/boot.log" 2>&1 || exit 1
if ! { setprop "$MODE" boot_wait || resetprop -n "$MODE" boot_wait; }; then
    echo "开机启用失败，无法设置 boot_wait。"
    exit 1
fi
for i in $(seq 1 100); do
    [ ! -e "$BASE/disable" ] && [ ! -e "$BASE/remove" ] || exit 0
    [ "$(getprop "$MODE")" = boot_wait ] || exit 0
    if [ "$(getprop sys.boot_completed)" = 1 ]; then
        sleep 8
        [ ! -e "$BASE/disable" ] && [ ! -e "$BASE/remove" ] || exit 0
        [ "$(getprop "$MODE")" = boot_wait ] || exit 0
        [ "$(getprop sys.boot_completed)" = 1 ] || continue
        # A private namespace cannot retire an earlier boot's mount token or
        # publish manifests to other apps. Dispatch once, then check in q3.sh.
        ns=$(readlink /proc/1/ns/mnt)
        if [ -n "$ns" ] && [ "$ns" = "$(readlink /proc/self/ns/mnt)" ]; then
            sh "$BASE/q3.sh" boot
        else
            echo "通过 su -mm 在主挂载命名空间启用透视手臂。"
            su -mm -c "sh '$BASE/q3.sh' boot"
        fi
        rc=$?
        if [ "$rc" != 0 ]; then
            echo "开机启用失败，返回码 $rc。请检查上方日志，再用 su -mm -c 'sh $BASE/q3.sh start' 重试。"
        fi
        exit "$rc"
    fi
    sleep 2
done
echo "开机启用失败，系统未就绪。请手动运行 q3.sh start。"
exit 1
