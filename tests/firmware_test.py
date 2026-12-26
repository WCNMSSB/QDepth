"""Offline OTA validation tests with tiny synthetic A/B payloads."""
import base64
import hashlib
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import firmware


class FirmwareTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.path = Path(temp.name) / "firmware.zip"

    def fixture(self, device="eureka", build="52433670017700520", sdk=34, extra="", payload=b"CrAUtest"):
        meta = (f"ota-type=AB\npre-device={device}\npost-sdk-level={sdk}\n"
                f"post-build=oculus/{device}/{device}:14/UP1A.231005.007.A1/{build}:user/release-keys\n"
                f"post-build-incremental={build}\n{extra}")
        digest = base64.b64encode(hashlib.sha256(b"CrAUtest").digest()).decode()
        with ZipFile(self.path, "w") as ota:
            ota.writestr(firmware.METADATA, meta)
            ota.writestr("payload_properties.txt", f"FILE_SIZE=8\nFILE_HASH={digest}\n")
            ota.writestr("payload.bin", payload)

    def test_models_and_hash(self):
        for model, device, build in (("Q3", "eureka", "52433670017700520"),
                                     ("Q3s", "panther", "4183210031400610")):
            self.fixture(device, build)
            digest = hashlib.sha256(self.path.read_bytes()).hexdigest().upper()
            self.assertEqual(firmware.inspect_ota(self.path, model, digest), build)
            with self.assertRaisesRegex(ValueError, "SHA-256"):
                firmware.inspect_ota(self.path, model, "0" * 64)
            with self.assertRaisesRegex(ValueError, "device"):
                firmware.inspect_ota(self.path, "Q3s" if model == "Q3" else "Q3")

    def test_rejected_inputs(self):
        for kwargs in (dict(sdk=32), dict(extra="pre-build-incremental=123"),
                       dict(extra="pre-device=eureka"), dict(build="123; exit 0"),
                       dict(payload=b"fakefile"), dict(payload=b"CrAU"), dict(payload=b"CrAUbadd")):
            with self.subTest(kwargs=kwargs), self.assertRaises(ValueError):
                self.fixture(**kwargs)
                firmware.inspect_ota(self.path, "Q3")
        self.path.write_bytes(b"<html>Not a direct link</html>")
        with self.assertRaises(ValueError):
            firmware.inspect_ota(self.path, "Q3")

    def test_https_only_and_redaction(self):
        for url in ("http://example.org", "file:///tmp/ota", "https://user:passwd@example.org"):
            with self.assertRaises(ValueError):
                firmware.HTTPSRedirect().redirect_request(None, None, 302, "", {}, url)
            with self.assertRaises(ValueError):
                firmware.download(url, self.path)
        url = "https://example.org/Quest 3S?key=private"
        with patch.object(firmware, "build_opener") as opener:
            request = opener.return_value.open
            request.side_effect = OSError(url)
            with self.assertRaises(ValueError) as error:
                firmware.download(url, self.path)
            self.assertNotIn("private", str(error.exception))
            request.assert_called_once_with(url.replace(" ", "%20"), timeout=60)

    def test_download_cli(self):
        self.fixture()
        blob = self.path.read_bytes()
        env = {"FIRMWARE_URL": "https://example.org/ota.zip?key=secret",
               "FIRMWARE_SHA256": hashlib.sha256(blob).hexdigest()}
        response = io.BytesIO(blob)
        response.status, response.headers = 200, {"Content-Length": str(len(blob))}
        with patch.dict(os.environ, env), patch.object(firmware, "build_opener") as opener, \
                patch.object(sys, "argv", ["firmware.py", "--model", "Q3"]), \
                patch.object(sys, "stdout", io.StringIO()) as out:
            opener.return_value.open.return_value = response
            firmware.main()
            self.assertEqual(out.getvalue(), "52433670017700520\n")

    def test_size_limit_with_or_without_content_length(self):
        with patch.object(firmware, "build_opener") as opener, patch.object(firmware, "MAX_SIZE", 3):
            for headers in ({}, {"Content-Length": "4"}):
                body = io.BytesIO(b"data")
                body.status, body.headers = 200, headers
                opener.return_value.open.return_value = body
                with self.assertRaises(ValueError):
                    firmware.download("https://example.org/ota.zip", self.path)
                self.assertEqual(self.path.stat().st_size, 0)


if __name__ == "__main__":
    unittest.main()
