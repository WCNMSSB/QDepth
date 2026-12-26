#!/system/bin/sh
# 由入口脚本在互斥锁内调用。只处理当前头显用户，快照不作为脚本执行。
_q3p_user() {
    _reply=$(oculuspreferences --get current_user 2>&1) || return 1
    _id=${_reply#"[current_user : "}
    _id=${_id%"] retrieved successfully"}
    case "$_id" in ''|*[!0-9]*) return 1 ;; esac
    [ "$_reply" = "[current_user : $_id] retrieved successfully" ]
}

_q3p_same_user() {
    if ! _q3p_user || [ "$_id" != "$_user" ]; then
        echo "当前用户已改变或无法确认。请切回用户 $_user 后重试。"
        return 1
    fi
}

_q3p_init() {
    umask 077
    set -f
    _keys='debug_mr_occlusions_override mr_hands_occlusion_detection debug_disable_hand_mesh'
    if [ -z "${STATE:-}" ] || [ ! -d "$STATE" ]; then
        echo "偏好备份目录不可用。"
        return 1
    fi
    if ! _q3p_user; then
        echo "无法确认头显当前用户，请检查 Root 权限和 oculuspreferences 服务。"
        return 1
    fi
    _user=$_id
    _file=$STATE/prefs.$_user
    echo "头显用户 $_user"
}

_q3p_target() {
    case "$1" in
        debug_mr_occlusions_override) _target=1 ;;
        mr_hands_occlusion_detection) _target=true ;;
        debug_disable_hand_mesh) _target=false ;;
        *) return 1 ;;
    esac
}

_q3p_read() {
    _reply=$(oculuspreferences --getc "$1" 2>&1) || _reply=''
    _value=${_reply#"[$1 : "}
    _value=${_value%"] retrieved (user $_user) successfully"}
    if [ "$_reply" = "[$1 : $_value] retrieved (user $_user) successfully" ]; then
        case "$_value" in
            [012]) [ "$1" = debug_mr_occlusions_override ] && return 0 ;;
            true|false) [ "$1" != debug_mr_occlusions_override ] && return 0 ;;
        esac
    fi
    echo "无法确认 $1 的值或用户编号，预期用户 $_user。"
    return 1
}

_q3p_write() {
    _q3p_same_user || return 1
    _reply=$(oculuspreferences --setc "$1" "$2" 2>&1) || _reply=''
    if [ "$_reply" != "Set [$1 : $2] stored (user $_user) successfully" ]; then
        echo "写入 $1 失败或当前用户不符。"
        return 1
    fi
    _q3p_read "$1" || return 1
    if [ "$_value" != "$2" ]; then
        echo "$1 回读不一致，期望 $2，实际 $_value。"
        return 1
    fi
    echo "$1 = $2（已回读）"
}

# 内部条目均为校验过的 key=value，磁盘上每行仅存 key 和原值。
_q3p_load() {
    _saved=''
    [ -e "$_file" ] || return 0
    [ -f "$_file" ] && [ ! -L "$_file" ] || return 1
    while IFS=' ' read -r _name _orig _extra || [ -n "$_name$_orig$_extra" ]; do
        [ -z "$_extra" ] || return 1
        case "$_name=$_orig" in
            debug_mr_occlusions_override=[02]|mr_hands_occlusion_detection=false|debug_disable_hand_mesh=true) ;;
            *) return 1 ;;
        esac
        case " $_saved" in *" $_name="*) return 1 ;; esac
        _saved="$_saved$_name=$_orig "
    done < "$_file" || return 1
    [ -n "$_saved" ]
}

_q3p_save() {
    if [ -z "$1" ]; then
        rm -f "$_file" && return 0
    else
        if (for _item in $1; do
                printf '%s %s\n' "${_item%=*}" "${_item#*=}" || return 1
            done) > "$_file.new" && mv -f "$_file.new" "$_file"; then
            return 0
        fi
    fi
    echo "无法更新备份 $_file，已停止。"
    return 1
}

# 只回退仍为本模块目标值的条目。单项失败时保留该项，继续回退可确认的其他条目。
_q3p_undo() {
    _pending=''
    for _entry in $1; do
        _key=${_entry%=*}
        _orig=${_entry#*=}
        _q3p_same_user || { _pending=$1; return 1; }
        _q3p_target "$_key" || return 1
        if ! _q3p_read "$_key"; then
            _pending="$_pending$_entry "
        elif [ "$_value" = "$_target" ]; then
            _q3p_write "$_key" "$_orig" || _pending="$_pending$_entry "
        else
            echo "$_key 已改变，保留当前值 $_value。"
        fi
    done
    _q3p_same_user || { _pending=$1; return 1; }
    [ -z "$_pending" ]
}

prefs_apply() (
    _q3p_init || return 1
    _q3p_load || { echo "偏好备份无效，停止写入。"; return 1; }
    _plan=''
    _next=''
    for _key in $_keys; do
        _q3p_target "$_key" || return 1
        _q3p_read "$_key" || return 1
        if [ "$_value" != "$_target" ]; then
            _plan="$_plan$_key=$_value "
            _next="$_next$_key=$_value "
        else
            for _entry in $_saved; do
                [ "${_entry%=*}" != "$_key" ] || _next="$_next$_entry "
            done
        fi
    done
    _q3p_same_user || return 1
    if [ -z "$_plan" ]; then
        echo "三项偏好已符合目标。"
        return 0
    fi
    _q3p_save "$_next" || return 1
    _done=''
    _ok=1
    for _entry in $_plan; do
        _key=${_entry%=*}
        _q3p_target "$_key" || return 1
        if ! _q3p_read "$_key" || [ "$_value" != "${_entry#*=}" ]; then
            echo "$_key 写入前发生变化，已停止。"
            _ok=0
            break
        fi
        _done="$_entry $_done"
        if ! _q3p_write "$_key" "$_target"; then
            _ok=0
            break
        fi
    done
    if [ "$_ok" = 1 ] && _q3p_same_user; then
        return 0
    fi
    echo "应用失败，正在回退本次更改。"
    if ! _q3p_undo "$_done" || ! _q3p_save "$_saved"; then
        echo "回退不完整，保留 $_file，请切回用户 $_user 后重试还原。"
    fi
    return 1
)

prefs_restore() (
    _q3p_init || return 1
    _q3p_load || { echo "偏好备份无效，停止还原。"; return 1; }
    if [ -z "$_saved" ]; then
        echo "当前用户没有偏好备份。"
        return 0
    fi
    if ! _q3p_undo "$_saved"; then
        _q3p_save "$_pending" || return 1
        echo "还原不完整，保留 $_file。"
        return 1
    fi
    _q3p_save '' || return 1
    echo "已完成当前用户的偏好还原。"
)

prefs_status() (
    _q3p_init || return 1
    _status=0
    for _key in $_keys mr_occlusion_enabled; do
        if _q3p_read "$_key"; then
            echo "$_key = $_value"
        else
            _status=1
        fi
    done
    if [ -f "$_file" ]; then
        echo "备份 $_file"
    else
        echo "当前用户没有偏好备份。"
    fi
    _q3p_same_user && [ "$_status" = 0 ]
)
