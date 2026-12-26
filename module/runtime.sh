#!/system/bin/sh
# 非持久属性只在同一次开机内还原。由外层提供 Root、私有 STATE 目录和互斥锁。
_q3r_boot() { cat /proc/sys/kernel/random/boot_id; }

_q3r_init() {
    umask 077
    set -f
    _all='debug.oculus.compositorOcclusion.enable=1 debug.oculus.ptHandOverlay=1 debug.oculus.ptOcclusion=1 debug.oc_shell.max_env_occlusion=1.0'
    if [ -z "${STATE:-}" ] || [ ! -d "$STATE" ]; then
        echo "属性备份目录不可用。"
        return 1
    fi
    _boot=$(_q3r_boot) || _boot=''
    case "$_boot" in
        *[!0-9a-fA-F-]*) _boot='' ;;
        ????????-????-????-????-????????????) ;;
        *) _boot='' ;;
    esac
    [ -n "$_boot" ] || { echo "无法确认本次开机 ID。"; return 1; }
    _dir=$STATE/runtime.$_boot
    if [ -L "$_dir" ] || { [ -e "$_dir" ] && [ ! -d "$_dir" ]; }; then
        echo "属性备份路径异常。"
        return 1
    fi
}

_q3r_valid() {
    case "$1" in
        ''|*[!a-zA-Z0-9_.+-]*) return 1 ;;
        *) [ "${#1}" -le 91 ] ;;
    esac
}

# getprop KEY 对空值和不存在的键都打印空行。仅在此时检查属性列表，避免误删原有键。
_q3r_read() {
    _value=$(getprop "$1") || { echo "读取 $1 失败。"; return 1; }
    if [ -z "$_value" ]; then
        _value=$(getprop | awk -v key="[$1]:" '
            /^\[.*\]: \[/ { count++ }
            $1 == key { found=1; empty=($0 == key " []") }
            END {
                if (!count || (found && !empty)) exit 1
                print found ? "@empty" : "@absent"
            }') || { echo "无法区分 $1 的空值和缺失状态。"; return 1; }
    elif ! _q3r_valid "$_value"; then
        echo "$1 的值格式异常，停止操作。"
        return 1
    fi
}

_q3r_write() {
    if [ "$2" = @absent ]; then
        if ! command -v resetprop >/dev/null 2>&1 || ! resetprop -n --delete "$1"; then
            echo "无法删除本次新增的 $1。可在 Magisk 环境中重试还原，或重启清除临时属性。"
            return 1
        fi
    else
        _arg=$2
        [ "$_arg" != @empty ] || _arg=''
        if ! setprop "$1" "$_arg" 2>/dev/null; then
            if ! command -v resetprop >/dev/null 2>&1 || ! resetprop -n "$1" "$_arg"; then
                echo "写入 $1 失败。"
                return 1
            fi
        fi
    fi
    _q3r_read "$1" || return 1
    if [ "$_value" != "$2" ]; then
        echo "$1 回读失败，期望 $2，实际 $_value。"
        return 1
    fi
    echo "$1 = $_value（已回读）"
}

_q3r_backup() {
    _file=$_dir/$1
    _orig=''
    if [ -L "$_file" ]; then return 1; fi
    [ -e "$_file" ] || return 0
    [ -f "$_file" ] || return 1
    _orig=$(cat "$_file") || return 1
    case "$_orig" in
        @absent|@empty) return 0 ;;
        *) _q3r_valid "$_orig" ;;
    esac
}

_q3r_undo() {
    _err=0
    for _entry in $1; do
        _key=${_entry%=*}
        _target=${_entry#*=}
        if ! _q3r_backup "$_key"; then
            echo "$_key 备份异常，保留文件。"
            _err=1
            continue
        fi
        [ -n "$_orig" ] || continue
        if ! _q3r_read "$_key"; then
            _err=1
            continue
        elif [ "$_value" = "$_target" ]; then
            if ! _q3r_write "$_key" "$_orig"; then
                _err=1
                continue
            fi
        elif [ "$_value" != "$_orig" ]; then
            echo "$_key 已改变，保留当前值 $_value。"
        fi
        rm -f "$_file" || _err=1
    done
    rmdir "$_dir" 2>/dev/null || :
    if [ "$_err" != 0 ]; then
        echo "临时属性还原不完整，备份保留在 $_dir。"
        return 1
    fi
}

runtime_apply() (
    _q3r_init || return 1
    mkdir -p "$_dir" || { echo "无法创建临时属性备份目录。"; return 1; }
    _done=''
    _err=0
    for _entry in $_all; do
        _key=${_entry%=*}
        _target=${_entry#*=}
        if ! _q3r_backup "$_key" || ! _q3r_read "$_key"; then
            echo "无法核验 $_key 或其备份。"
            _err=1
            break
        fi
        if [ "$_value" = "$_target" ]; then
            echo "$_key = $_value（已符合目标）"
            continue
        fi
        if ! printf '%s\n' "$_value" > "$_dir/.new" || ! mv -f "$_dir/.new" "$_file"; then
            echo "保存 $_key 备份失败。"
            _err=1
            break
        fi
        _done="$_entry $_done"
        if ! _q3r_write "$_key" "$_target"; then
            _err=1
            break
        fi
    done
    if [ "$_err" != 0 ]; then
        echo "应用失败，正在还原本次修改的临时属性。"
        _q3r_undo "$_done" || :
        return 1
    fi
)

runtime_restore() (
    _q3r_init || return 1
    if [ ! -d "$_dir" ]; then
        echo "本次开机没有临时属性备份。"
        return 0
    fi
    _q3r_undo "$_all"
)

runtime_status() (
    _q3r_init || return 1
    _err=0
    for _entry in $_all; do
        _key=${_entry%=*}
        if _q3r_read "$_key"; then
            echo "$_key = $_value"
        else
            _err=1
        fi
    done
    if [ -d "$_dir" ]; then echo "本次开机备份目录 $_dir"; fi
    [ "$_err" = 0 ]
)
