"""Exercise the packaged launcher with simulated device state and no real q3.sh calls."""
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile
import hashlib
import os
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
script = (ROOT / 'dist/Q3Depth-0312.sh').read_text()
package = ROOT / 'dist/Q3Depth-0.3.12-Quest3.zip'

before = r'''
id() { echo 0; }
getprop() {
    case "$1" in
        ro.product.device) echo eureka ;;
        debug.q3depth.mode) cat "$T/mode" ;;
        ro.build.version.incremental) [ -f "$T/build" ] || echo 52433670017700520 ;;
    esac
}
am() { [ "$1" = get-current-user ] && echo 0; }
readlink() { if [ "$1" = /proc/1/ns/mnt ] && [ -f "$T/ns" ]; then echo other; else echo master; fi; }
cmd() { echo 'package:com.oculus.vrshell uid:10042'; }
oculuspreferences() { read -r who < "$T/user" || :; echo "[current_user : $who] retrieved successfully"; }
sh() {
    case "$1" in
        "$NEW/q3.sh") ver=0312 ;;
        "$NEW/installed_switch.sh") ver=installed ;;
        "$T/adb/modules/q3depth/q3.sh") ver=module ;;
        "$T/adb/modules_update/q3depth/q3.sh") ver=update ;;
        "$T/adb/q3depth-test-0310/q3.sh") ver=test0310 ;;
        "$T/adb/q3depth-test-0311/q3.sh") ver=test0311 ;;
        "$T/adb/q3depth-test-039/q3.sh") ver=test039 ;;
        "$T/adb/q3depth-test-038/q3.sh") ver=test038 ;;
        "$T/adb/q3depth-test-037/q3.sh") ver=test037 ;;
        "$T/adb/q3depth-test-036/q3.sh") ver=test036 ;;
        "$T/adb/q3depth-test-035/q3.sh") ver=test035 ;;
        "$T/adb/q3depth-test-034/q3.sh") ver=test034 ;;
        "$T/adb/q3depth-test-033a/q3.sh") ver=test033a ;;
        "$T/adb/q3depth-test-033/q3.sh") ver=test033 ;;
        "$T/adb/q3depth-test-032/q3.sh") ver=test032 ;;
        "$T/adb/q3depth-test-031/q3.sh") ver=test031 ;;
        *) exit 97 ;;
    esac
    echo "$ver $2${3:+ $3}" >> "$T/log"
    if [ "$2" = off ] && [ -f "$T/nooff" ]; then return 1; fi
    if [ "$2" = start ] && [ -f "$T/unconfirmed" ]; then return 3; fi
    return 0
}
'''
after = r'''
STATE=$T/state
XR_DIR=$T/runtime
APP_LIB_DIR=$T/app_lib
LIVE_JSON=$XR_DIR/api_layers/implicit.d/q3depth.json
q3_app_matches() {
    [ "$APP_LIB_DIR" = "$T/data/q3depth-038-lib" ] ||
    [ "$APP_LIB_DIR" = "$T/data/q3depth-039-lib" ] || [ "$APP_LIB_DIR" = "$T/data/q3depth-0310-lib" ] ||
    [ "$APP_LIB_DIR" = "$T/data/q3depth-0311-lib" ]
}
q3_runtime_links() { return 0; }
q3_mount_state() {
    if [ -e "$XR_DIR/.q3depth" ]; then [ "$2" = mounted ]; else [ "$2" = absent ]; fi
}
pidof() { echo 123; }
stat() {
    case "$2" in
        %g) echo 10042 ;;
        %d) echo 1 ;;
        %u:%g:%a) echo 0:10101:640 ;;
        *) command stat "$@" ;;
    esac
}
'''


def test(shell):
    with TemporaryDirectory() as tmp:
        t = Path(tmp)
        adb = t / 'adb'
        old = adb / 'modules/q3depth'
        prev = adb / 'q3depth-test-032'
        trial033 = adb / 'q3depth-test-033a'
        trial034 = adb / 'q3depth-test-034'
        trial035 = adb / 'q3depth-test-035'
        trial036 = adb / 'q3depth-test-036'
        trial037 = adb / 'q3depth-test-037'
        trial038 = adb / 'q3depth-test-038'
        trial039 = adb / 'q3depth-test-039'
        trial0310 = adb / 'q3depth-test-0310'
        trial0311 = adb / 'q3depth-test-0311'
        new = adb / 'q3depth-test-0312'
        stale = adb / 'q3depth-test-033/installed_switch.sh'
        stale.parent.mkdir(parents=True)
        stale.write_text('earlier cached launcher')
        record = new / 'previous'
        bb = adb / 'magisk/busybox'
        bb.parent.mkdir(parents=True)
        bb.write_text(f'#!{sys.executable}\nimport sys,zipfile\n'
                      'assert sys.argv[1:3]==["unzip","-q"] and sys.argv[4]=="-d"\n'
                      'zipfile.ZipFile(sys.argv[3]).extractall(sys.argv[5])\n')
        bb.chmod(0o700)
        (t / 'state').mkdir()
        (t / 'state/live.token').write_text('token')
        (t / 'user').write_text('0')
        (t / 'mode').write_text('depth')
        runtime = t / 'runtime'
        live_lib = runtime / 'libq3depth.so'
        launcher = t / 'run'
        log = t / 'log'
        data = script.replace('/data/adb/', str(adb) + '/').replace(
            'manifest=/system/etc/openxr/1/api_layers/implicit.d/q3depth.json', 'manifest=$T/sys')
        data = data.replace('APP_LIB_DIR=/data/q3depth-', 'APP_LIB_DIR=$T/data/q3depth-')
        data = data.replace('umask 077', before + '\numask 077').replace(
            'if _q3p_user', after + '\nif _q3p_user')
        for rev, target in enumerate((old, prev, trial033, trial034, trial035, trial036, trial037, trial038, trial039, trial0310, trial0311), 1):
            legacy = ROOT / f'dist/legacy/Q3Depth-0.3.{rev}-Quest3.zip'
            if legacy.is_file():
                with ZipFile(legacy) as z:
                    z.extractall(target)
            else:
                # An extracted source build doesn't require earlier releases.
                with ZipFile(package) as z:
                    z.extractall(target)
                (target / 'system/lib64/libq3depth.so').write_bytes(f'legacy{rev}'.encode())
                manifest = target / 'layer.json'
                manifest.write_text(manifest.read_text().replace('312', str(300 + rev)))
                label = f'END_03{rev}'
                begin = f"<<'{label}'\n"
                end = f'\n{label}\n'
                prefix, hashes = data.split(begin)
                hashes, suffix = hashes.split(end)
                names = [line.split()[1] for line in hashes.splitlines()]
                hashes = '\n'.join(f'{hashlib.sha256((target / name).read_bytes()).hexdigest()}  {name}'
                                   for name in names)
                data = prefix + begin + hashes + end + suffix
        launcher.write_text(data)

        def activate(base=None):
            if runtime.exists():
                shutil.rmtree(runtime)
            runtime.mkdir()
            if base is None:
                return
            (runtime / '.q3depth').write_text('token')
            shutil.copy(base / 'system/lib64/libq3depth.so', live_lib)
            manifest = runtime / 'api_layers/implicit.d/q3depth.json'
            manifest.parent.mkdir(parents=True)
            manifest.write_text((base / 'layer.json').read_text().replace(
                '/system/lib64/libq3depth.so', str(live_lib)))

        def run(action, rc, *expected):
            log.write_text('')
            env = dict(os.environ, T=tmp)
            if shell == '/system/bin/sh':
                env['PATH'] = '/system/bin:' + env['PATH']
            proc = subprocess.run([shell, str(launcher), *action.split()], env=env, capture_output=True, text=True, timeout=20)
            assert proc.returncode == rc and log.read_text().splitlines() == list(expected), (
                action, proc.returncode, proc.stdout, proc.stderr, log.read_text())

            return proc.stdout

        activate(prev)
        assert '已固定使用 Soft' in run('soft', 0)
        run('hard', 2)
        assert not new.exists()
        for marker in ['ns', 'build']:
            (t / marker).touch()
            run('start', 1)
            (t / marker).unlink()
        header, payload = data.split('\n__Q3_PAYLOAD__\n')
        launcher.write_text(header + '\n__Q3_PAYLOAD__\n' + 'AAAA' + payload[4:])
        run('start', 1)
        assert not new.exists()
        launcher.write_text(data)
        if shell == '/system/bin/sh':
            bb.unlink()  # Exercise Android's built-in unzip as well.
        # Dispatch a system manifest to the verified packaged script, without
        # inspecting /odm, using legacy scripts, or swallowing exit status 3.
        (t / 'sys').touch()
        (t / 'unconfirmed').touch()
        run('start', 3, 'installed start')
        run('start shell', 3, 'installed start shell')
        run('start global', 3, 'installed start global')
        run('start bad', 2)
        run('status global', 2)
        assert stale.read_text() == 'earlier cached launcher'
        assert (adb / 'q3depth-test-033.lock').exists()
        (t / 'unconfirmed').unlink()
        for action in ('status', 'off', 'rollback'):
            run(action, 0, 'installed ' + action)
        switch = new / 'installed_switch.sh'
        original = switch.read_bytes()
        switch.write_bytes(b'changed')
        run('start', 1)
        switch.write_bytes(original)
        switch.rename(t / 'copy')
        switch.symlink_to(t / 'copy')
        run('start', 1)
        switch.unlink()
        (t / 'copy').rename(switch)
        (t / 'sys').unlink()
        (t / 'user').write_text('1')
        run('start', 1)
        (t / 'user').write_text('0')
        run('soft', 0)
        run('hard', 2)
        (t / 'nooff').touch()
        run('start', 1, 'test032 off')
        (t / 'nooff').unlink()
        (t / 'unconfirmed').touch()
        run('start', 3, 'test032 off', '0312 start')
        (t / 'unconfirmed').unlink()
        with ZipFile(package) as z:
            assert all((new / name).read_bytes() == z.read(name) for name in z.namelist())
        run('off', 1)
        activate(new)
        run('start', 0, '0312 start')
        run('start shell', 0, '0312 start shell')
        run('start global', 0, '0312 start global')
        run('status', 0, '0312 status')
        assert '已固定使用 Soft' in run('soft', 0)
        run('hard', 2)
        run('off', 0, '0312 off', '0312 reload')
        run('rollback', 0, '0312 off', 'test032 start')
        assert record.read_text().strip() == 'test032'
        record.write_text('/some/path\n')
        run('rollback', 1)
        record.write_text('test032\n')
        prev_script = prev / 'q3.sh'
        contents = prev_script.read_bytes()
        prev_script.write_text('changed')
        run('rollback', 1)
        prev_script.write_bytes(contents)
        # Each older launcher keeps its own rollback target.
        prior = {trial038 / 'previous': 'test036\n', trial039 / 'previous': 'test038\n',
                 trial0310 / 'previous': 'test039\n', trial0311 / 'previous': 'test0310\n'}
        for path, contents in prior.items():
            path.write_text(contents)
        # 033 and its 033a launcher have identical checked module files.
        for key, trial in [('test033a', trial033), ('test033', trial033),
                           ('test034', trial034), ('test035', trial035), ('test036', trial036),
                           ('test037', trial037), ('test038', trial038), ('test039', trial039),
                           ('test0310', trial0310), ('test0311', trial0311)]:
            if key == 'test033':
                shutil.rmtree(stale.parent)
                trial = trial.rename(stale.parent)
            activate(trial)
            if key in ('test038', 'test039', 'test0310', 'test0311'):
                extra = runtime/'api_layers/implicit.d/q3iobt-10101.json'
                extra.write_text((trial/'layer.json').read_text().replace(
                    '/system/lib64/libq3depth.so', str(t/f'data/q3depth-{key[4:]}-lib/libq3depth.so')))
            run('status', 0, key + ' status')
            run('hard', 2)
            run('start', 0, key + ' off', '0312 start')
            assert record.read_text().strip() == key
            activate(new)
            if key in ('test035', 'test036', 'test037', 'test038', 'test039', 'test0310', 'test0311'):
                run('start', 0, '0312 start')
                assert record.read_text().strip() == key
            run('rollback', 0, '0312 off', key + ' start')
        assert all(path.read_text() == contents for path, contents in prior.items())
        activate(trial0311)
        run('rollback', 1)
        # A 031 or 032 release in Magisk's module directory can be the
        # source as well. Reject mismatching versions even at the same path.
        activate(old)
        run('status', 0, 'module status')
        run('start', 0, 'module off', '0312 start')
        assert record.read_text().strip() == 'module031'
        activate(new)
        run('rollback', 0, '0312 off', 'module start')
        old.rename(adb / 'q3depth-test-031')
        prev.rename(old)
        run('rollback', 1)
        activate(old)
        run('start', 0, 'module off', '0312 start')
        assert record.read_text().strip() == 'module032'
        activate(new)
        run('rollback', 0, '0312 off', 'module start')
        activate()
        run('rollback', 0, 'module start')
        pending = adb / 'modules_update/q3depth'
        pending.parent.mkdir()
        old.rename(pending)
        activate(pending)
        run('start', 0, 'update off', '0312 start')
        assert record.read_text().strip() == 'update032'
        activate(new)
        run('rollback', 0, '0312 off', 'update start')
        # An older ODM layer may also have been started from the active or
        # pending module directory. Recheck the saved version on rollback.
        pending.rename(prev)
        for tag, trial in [('034', trial034), ('035', trial035), ('036', trial036),
                           ('037', trial037), ('038', trial038), ('039', trial039),
                           ('0310', trial0310), ('0311', trial0311)]:
            path = trial
            for target, kind in [(old, 'module'), (pending, 'update')]:
                path = path.rename(target)
                run('rollback', 1)
                activate(target)
                run('start', 0, kind + ' off', '0312 start')
                assert record.read_text().strip() == kind + tag
                activate(new)
                run('rollback', 0, '0312 off', kind + ' start')
            path.rename(trial)
        (runtime / '.q3depth').write_text('changed')
        run('off', 1)
        (runtime / '.q3depth').write_text('token')
        live_lib.write_bytes(b'foreign')
        run('start', 1)
        run('off', 1)
        activate()
        record.unlink()
        run('start', 0, '0312 start')
        activate(new)
        run('rollback', 1)
        (new / 'q3.sh').write_text('changed')
        run('start', 1)
        assert (new / 'q3.sh').read_text() == 'changed'
        print(shell, '031/032/033/033a/034/035/036/037/038/039/0310/0311 -> 0312 extraction, installed dispatch, fixed Soft, guards, exit 3 and rollback passed')


for shell in sys.argv[1:] or ['sh']:
    test(shell)
