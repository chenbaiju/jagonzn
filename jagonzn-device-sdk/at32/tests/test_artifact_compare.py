"""历史制品损坏或有额外差异时，不认领时间字面量解释与发布资格。"""

import contextlib
import importlib.util
import io
import json
from pathlib import Path
import struct
import sys
import unittest
from unittest.mock import patch

import test_baseline

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import artifact_compare as artifact


def make_elf(image, start=0x08002000):
    identity = b"\x7fELF\x01\x01\x01" + bytes(9)
    header = struct.pack("<16sHHIIIIIHHHHHH", identity, 2, 40, 1, start | 1, 52, 0, 0, 52, 32, 1, 0, 0, 0)
    segment = struct.pack("<IIIIIIII", 1, 84, start, start, len(image), len(image), 7, 4)
    return header + segment + image


def image_with_dates(time=b"09:13:16", date=b"Oct  8 2026"):
    image = bytearray(64)
    image[16:25] = time + b"\0"
    image[32:44] = date + b"\0"
    return bytes(image)


class ArtifactTests(unittest.TestCase):
    def setUp(self):
        self.fixture = test_baseline.BaselineTests("test_limited_source_pass_does_not_grant_firmware_or_hardware")
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.root = self.fixture.root
        self.project = self.fixture.project_dir
        self.image = image_with_dates()
        self.fixture.image = self.image
        self.fixture.binary.write_bytes(self.image)
        self.fixture.write_hex()
        self.axf = self.project / "_build/APP_MCU.axf"
        self.axf.write_bytes(make_elf(self.image))
        (self.project / "Listings").mkdir()
        (self.project / "Listings/APP_MCU.map").write_text(
            "0x08002000 0x08002000 0x00000040 Code RO 4 i.main main.o\n", encoding="utf-8")
        (self.project / "UserApp/Config.c").write_text("#define COMPILE_TIME __DATE__\n", encoding="utf-8")
        self.main_source = self.project / "UserApp/main.c"
        self.main_source.write_text('void main(void) { printf("%s %s", COMPILE_TIME, __TIME__); }', encoding="utf-8")
        self.region = {"start": 0x08002000, "size": 64, "endExclusive": 0x08002040}
        self.app = {"start": 0x08002000, "size": 54 * 1024, "endExclusive": 0x0800F800}
        self.package_image = image_with_dates(b"13:32:00", b"Apr 22 2025")
        self.key = b"K" * 32
        directory = self.root / "GeneralFun/udp_client"
        directory.mkdir(parents=True)
        self.key_source = directory / "udp_client_api.c"
        self.key_source.write_text('const char g_udp_aeskey[] = "' + self.key.decode() + '";', encoding="utf-8")
        self.package = self.project / "BIN/Updata_fixture.bin"

    def inspect(self, package=False):
        with patch.object(artifact.baseline, "toolchain", return_value={"available": False, "matchesDeclaredVersion": False}):
            return artifact.audit_artifacts(self.root, package)

    def encode_package(self, image=None, corrupt_crc=False, extra_marker=False):
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
        image = self.package_image if image is None else image
        crc = artifact.crc16_modbus(image) ^ int(corrupt_crc)
        trailer = struct.pack("<4sIHHHI7s7s", b"JGZN", len(image), crc, 2, 21, 0, bytes(7), b"UPGRADE")
        padding = b"JGZN" + bytes(12) if extra_marker else bytes(16)
        plaintext = image + padding + trailer + bytes(16)
        encryptor = Cipher(algorithms.AES(self.key), modes.ECB()).encryptor()
        self.package.write_bytes(encryptor.update(plaintext) + encryptor.finalize())

    def test_axf_bin_hex_agreement_does_not_release_firmware(self):
        report = self.inspect()
        self.assertTrue(report["staticAuditComplete"])
        self.assertTrue(report["axfMatchesBin"])
        self.assertTrue(report["hexMatchesBin"])
        self.assertFalse(report["sourcePreflightPassed"])
        self.assertIn({"code": "DECLARED_COMPILER_UNAVAILABLE"}, report["baselineIssues"])
        for field in ("firmwareRebuilt", "hardwareQualified", "flashExecuted", "releaseQualified"):
            self.assertFalse(report[field])

    def test_elf_wrong_target_truncated_table_and_outside_application_are_rejected(self):
        wrong_machine = bytearray(make_elf(self.image))
        struct.pack_into("<H", wrong_machine, 18, 3)
        truncated_payload = make_elf(self.image)[:-1]
        outside_entry = bytearray(make_elf(self.image))
        struct.pack_into("<I", outside_entry, 24, 0x08000001)
        for data in (b"not-elf", bytes(wrong_machine), make_elf(self.image)[:60], truncated_payload,
                     make_elf(self.image, 0x08000000), bytes(outside_entry)):
            with self.subTest(input_hash=artifact.sha256(data)):
                with self.assertRaises(artifact.baseline.AuditError):
                    artifact.elf_load_image(data, self.app)

    def test_two_load_segments_are_rejected(self):
        data = bytearray(make_elf(self.image))
        struct.pack_into("<H", data, 44, 2)
        data[84:84] = data[52:84]
        with self.assertRaises(artifact.baseline.AuditError):
            artifact.elf_load_image(bytes(data), self.app)

    def test_same_size_changed_axf_is_recorded_as_different(self):
        self.axf.write_bytes(make_elf(self.image[:-1] + b"x"))
        report = self.inspect()
        self.assertFalse(report["staticAuditComplete"])
        self.assertIn({"code": "HISTORICAL_APPLICATIONS_DIFFER"}, report["issues"])

    def test_date_only_comparison_keeps_distinct_application_candidates(self):
        comparison = artifact.compare_build_literals(self.image, self.package_image, self.app["start"], self.region)
        self.assertTrue(comparison["buildLiteralsOnly"])
        self.assertFalse(comparison["applicationsIdentical"])
        self.assertEqual(comparison["differentByteCount"], 12)
        self.assertEqual(comparison["otherDifferentByteCount"], 0)
        identical = artifact.compare_build_literals(self.image, self.image, self.app["start"], self.region)
        self.assertTrue(identical["applicationsIdentical"])
        self.assertFalse(identical["buildLiteralsOnly"])

    def test_extra_code_difference_is_never_explained_by_date_literals(self):
        modified = bytearray(self.package_image)
        modified[1] = 99
        comparison = artifact.compare_build_literals(self.image, bytes(modified), self.app["start"], self.region)
        self.assertFalse(comparison["buildLiteralsOnly"])
        self.assertEqual(comparison["otherDifferentByteCount"], 1)
        self.assertNotIn("rawBytes", comparison)

    def test_invalid_time_date_and_different_size_are_not_metadata_explanations(self):
        for image in (image_with_dates(b"29:00:00"), image_with_dates(date=b"Feb 31 2025"), self.image[:-1]):
            with self.subTest(length=len(image)):
                self.assertFalse(artifact.compare_build_literals(self.image, image, self.app["start"], self.region)["buildLiteralsOnly"])

    def test_map_main_region_must_be_unique_and_within_app(self):
        line = "0x08002000 0x08002000 0x00000040 Code RO 4 i.main main.o\n"
        for text in ("missing", line + line, line.replace("0x08002000", "0x08000000")):
            with self.assertRaises(artifact.baseline.AuditError):
                artifact.main_region(text, self.app)

    def test_comments_do_not_count_as_build_macro_or_print_evidence(self):
        text = '/* #define COMPILE_TIME __DATE__ */\n// printf("%s", COMPILE_TIME, __TIME__);\nchar *url="https://example/";'
        cleaned = artifact.without_comments(text)
        self.assertNotIn("COMPILE_TIME", cleaned)
        self.assertIn('"https://example/"', cleaned)
        self.assertNotIn("COMPILE_TIME", artifact.code_only('printf("COMPILE_TIME, __TIME__)");'))

    @unittest.skipUnless(importlib.util.find_spec("cryptography"), "可选封装审查依赖未安装")
    def test_package_difference_requires_source_evidence_and_preserves_secrets(self):
        self.encode_package()
        report = self.inspect(True)
        self.assertTrue(report["legacyPackage"]["differenceExplanationSupported"])
        self.assertNotIn(self.key.decode(), json.dumps(report))
        self.assertFalse(report["legacyPackage"]["signatureQualified"])
        for false_evidence in ('// printf("%s", COMPILE_TIME, __TIME__);\n',
                               'printf("COMPILE_TIME, __TIME__)");\n'):
            with self.subTest(source_kind=false_evidence[:8]):
                self.main_source.write_text(false_evidence, encoding="utf-8")
                rejected = self.inspect(True)
                self.assertFalse(rejected["staticAuditComplete"])
                self.assertIn({"code": "PACKAGE_APPLICATION_DIFFERENCE_UNEXPLAINED"}, rejected["issues"])

    @unittest.skipUnless(importlib.util.find_spec("cryptography"), "可选封装审查依赖未安装")
    def test_package_bad_crc_ambiguous_trailer_and_wrong_key_are_rejected(self):
        for bad_crc, marker in ((True, False), (False, True)):
            self.encode_package(corrupt_crc=bad_crc, extra_marker=marker)
            with self.assertRaises(artifact.baseline.AuditError):
                self.inspect(True)
        self.encode_package()
        with self.assertRaises(artifact.baseline.AuditError):
            artifact.legacy_package(self.package.read_bytes(), 'const char g_udp_aeskey[] = "short";', self.app)

    @unittest.skipUnless(importlib.util.find_spec("cryptography"), "可选封装审查依赖未安装")
    def test_source_added_during_package_inspection_is_rejected(self):
        self.encode_package()
        original = artifact.legacy_package
        def mutate(*args):
            result = original(*args)
            (self.project / "UserApp/new-header.h").write_text("#define NEW 1", encoding="utf-8")
            return result
        with patch.object(artifact, "legacy_package", side_effect=mutate):
            with self.assertRaises(artifact.baseline.AuditError):
                self.inspect(True)

    def test_cli_does_not_overwrite_or_write_inside_original(self):
        output = Path(self.fixture.temp.name) / "existing.json"
        output.write_bytes(b"receipt")
        for destination in (output, self.root / "inside.json"):
            with patch.object(artifact.sys, "argv", ["artifact", "--source-root", str(self.root), "--report", str(destination)]), \
                    contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(artifact.main(), 2)
        self.assertEqual(output.read_bytes(), b"receipt")
        self.assertFalse((self.root / "inside.json").exists())


if __name__ == "__main__":
    unittest.main()
