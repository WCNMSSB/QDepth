"""Embed the built Quest ZIP in a one-file, temporary 0.3.12 launcher."""
import base64
import hashlib
from io import BytesIO
from pathlib import Path, PurePosixPath
import stat
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
FILES = ('q3.sh', 'paths.sh', 'prefs.sh', 'runtime.sh', 'mount.sh', 'layer.json', 'installed_switch.sh',
         'system/lib64/libq3depth.so')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def make_launcher(data):
    with ZipFile(BytesIO(data)) as z:
        if z.testzip() or len(z.namelist()) != len(set(z.namelist())):
            raise ValueError("Bad ZIP or duplicate names")
        for item in z.infolist():
            path = PurePosixPath(item.filename)
            if path.is_absolute() or '..' in path.parts or stat.S_ISLNK(item.external_attr >> 16):
                raise ValueError(item.filename)
        if (b'versionCode=312' not in z.read('module.prop').splitlines() or
                b'Q3Depth 0.3.12' not in z.read(FILES[-1])):
            raise ValueError("Build Q3Depth 0.3.12 first")
        checks = '\n'.join(f'{digest(z.read(name))}  {name}' for name in FILES)
    template = (ROOT / 'tools/temporary.sh.in').read_text()
    text = template.replace('@ZIP_SHA256@', digest(data)).replace('@NEW_SHA256@', checks)
    return text.encode() + base64.encodebytes(data)


if __name__ == '__main__':
    package = ROOT / 'dist/Q3Depth-0.3.12-Quest3.zip'
    dest = ROOT / 'dist/Q3Depth-0312.sh'
    launcher = make_launcher(package.read_bytes())
    dest.write_bytes(launcher)
    print(digest(launcher), dest)
