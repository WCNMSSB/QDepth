"""No device operations. Simulate a read-only tmpfs with two bound system paths."""
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile
import hashlib
import os
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = (ROOT / 'module/installed_switch.sh').read_text()
MOCK = r'''
SYS_JSON=$T$SYS_JSON
SYS_LIB=$T$SYS_LIB
STATE=$T$STATE
XR_DIR=$T$XR_DIR
APP_LIB_DIR=$T$APP_LIB_DIR
LIVE_JSON=$T$LIVE_JSON
id() { echo 0; }
cmd() { echo 'package:com.oculus.vrshell uid:10042'; }
am() { [ "$1" = get-current-user ] && echo 0; }
oculuspreferences() { echo "[current_user : 0] retrieved successfully"; }
q3_main_namespace() { return 0; }
q3_runtime_links() { [ "$1" = "$XR_DIR" ]; }
pidof() { echo 123; }
getprop() {
    case "$1" in
        ro.product.device) echo eureka ;;
        ro.build.version.incremental) echo 52433670017700520 ;;
        debug.q3depth.mode) cat "$T/mode" ;;
    esac
}
chown() { case "$2" in "$T"/*) return 0 ;; *) exit 84 ;; esac; }
chcon() { [ ! -e "$T/chcon" ]; }
MI=$T/proc/self/mountinfo
# Keep the real q3_unmounted parser, with mount.sh redirected to this fixture.
mount_id() {
    [ -e "$1" ] || return 1
    awk -v path="$1" '$5=="/" || $5==path || index(path,$5"/")==1 {id=$1}
        END {if (id!="") print id; else exit 1}' "$MI"
}
stat() {
    case "$2" in
        %g) echo 10042 ;;
        '%u:%g:%a')
            if [ "$3" = "$APP_LIB_DIR" ]; then echo 0:0:755; return; fi
            if [ "$3" = "$XR_DIR/api_layers/implicit.d/q3iobt-10101.json" ]; then
                echo 0:10101:640
                return
            fi
            if [ -e "$T/baduid" ]; then echo 0:10423:640
            else case "$3" in *.so) echo 0:0:644 ;; */files) echo 0:0:700 ;; *) echo 0:10042:640 ;; esac; fi ;;
        %d|%d:%i)
            case "$(mount_id "$3")" in 1) dev=259 ;; *) dev=1 ;; esac
            if [ "$2" = %d ]; then echo "$dev"; else echo "$dev:$(command stat -c %i "$3")"; fi ;;
        *) command stat "$@" ;;
    esac
}
drop_mount() {
    awk -v path="$1" '$5!=path' "$MI" > "$MI.tmp" && mv "$MI.tmp" "$MI"
}
mount() {
    [ "$STAGE" = "$T/data/adb/q3depth-test-0312/switch.aabc1234/files" ] || exit 85
    if [ "$1" = -t ]; then
        [ "$2 $3 $5 $6" = "tmpfs -o tmpfs $STAGE" ] || exit 86
        echo "mount $4 $6" >> "$T/log"
        case "$4" in
            mode=0700,size=1m,nodev,nosuid)
                [ ! -e "$T/tmpfail" ] || return 1
                [ "$(mount_id "$STAGE")" = 1 ] && [ ! -e "$STAGE.under" ] || exit 87
                mv "$STAGE" "$STAGE.under" && mkdir -m 700 "$STAGE" || exit 87
                opts=rw ;;
            remount,ro,nodev,nosuid)
                [ ! -e "$T/rofail" ] || return 1
                [ "$(mount_id "$STAGE")" = 2 ] || exit 87
                [ -f "$STAGE/libq3depth.so" ] && [ -f "$STAGE/q3depth.json" ] || exit 87
                drop_mount "$STAGE" || exit 87
                opts=ro
                if [ -e "$T/rwstage" ]; then opts=rw; fi ;;
            *) exit 87 ;;
        esac
        printf '2 1 0:1 / %s %s,nodev,nosuid - tmpfs tmpfs %s,nodev,nosuid\n' "$STAGE" "$opts" "$opts" >> "$MI"
        return 0
    fi
    # A file remount would reproduce the failing 033 path. Only bind the
    # two verified files from a tmpfs which is already read-only.
    [ "$1 $2" = "-o bind" ] && [ "$3" = "$STAGE/${4##*/}" ] || exit 87
    case "$4" in "$SYS_LIB") target_id=3 ;; "$SYS_JSON") target_id=4 ;; *) exit 86 ;; esac
    [ "$(mount_id "$3")" = 2 ] && grep -q "^2 .* ro," "$MI" || exit 87
    echo "mount $2 $4" >> "$T/log"
    if [ -e "$T/half" ] && [ "$4" = "$SYS_JSON" ]; then return 1; fi
    [ ! -e "$4.old" ] && mv "$4" "$4.old" && ln "$3" "$4" || exit 87
    opts=ro
    if [ -e "$T/rwbind" ] && [ "$4" = "$SYS_JSON" ]; then opts=rw; fi
    printf '%s 1 0:1 /%s %s %s,nodev,nosuid - tmpfs tmpfs ro,nodev,nosuid\n' \
        "$target_id" "${4##*/}" "$4" "$opts" >> "$MI"
}
umount() {
    echo "umount $*" >> "$T/log"
    if [ "$1" = -l ]; then shift
    elif [ -e "$T/busy" ] && [ "$1" != "$STAGE" ]; then return 1; fi
    case "$1" in
        "$STAGE")
            [ "$(mount_id "$1")" = 2 ] && [ -d "$1.under" ] || exit 88
            [ ! -e "$SYS_JSON.old" ] && [ ! -e "$SYS_LIB.old" ] || exit 88
            [ ! -e "$T/stagebusy" ] || return 1
            rm -f "$1/q3depth.json" "$1/libq3depth.so" && rmdir "$1" && mv "$1.under" "$1" || exit 88 ;;
        "$SYS_JSON"|"$SYS_LIB")
            [ -e "$1.old" ] && mv "$1.old" "$1" || exit 88 ;;
        *) exit 88 ;;
    esac
    drop_mount "$1"
}
q3_run() {
    if [ "$1" = "$BASE" ]; then v=0312
    elif [ "$1" = "$ACTIVE" ]; then v=$LEGACY
    else exit 89; fi
    if [ "$v $2" = '0312 start' ] && [ -n "$SCOPE" ]; then
        echo "run $v $2 $SCOPE" >> "$T/log"
    else
        echo "run $v $2" >> "$T/log"
    fi
    case "$2" in
        off)
            [ ! -e "$T/nooff" ] || return 1
            echo off > "$T/mode"
            if [ -f "$STATE/live.token" ]; then
                if [ "$v" = 038 ] || [ "$v" = 039 ] || [ "$v" = 0310 ] || [ "$v" = 0311 ]; then
                    prior_app_matches || exit 98
                    bound=${APP_LIB_DIR%-0312-lib}-$v-lib
                else
                    q3_iobt_live_matches || exit 98
                    bound=$APP_LIB_DIR
                fi
                rm "$STATE/live.token" "$XR_DIR/.q3depth" "$XR_DIR/api_layers/implicit.d/q3iobt-10101.json"
                drop_mount "$XR_DIR"
                rm "$bound/.q3depth" "$bound/libq3depth.so"
                drop_mount "$bound"
            fi ;;
        start)
            echo depth > "$T/mode"
            if [ -e "$T/reject" ] && [ "$v" = 0312 ]; then return 1; fi
            inode=$(stat -c %i "$SYS_LIB")
            if [ -e "$T/badmap" ] && [ "$v" = 0312 ]; then inode=1; fi
            if [ "$(stat -c %d "$SYS_LIB")" = 1 ]; then device=00:01; else device=01:03; fi
            echo "ff-ff r-xp 000 $device $inode $SYS_LIB" > "$T/proc/123/maps"
            if [ -e "$T/early" ]; then return 3; fi ;;
        reload|status) : ;;
        *) exit 90 ;;
    esac
    return 0
}
'''


def test(shell, rev):
    tag = f'03{rev}'
    with TemporaryDirectory() as work:
        t = Path(work)
        old = t / 'data/adb/modules/q3depth'
        new = t / 'data/adb/q3depth-test-0312'
        rec = new / 'switch.aabc1234'
        stage = rec / 'files'
        stale = t / 'data/adb/q3depth-test-033a/installed_switch.sh'
        stale.parent.mkdir(parents=True)
        stale.write_text('cached version')
        mountinfo = t / 'proc/self/mountinfo'
        root_mount = '1 0 1:3 / / rw - ext4 /dev/root rw'
        manifest = t / 'system/etc/openxr/1/api_layers/implicit.d/q3depth.json'
        lib = t / 'system/lib64/libq3depth.so'
        log = t / 'log'
        for path, text in [(t / 'mode', 'depth'), (mountinfo, root_mount),
                           (t / 'proc/sys/kernel/random/boot_id', 'aabc1234'),
                           (t / 'proc/123/status', 'Uid: 10042'), (log, '')]:
            path.parent.mkdir(exist_ok=True, parents=True)
            path.write_text(text + '\n')
        (t / 'proc/123/root').symlink_to('/')
        script = SCRIPT.replace('/proc/', work + '/proc/').replace('/data/adb/', work + '/data/adb/')
        legacy = ROOT / f'dist/legacy/Q3Depth-0.3.{rev}-Quest3.zip'
        if legacy.is_file():
            with ZipFile(legacy) as package:
                package.extractall(old)
        else:
            # Standalone source build without historical binaries.
            shutil.copytree(ROOT / 'module', old)
            (old / 'system/lib64').mkdir(exist_ok=True, parents=True)
            (old / 'system/lib64/libq3depth.so').write_bytes(b'previous')
            prefix, checks = script.split(f"<<'END_{tag}'\n")
            checks, suffix = checks.split(f'\nEND_{tag}\n')
            names = [line.split()[1] for line in checks.splitlines()]
            checks = '\n'.join(f'{hashlib.sha256((old/name).read_bytes()).hexdigest()}  {name}' for name in names)
            script = prefix + f"<<'END_{tag}'\n" + checks + f'\nEND_{tag}\n' + suffix
        current = ROOT / 'dist/Q3Depth-0.3.12-Quest3.zip'
        if current.exists():
            with ZipFile(current) as package:
                package.extractall(new)
        else:
            shutil.copytree(ROOT / 'module', new)
            (new / 'system/lib64').mkdir(exist_ok=True, parents=True)
            (new / 'system/lib64/libq3depth.so').write_bytes(b'new')
        for dest, source in [(manifest, 'layer.json'), (lib, 'system/lib64/libq3depth.so')]:
            dest.parent.mkdir(exist_ok=True, parents=True)
            shutil.copy(old / source, dest)
            for base in (old, new):
                copy = Path(str(base) + str(dest))
                copy.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy(base / source, copy)
        Path(str(new) + str(manifest)).unlink()
        mock_mount = new / 'mount.sh'
        # The test redirects SYS_LIB but leaves the packaged manifest intact.
        mock_mount.write_text(mock_mount.read_text().replace('/proc/', work + '/proc/')
                              .replace('s|$SYS_LIB|', 's|/system/lib64/libq3depth.so|'))
        original = manifest.read_bytes(), lib.read_bytes()
        marker = 'case "$ACTION" in start|status|off|rollback)'
        assert script.count(marker) == 1
        (t / 'run').write_text(script.replace(marker, MOCK + '\n' + marker))

        def run(action, expected=0, error=None):
            log.write_text('')
            env = dict(os.environ, T=work, LEGACY=tag)
            if shell == '/system/bin/sh':
                env['PATH'] = '/system/bin:' + env['PATH']
            result = subprocess.run([shell, str(t/'run'), *action.split()], text=True, env=env,
                                    capture_output=True, timeout=20)
            assert result.returncode == expected, (action, result, log.read_text())
            if error is not None:
                assert error in result.stderr, result.stderr
            return result.stdout

        def restored(mode='depth'):
            assert original == (manifest.read_bytes(), lib.read_bytes())
            assert (t / 'mode').read_text().strip() == mode
            assert not rec.exists()
            assert mountinfo.read_text().splitlines() == [root_mount]
            assert stale.read_text() == 'cached version'
            assert not any(Path(str(f) + '.old').exists() for f in (manifest, lib))

        def app_mount(version='0312'):
            root = t/'odm/etc/openxr/1'
            token = t/'data/adb/q3depth/live.token'
            token.parent.mkdir(exist_ok=True, parents=True)
            extra = root/'api_layers/implicit.d/q3iobt-10101.json'
            extra.parent.mkdir(exist_ok=True, parents=True)
            token.write_text(f'{version}-id\napps\n')
            (root/'.q3depth').write_text('wrong')
            app_lib_dir = t/f'data/q3depth-{version}-lib'
            app_lib_dir.mkdir(exist_ok=True)
            (app_lib_dir/'.q3depth').write_bytes(token.read_bytes())
            app_lib = app_lib_dir/'libq3depth.so'
            shutil.copy(lib, app_lib)
            app_manifest = manifest.read_bytes().replace(b'/system/lib64/libq3depth.so', str(app_lib).encode())
            extra.write_bytes(app_manifest)
            with mountinfo.open('a') as f:
                f.write(f'10 1 0:9 /apps {app_lib_dir} ro,nodev,nosuid - tmpfs tmpfs ro\n')
                f.write(f'5 1 0:9 / {root} ro,nodev,nosuid - tmpfs tmpfs ro,nodev,nosuid\n')
            run('off', 1, '来源不明')
            assert not log.read_text()
            (root/'.q3depth').write_bytes(token.read_bytes())
            extra.write_bytes(b'wrong')
            run('start', 1, '来源不明')
            assert not log.read_text()
            extra.write_bytes(app_manifest)
            app_lib.write_bytes(b'other')
            run('start', 1, '来源不明')
            assert not log.read_text()
            shutil.copy(lib, app_lib)
            run('status')
            assert log.read_text().splitlines() == [f'run {version} status']
        assert f'0.3.{rev}' in run('status')
        assert log.read_text().splitlines() == [f'run {tag} status']
        if rev in (8, 9, 10, 11):
            # 038 onward can own both an ODM directory and an application
            # library bind. Do not stack 0312 on those old mounts.
            app_mount(tag)
            (t/'nooff').touch()
            run('start', 1, f'0.3.{rev} 应用挂载未能正常撤回')
            assert not rec.exists() and 'mount bind' not in log.read_text()
            (t/'nooff').unlink()
            run('start global')
            events = log.read_text().splitlines()
            assert events.index(f'run {tag} off') < events.index(f'mount bind {lib}')
            assert events[-1]=='run 0312 start global'
            app_mount()
            run('rollback')
            assert log.read_text().splitlines()[-1]==f'run {tag} start'
            restored()
        for action in ('soft', 'hard'):
            run(action, 2)
            assert not log.read_text()
        trusted = (old / 'q3.sh').read_bytes()
        (old / 'q3.sh').write_bytes(b'wrong release')
        run('start', 1)
        assert not log.read_text()
        (old / 'q3.sh').write_bytes(trusted)
        for fault in ['baduid', 'tmpfail', 'chcon', 'rofail', 'rwstage', 'half', 'rwbind', 'reject', 'badmap']:
            (t / fault).touch()
            run('start', 1)
            (t / fault).unlink()
            restored()
            if fault in ('tmpfail', 'chcon', 'rofail', 'rwstage'):
                assert 'mount bind' not in log.read_text()
        # If stopping the new layer fails, keep its targets intact until
        # the trial cleanup can safely unmount the app manifests.
        (t/'nooff').touch()
        (t/'reject').touch()
        run('start', 1, '请重试 off')
        assert stage.is_dir() and (stage / lib.name).samefile(lib)
        assert 'umount ' not in log.read_text()
        (t/'nooff').unlink()
        (t/'reject').unlink()
        run('rollback')
        restored()
        lib.write_bytes(b'unknown')
        (stale.parent / 'switch.abc000').mkdir()
        run('start', 1, '未改动挂载')
        assert not log.read_text()
        for trial in ('033', '033a', '034', '035', '036', '037', '038', '039', '0310', '0311'):
            earlier = t / f'data/adb/q3depth-test-{trial}/switch.aabc1234'
            earlier.mkdir(parents=True)
            run('start', 1, f'Q3Depth-{trial}.sh rollback')
            assert not log.read_text() and lib.read_bytes() == b'unknown'
            if trial in ('035', '036', '037', '038', '039', '0310', '0311'):
                run('rollback', 1, f'Q3Depth-{trial}.sh rollback')
                assert not log.read_text() and not rec.exists()
            earlier.rmdir()
        lib.write_bytes(original[1])
        (t / 'early').touch()
        assert '已确认 VrShell 映射 0.3.12' in run('start', 3)
        assert log.read_text().splitlines() == [
            f'mount mode=0700,size=1m,nodev,nosuid {stage}',
            f'mount remount,ro,nodev,nosuid {stage}',
            f'mount bind {lib}', f'mount bind {manifest}', 'run 0312 start']
        assert stage.is_dir() and mountinfo.read_text().count(' ro,nodev,nosuid - tmpfs') == 3
        assert (stage / lib.name).samefile(lib) and (stage / manifest.name).samefile(manifest)
        (t / 'early').unlink()
        assert '已确认 VrShell 映射 0.3.12' in run('status')
        assert '不重复挂载' in run('start')
        assert 'mount ' not in log.read_text()
        maps = t / 'proc/123/maps'
        good = maps.read_text()
        maps.write_text(good.replace('00:01', '01:03'))
        assert '已确认 VrShell 映射' not in run('status')
        assert log.read_text().splitlines() == ['run 0312 status']
        maps.write_text(good)
        (t / 'mode').write_text('off')
        run('hard', 2)
        assert not log.read_text()
        (t / 'mode').write_text('depth')
        # If a different filesystem or mount was placed at the same path,
        # cleanup must leave both system targets and the private mount alone.
        mounts = mountinfo.read_text()
        for field in [('2 1 0:1', '12 1 0:1'), ('- tmpfs tmpfs', '- ext4 loop')]:
            mountinfo.write_text(mounts.replace(*field, 1))
            run('off', 1)
            assert not log.read_text() and stage.is_dir()
        mountinfo.write_text(mounts)
        # Refuse even a partial unmount if either target has changed.
        lib.rename(t/'held')
        lib.write_bytes(b'foreign')
        run('off', 1)
        assert not log.read_text() and lib.read_bytes() == b'foreign'
        (t/'held').replace(lib)
        (t/'busy').touch()
        run('off')
        assert 'umount -l' in log.read_text()
        restored('off')
        (t/'busy').unlink()
        run('start')
        app_mount()
        run('rollback')
        assert log.read_text().splitlines() == [
            'run 0312 off', f'umount {manifest}', f'umount {lib}', f'umount {stage}', f'run {tag} start']
        restored()
        # If tmpfs alone remains busy, the next rollback must finish cleanup
        # without trying to detach either restored system path a second time.
        run('start')
        (t / 'stagebusy').touch()
        run('rollback', 1)
        assert original == (manifest.read_bytes(), lib.read_bytes())
        assert (rec / 'stage.id').is_file() and stage.is_dir()
        (t / 'stagebusy').unlink()
        run('rollback')
        assert log.read_text().splitlines() == ['run 0312 off', f'umount {stage}', f'run {tag} start']
        restored()
        # Installed 0312 is used directly. Never stack extra binds over it.
        for dest, source in [(manifest, 'layer.json'), (lib, 'system/lib64/libq3depth.so')]:
            shutil.copy(new/source, dest)
            shutil.copy(new/source, Path(str(old)+str(dest)))
        run('start')
        assert 'mount ' not in log.read_text()
        run('start shell')
        assert log.read_text().splitlines() == ['run 0312 start shell']
        run('start global')
        assert log.read_text().splitlines() == ['run 0312 start global']
        run('start bad', 2)
        run('off global', 2)
        run('rollback', 1)
        run('hard', 2)
        assert not log.read_text()
        app_mount()
        run('off')
        assert 'mount ' not in log.read_text()
        run('hard', 2)
        assert not log.read_text()
        print(shell, f'installed {tag} -> 0312 tmpfs, rollback, guards, installed 0312 passed')


for shell in sys.argv[1:] or ['sh']:
    for revision in (2, 3, 4, 5, 6, 7, 8, 9, 10, 11):
        test(shell, revision)
