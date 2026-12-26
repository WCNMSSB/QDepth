# Magisk app installer. Do not use recovery.
[ "$BOOTMODE" = true ] || abort "请在头显开机后用 Magisk 应用安装。"
. "$MODPATH/paths.sh"
check_device || abort "固件不匹配"
[ "$ARCH" = arm64 ] || abort "仅支持 arm64"
shell_uid 0 || abort "无法定位主用户 VrShell"
mkdir -p "${MODPATH}${SYS_JSON%/*}" || abort "无法创建图层目录"
cp "$MODPATH/layer.json" "$MODPATH$SYS_JSON" || abort "复制图层清单失败"
set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH$SYS_JSON" 0 "$VRUID" 0640 u:object_r:system_file:s0
set_perm "$MODPATH$SYS_LIB" 0 0 0644 u:object_r:system_lib_file:s0
for script in service.sh action.sh q3.sh uninstall.sh; do
    set_perm "$MODPATH/$script" 0 0 0755
done
ui_print "主用户 VrShell UID $VRUID。点击模块的「操作」按钮切换透视手臂范围。"
ui_print "主控室模式仅在 VrShell 显示，全局模式还覆盖兼容的 arm64 OpenXR 应用。"
ui_print "首次默认全局。切换后重新打开游戏生效，不会自动退出游戏或授予权限。"
ui_print "开机挂载生效后，系统启动完成再等 8 秒启用。保留原有关闭设置。"
ui_print "重启后查看状态"
ui_print "su -mm -c 'sh /data/adb/modules/q3depth/q3.sh status'"
ui_print "已匹配 $DEVICE / $BUILD，遮罩为 $FILTER。"
ui_print "在主控室伸手后，用 status 确认前景提交。"
