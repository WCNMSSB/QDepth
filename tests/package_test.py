"""Check a public build and simulate its Magisk installer without a headset."""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from firmware import DEVICES


INSTALL = r"""
set -eu
MODPATH=$1
BOOTMODE=true
ARCH=arm64
fake_device=$2
fake_build=$3
getprop() {
    case "$1" in
        ro.product.device) echo "$fake_device" ;;
        ro.build.version.incremental) echo "$fake_build" ;;
        *) exit 91 ;;
    esac
}
cmd() { echo 'package:com.oculus.vrshell uid:10127'; }
abort() { echo "$1"; exit 42; }
set_perm_recursive() { :; }
set_perm() { test -f "$1"; }
ui_print() { :; }
. "$MODPATH/customize.sh"
cmp "$MODPATH/layer.json" "$MODPATH$SYS_JSON"
"""


def check_module(path, model, build):
    device = DEVICES[model]
    other = next(code for code in DEVICES.values() if code != device)
    with ZipFile(path) as module, TemporaryDirectory() as work:
        names = module.namelist()
        assert module.testzip() is None and len(names) == len(set(names))
        assert module.read("LICENSE") == (ROOT / "LICENSE").read_bytes()
        assert "LICENSE-Meta.md" not in names and b"Meta XR Core SDK" not in module.read("NOTICE.txt")
        assert module.read("META-INF/com/google/android/updater-script").strip() == b"#MAGISK"
        for name in ("META-INF/com/google/android/update-binary", "service.sh", "action.sh", "q3.sh"):
            assert module.getinfo(name).external_attr >> 16 & 0o111
        props = module.read("module.prop").decode()
        assert "id=q3depth\n" in props and f"{device} {build}。" in props and "@" not in props
        assert "name=Quest 透视手臂 · QDepth" in props.splitlines()
        assert "author=周-zhou" in props.splitlines()
        layer = json.loads(module.read("layer.json"))["api_layer"]
        assert layer["library_path"] == "/system/lib64/libq3depth.so"
        lib = module.read(layer["library_path"][1:])
        assert lib[:6] == b"\x7fELF\x02\x01" and struct.unpack_from("<HH", lib, 16) == (3, 183)
        assert b"xrNegotiateLoaderApiLayerInterface\0" in lib
        assert b"filter=q3-soft " in lib and b"FILTER=q3-soft" in module.read("paths.sh")
        for value in (device, build):
            assert value.encode() + b"\0" in lib
        assert other.encode() + b"\0" not in lib
        module.extractall(work)
        for target, version, expected in ((other, build, 42), (device, "wrong", 42), (device, build, 0)):
            result = subprocess.run(["sh", "-c", INSTALL, "mock", work, target, version],
                                    text=True, capture_output=True)
            assert result.returncode == expected, (target, version, result.stdout, result.stderr)
            if expected:
                assert "固件不匹配" in result.stdout and not (Path(work) / "system/etc").exists()
    print(f"{path.name} passed installer, target and arm64 checks")


def check_source(path):
    with ZipFile(path) as source:
        assert source.testzip() is None
        files = set(source.namelist())
        assert {"LICENSE", ".github/workflows/build.yml", "tools/setup_shaders.sh", "tools/firmware.py",
                "tools/build.py", "native/shaders/soft_visibility.hlsl", "tests/soft_reference.inc"} <= files
        for name in files:
            assert not name.endswith((".so", ".zip", ".apk", ".mp4", ".img", ".spv", ".tgz"))
            assert not (name.startswith("native/shaders/") and name.endswith(".h"))
            assert source.read(name) == (ROOT / name).read_bytes()
    print(f"{path.name} passed source checks")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", choices=DEVICES)
    parser.add_argument("build")
    args = parser.parse_args()
    module, = (ROOT / "dist").glob(f"QDepth-*-{args.model}-{args.build}.zip")
    check_module(module, args.model, args.build)
    version = module.name.removeprefix("QDepth-").removesuffix(f"-{args.model}-{args.build}.zip")
    check_source(module.with_name(f"Q3Depth-{version}-source.zip"))
