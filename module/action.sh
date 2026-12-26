#!/system/bin/sh
# Magisk may launch the action in a private mount namespace. Run toggle
# exactly once in init's namespace, and never run a pending module.
BASE=/data/adb/modules/q3depth
if [ ! -f "$BASE/q3.sh" ] || [ -e "$BASE/disable" ] || [ -e "$BASE/remove" ]; then
    echo "Q3Depth 未安装、已停用或待卸载，无法切换。"
    exit 1
fi
ns=$(readlink /proc/1/ns/mnt 2>/dev/null)
if [ "$(id -u)" = 0 ] && [ -n "$ns" ] && [ "$ns" = "$(readlink /proc/self/ns/mnt 2>/dev/null)" ]; then
    sh "$BASE/q3.sh" toggle
else
    echo "正在主挂载命名空间切换透视手臂。"
    su -mm -c "sh $BASE/q3.sh toggle"
fi
rc=$?
if [ "$rc" != 0 ]; then echo "未完成切换。请检查上方提示及模块状态。"; fi
exit "$rc"
