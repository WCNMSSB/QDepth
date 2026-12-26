"""Build the Vulkan depth reader and soft mask stages with glslang and spirv-val.

The default filter uses the project's own HLSL. Passing a local
com.meta.xr.sdk.core 210.0.0 package opts into the separate SDK path.
"""
import argparse
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import tempfile


SHADERS = Path(__file__).resolve().parents[1] / "native" / "shaders"
SOURCES = {
    "preprocess": ("Resources/DepthPreprocessing.shader", "float4 CalculateMinMaxDepth",
                   "a38b350ddaa42173ed3679c1afb92081843a3777cda20d30333ecf9cc4cdc51c"),
    "visibility": ("EnvironmentOcclusion.cginc", "float CalculateEnvironmentDepthSoftOcclusion",
                   "61ea6c3bdf04bd372394944bbfd52070371f29ae8b786d69a626cf231d0101dd"),
}


def sdk_function(package, stage):
    filename, signature, expected = SOURCES[stage]
    path = package / "Shaders" / "EnvironmentDepth" / filename
    if not path.is_file():
        raise SystemExit(f"Missing {path}. Pass the extracted SDK 210.0.0 package directory.")
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != expected:
        raise SystemExit(f"{path} does not match Meta XR Core SDK 210.0.0")
    source = data.decode("utf-8")
    start = source.index(signature + "(")
    depth = 0
    for end in range(source.index("{", start), len(source)):
        depth += (source[end] == "{") - (source[end] == "}")
        if not depth:
            break
    function = source[start:end+1]
    return function + "\n"


def compile_stage(package, stage, work):
    flags = []
    if package:
        (work / f"meta_{stage}.hlsl").write_text(sdk_function(package, stage), encoding="utf-8")
    else:
        flags.append("-DQ3_OPEN_FILTER=1")
    header = work / f"soft_{stage}.h"
    subprocess.run([
        "glslangValidator", "-D", *flags, "-S", "comp", "-e", "main", "-V", "--target-env",
        "vulkan1.0", "-g0", "-I" + str(work), "--vn", f"q3_{stage}_spv",
        "-o", header, SHADERS / f"soft_{stage}.hlsl"
    ], check=True)
    # Validate the exact binary carried in the generated C array.
    words = [int(s, 16) for s in re.findall(r"0x[0-9a-fA-F]{8}", header.read_text())]
    binary = struct.pack(f"<{len(words)}I", *words)
    subprocess.run(["spirv-val", "--target-env", "vulkan1.0", "-"], input=binary, check=True)
    if not package:
        with header.open("a") as f:
            f.write("\n#define Q3_OPEN_FILTER 1\n")
    return header


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", nargs="?", type=Path, help="Path to com.meta.xr.sdk.core 210.0.0")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp:
        headers = [compile_stage(args.package, stage, Path(temp)) for stage in SOURCES]
        reader = Path(temp, "depth_spv.h")
        subprocess.run([
            "glslangValidator", "-V", "--target-env", "vulkan1.0", "--vn",
            "q3_depth_spv", "-o", reader, SHADERS / "depth.comp"
        ], check=True)
        headers.append(reader)
        for header in headers:
            (SHADERS / header.name).write_bytes(header.read_bytes())


if __name__ == "__main__":
    main()
