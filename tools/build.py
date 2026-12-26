"""Build the arm64 layer with an Android NDK clang or Zig cc and local Android ABI libraries."""
import argparse, os, re, subprocess, tempfile, zipfile, hashlib, json, struct, sys
from pathlib import Path

from firmware import DEVICES

ROOT = Path(__file__).resolve().parents[1]
os.chdir(ROOT)
parser = argparse.ArgumentParser()
parser.add_argument("--cc", default=os.environ.get("CC", "aarch64-linux-android34-clang"))
parser.add_argument("--zig", help="Path to Zig 0.14.1 (alternative to NDK clang)")
parser.add_argument("--libs", type=Path, help="Directory with Android arm64 libc.so, liblog.so, libm.so, libvulkan.so, libEGL.so and libGLESv3.so for Zig")
parser.add_argument("--model", choices=DEVICES, help="Target headset. Supply --incremental with this option.")
parser.add_argument("--incremental", help="OTA build number validated by tools/firmware.py")
parser.add_argument("--meta-sdk", type=Path, help="Regenerate all shaders from a local Meta XR Core SDK 210.0.0 package")
parser.add_argument("--source-only", action="store_true", help="Pack the public source tree without an SDK or compiler")
args = parser.parse_args()
if (args.model is None) != (args.incremental is None):
    parser.error("Specify both --model and --incremental, or neither for the original Quest 3 build.")
if args.incremental is not None and not re.fullmatch(r"[0-9]{1,32}", args.incremental):
    parser.error("Invalid OTA build number")
device = DEVICES[args.model or "Q3"]
model = "Quest 3S" if args.model == "Q3s" else "Quest 3"
incremental = args.incremental or "52433670017700520"
filter_name = "meta-soft" if args.meta_sdk else "q3-soft"

def package(dest,entries):
    with zipfile.ZipFile(dest,"w",zipfile.ZIP_DEFLATED,compresslevel=9) as z:
        for name,content in sorted(entries.items()):
            fi=zipfile.ZipInfo(name,date_time=(2026,12,26,0,0,0))
            fi.external_attr=(0o100755 if name.endswith((".sh","update-binary")) else 0o100644)<<16
            z.writestr(fi,content,compress_type=zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(dest) as z:
        assert z.testzip() is None
    print(hashlib.sha256(dest.read_bytes()).hexdigest(),dest)

dist=Path("dist")
dist.mkdir(exist_ok=True)
out = Path("module/system/lib64/libq3depth.so")
manifest=json.loads(Path("module/layer.json").read_text())["api_layer"]
assert manifest["library_path"]=="/"+out.relative_to("module").as_posix()
prop=dict(line.split("=",1) for line in Path("module/module.prop").read_text().splitlines()
          if "=" in line and not line.startswith("#"))
assert manifest["implementation_version"]==prop["versionCode"]
version=prop["version"].split("-")[0]

GENERATED = {Path("native/shaders") / name for name in (
    "depth_spv.h", "soft_preprocess.h", "soft_visibility.h", "soft_gl.h"
)}
# Do not collect arbitrary local files, SDK headers, APKs or device captures.
# Keep the release package limited to the original Magisk module layout.
module_paths = [
    Path("module") / name for name in (
        "LICENSE-Vulkan.txt", "NOTICE.txt",
        "META-INF/com/google/android/update-binary", "META-INF/com/google/android/updater-script",
        "action.sh", "customize.sh", "installed_switch.sh", "layer.json", "module.prop",
        "mount.sh", "paths.sh", "prefs.sh", "q3.sh", "runtime.sh", "service.sh", "uninstall.sh"
    )
]
def package_sources():
    paths = set(module_paths)
    paths.update(map(Path, ["module/LICENSE-Meta.md", "module/NOTICE-Meta.txt", ".github/workflows/build.yml"]))
    paths.update(map(Path, ["README.md", "LICENSE", "THIRD_PARTY.md", ".gitignore", ".gitattributes"]))
    for pattern in (
        "native/*.c", "native/*.h", "native/*.inc", "native/shaders/*.comp",
        "native/shaders/*.hlsl", "tests/*.inc", "tests/*.c", "tests/*.py", "tests/*.sh",
        "tools/*.py", "tools/*.sh", "tools/*.sh.in", "docs/*.md", "third_party/*/*.h",
        "third_party/*/LICENSE.txt", "third_party/*/README.md"
    ):
        paths.update(Path(".").glob(pattern))
    paths -= GENERATED
    for path in paths:
        if not path.is_file() or path.is_symlink() or not path.resolve().is_relative_to(ROOT):
            raise SystemExit(f"Missing or unsafe source file: {path}")
    package(dist/f"Q3Depth-{version}-source.zip", {p.as_posix(): p.read_bytes() for p in paths})

if args.source_only:
    package_sources()
    sys.exit(0)
# Regenerate both backends every time. Never reuse headers from an SDK build.
sdk_args = [args.meta_sdk] if args.meta_sdk else []
subprocess.run([sys.executable, "tools/compile_soft.py", *sdk_args], check=True)
subprocess.run([sys.executable, "tools/compile_gl.py"], check=True)
if not all(header.is_file() for header in GENERATED):
    parser.error("Shader generation incomplete")
out.parent.mkdir(exist_ok=True,parents=True)
src = ["native/layer.c","native/depth_mask.c","native/depth_vk.c","native/depth_gl.c","native/scene_vk.c","native/soft_math.c"]
base = ["-std=c11","-fPIC","-ffreestanding","-O2","-Wall","-Wextra","-Werror",
        "-mno-outline-atomics","-fvisibility=hidden","-Ithird_party",
        f'-DQ3_TARGET_DEVICE="{device}"', f'-DQ3_TARGET_BUILD="{incremental}"']
if args.meta_sdk:
    base.append("-DQ3_META_FILTER=1")
link = ["-shared","-soname","libq3depth.so","-z","defs","-z","relro","-z","now",
        "-z","max-page-size=16384","--as-needed","--strip-all"]
def run(argv):
    subprocess.run(argv,check=True)
with tempfile.TemporaryDirectory() as tmp:
    lib=Path(tmp,"libq3depth.so")
    if args.zig:
        if not args.libs: parser.error("--zig requires --libs")
        objs=[]
        for f in src:
            obj = Path(tmp,Path(f).stem+".o")
            run([args.zig,"cc","-target","aarch64-linux-android","-mcpu=generic+lse","-fno-sanitize=all",*base,"-c",f,"-o",obj])
            objs.append(obj)
        run([args.zig,"ld.lld",*link,*objs,*[args.libs/p for p in ("libvulkan.so","libGLESv3.so","libEGL.so","liblog.so","libm.so","libc.so")],"-o",lib])
    else:
        run([args.cc,*base,"-shared","-Wl,"+",".join(link[1:]),*src,"-lvulkan","-lGLESv3","-lEGL","-llog","-lm","-o",lib])
    data = lib.read_bytes()
    assert data[:6]==b"\x7fELF\x02\x01" and struct.unpack_from("<HH",data,16)==(3,183)
    assert b"xrNegotiateLoaderApiLayerInterface\0" in data
    assert all(tag in data for tag in (b"libGLESv3.so", b"libEGL.so", b"glDispatchCompute", b"XR_KHR_opengl_es_enable"))
    assert b"libvulkan.so\0" in data and b"Depth API sampled" in data and b"vkCmdDispatch\0" in data
    assert f"filter={filter_name} scene=%s".encode() in data and b"vkCmdCopyBufferToImage" in data
    assert device.encode() + b"\0" in data and incremental.encode() + b"\0" in data
    assert b"xrRequestBodyTrackingFidelityMETA" in data and b"XR_META_body_tracking_fidelity" in data
    assert b"IOBT state=" in data and b"body=%u fidelity=%s" in data
    assert b"controller=%u route=soft" in data and b"xrSuggestInteractionProfileBindings" in data
    assert all(tag in data for tag in (b"handHint=%u", b"XR_EXT_hand_tracking_data_source",
                                       b"Touch actions=", b"xrCreateActionSpace"))
    assert all(tag in data for tag in (b"edge=soft", b"stereoRepair=", b"Camera state=", b"xrGeometryInstanceSetTransformFB"))
    assert all(tag not in data for tag in (b"debug.q3depth.edge", b"edge=hard", b"contour", b"direct-mr", b"direct-limit", b"direct-retry"))
    assert b"Q3Depth 0.3.12" in data and b"debug.q3depth.iobt" in data
    out.write_bytes(data)


# Render only the archive. Keep the checkout usable for builds of either headset.
module = {p.relative_to("module").as_posix(): p.read_bytes() for p in module_paths + [out]}
module["LICENSE"] = Path("LICENSE").read_bytes()
if args.meta_sdk:
    module["LICENSE-Meta.md"] = Path("module/LICENSE-Meta.md").read_bytes()
    module["NOTICE.txt"] += b"\n" + Path("module/NOTICE-Meta.txt").read_bytes()
paths = module["paths.sh"].decode()
for key, value in {"DEVICE": device, "BUILD": incremental, "FILTER": filter_name}.items():
    paths, count = re.subn(rf"^{key}=.*$", f"{key}={value}", paths, flags=re.MULTILINE)
    if count != 1:
        raise SystemExit(f"Expected one {key} setting in paths.sh")
module["paths.sh"] = paths.encode()
module["module.prop"] = (module["module.prop"].decode().replace("@MODEL@", model)
                         .replace("@DEVICE@", device).replace("@BUILD@", incremental).encode())

# The legacy no-argument build is also read by tools/temporary.py.
filename = (f"QDepth-{version}-{args.model}-{incremental}.zip" if args.model
            else f"Q3Depth-{version}-Quest3.zip")
package(dist / filename, module)
package_sources()
