"""Read the target build number from a full Quest A/B OTA without unpacking it.

FILE_HASH checks payload integrity. Use an independently obtained ZIP SHA-256
to pin the download. This tool does not verify the manufacturer's signature.
"""
import argparse
import base64
import hashlib
import http.client
import os
from pathlib import Path
import re
import tempfile
from urllib.error import HTTPError
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler, build_opener
from zipfile import BadZipFile, ZipFile
import zlib


DEVICES = {"Q3": "eureka", "Q3s": "panther"}
METADATA = "META-INF/com/android/metadata"
MAX_SIZE = 8 * 1024**3
CHUNK = 1024**2


def properties(ota, name):
    if ota.getinfo(name).file_size > 64 * 1024:
        raise ValueError(f"{name} is too large")
    fields = {}
    for line in ota.read(name).decode("ascii").splitlines():
        if not line:
            continue
        key, sep, value = line.partition("=")
        if not key or not sep or key in fields:
            raise ValueError(f"Malformed or duplicate property in {name}")
        fields[key] = value
    return fields


def read_target(ota, model):
    if len(ota.namelist()) != len(set(ota.namelist())):
        raise ValueError("Duplicate OTA ZIP entries")
    meta = properties(ota, METADATA)
    # Incremental A/B OTAs have a required source build.
    if meta["ota-type"] != "AB" or {"pre-build", "pre-build-incremental"} & meta.keys():
        raise ValueError("Expected a full A/B OTA, not an incremental update")
    device = DEVICES[model]
    if meta["pre-device"] != device:
        raise ValueError(f"OTA device does not match {model} ({device})")
    if not re.fullmatch(r"[0-9]{1,3}", meta["post-sdk-level"]) or int(meta["post-sdk-level"]) < 34:
        raise ValueError("The module requires Android API 34 or later")
    build = meta["post-build-incremental"]
    if not re.fullmatch(r"[0-9]{1,32}", build):
        raise ValueError("Expected a numeric post-build-incremental")
    if not re.fullmatch(rf"oculus/{device}/{device}:[^/]+/[^/]+/{build}:[^/]+/.+", meta["post-build"]):
        raise ValueError("OTA fingerprint disagrees with device or incremental")

    info = ota.getinfo("payload.bin")
    props = properties(ota, "payload_properties.txt")
    if info.file_size > MAX_SIZE or props["FILE_SIZE"] != str(info.file_size):
        raise ValueError("Unexpected OTA payload size")
    with ota.open(info) as payload:
        magic = payload.read(4)
        if magic != b"CrAU":
            raise ValueError("Invalid A/B OTA payload header")
        digest = hashlib.sha256(magic)
        for chunk in iter(lambda: payload.read(CHUNK), b""):
            digest.update(chunk)
    if props["FILE_HASH"] != base64.b64encode(digest.digest()).decode("ascii"):
        raise ValueError("OTA payload hash mismatch")
    return build


def expected_hash(value):
    if value and not re.fullmatch(r"[0-9a-fA-F]{64}", value):
        raise argparse.ArgumentTypeError("Expected 64 hex digits for the ZIP SHA-256")
    return value.lower()


def inspect_ota(path, model, sha256=""):
    path = Path(path)
    if not path.is_file() or path.stat().st_size > MAX_SIZE:
        raise ValueError("Expected an OTA ZIP file up to 8 GiB")
    if sha256:
        digest = hashlib.sha256()
        with path.open("rb") as source:
            for chunk in iter(lambda: source.read(CHUNK), b""):
                digest.update(chunk)
        if digest.hexdigest() != sha256.lower():
            raise ValueError("OTA ZIP SHA-256 mismatch")
    try:
        with ZipFile(path) as ota:
            return read_target(ota, model)
    except (KeyError, BadZipFile, UnicodeError, RuntimeError, zlib.error) as exc:
        raise ValueError("Invalid or incomplete Quest OTA ZIP") from exc


def require_https(url):
    parts = urlsplit(url)
    if parts.scheme != "https" or not parts.hostname or parts.username is not None:
        raise ValueError("Expected HTTPS")


class HTTPSRedirect(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        require_https(newurl)
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def download(url, path):
    # Never echo a URL, including in exceptions about redirects or expired links.
    try:
        require_https(url)
        opener = build_opener(HTTPSRedirect())
        with opener.open(url.replace(" ", "%20"), timeout=60) as response, path.open("wb") as out:
            size = int(response.headers.get("Content-Length", "0"))
            if response.status != 200 or not 0 <= size <= MAX_SIZE:
                raise ValueError
            for chunk in iter(lambda: response.read(CHUNK), b""):
                if out.tell() + len(chunk) > MAX_SIZE:
                    raise ValueError
                out.write(chunk)
            if size and out.tell() != size:
                raise ValueError
    except HTTPError as exc:
        raise ValueError(f"OTA download failed (HTTP {exc.code})") from None
    except (OSError, ValueError, http.client.HTTPException):
        raise ValueError("OTA download failed. Check the HTTPS direct link and 8 GiB limit.") from None


def main():
    parser = argparse.ArgumentParser(description="Validate a Quest OTA and print its incremental number.")
    parser.add_argument("--model", required=True, choices=DEVICES)
    parser.add_argument("--file", type=Path, help="Use a local ZIP instead of the FIRMWARE_URL environment variable")
    parser.add_argument("--sha256", type=expected_hash, default=os.environ.get("FIRMWARE_SHA256", ""),
                        help="Expected full ZIP SHA-256")
    args = parser.parse_args()
    try:
        if args.file:
            print(inspect_ota(args.file, args.model, args.sha256))
        else:
            url = os.environ.get("FIRMWARE_URL", "").strip()
            if not url:
                parser.error("Set FIRMWARE_URL to an HTTPS direct link or use --file")
            with tempfile.TemporaryDirectory() as directory:
                path = Path(directory) / "ota.zip"
                download(url, path)
                print(inspect_ota(path, args.model, args.sha256))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
