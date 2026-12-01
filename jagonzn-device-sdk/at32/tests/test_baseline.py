"""验证基线检查在候选损坏、边界越界和输入不确定时保持拒绝。"""

import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

MODULE = Path(__file__).resolve().parents[1] / "tools/baseline.py"
SPEC = importlib.util.spec_from_file_location("baseline", MODULE)
baseline = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(baseline)


def record(address, kind, data):
    data = bytes([len(data), address >> 8, address & 255, kind]) + data
    return ":" + (data + bytes([-sum(data) & 255])).hex().upper()


class BaselineTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / "source"
        self.project_dir = self.root / "AT32F4xx/1.ZN-DM08/1.ZN-DM08-IV"
        self.project_dir.mkdir(parents=True)
        (self.project_dir / "UserApp").mkdir()
        (self.project_dir / "UserApp/main.c").write_text("int main(void) { return 0; }", encoding="utf-8")
        library = self.root / "AT32F4xx/UserLibrary"
        (library / "MCUDrive").mkdir(parents=True)
        self.flash = library / "MCUDrive/Flash.h"
        self.flash.write_text("""#ifndef FLASH_H
#define FLASH_H
#ifdef AT32F415RCT7
#define MCU_FLASH_SIZE 256
#else
#define MCU_FLASH_SIZE 128
#endif
#endif
""", encoding="utf-8")
        self.hardware = library / "Hardware.h"
        self.hardware.write_text("""#ifndef HARDWARE_H
#define HARDWARE_H
#define BOOTLOADER_ADDR 0x08000000
#define BOOTLOADER_SIZE (8*1024)
#define USER_APP_START_ADDR (BOOTLOADER_ADDR+BOOTLOADER_SIZE)
#if (MCU_FLASH_SIZE == 256)
#define USER_APP_SIZE (110*1024)
#else
#define USER_APP_SIZE (54*1024)
#endif
#define USER_DATA0_START_ADDR (USER_APP_START_ADDR+USER_APP_SIZE)
#define USER_DATA0_SIZE 1024
#define USER_DATA1_START_ADDR (USER_DATA0_START_ADDR+USER_DATA0_SIZE)
#define USER_DATA1_SIZE 1024
#define UPGRADE_DATA_START_ADDR (USER_DATA1_START_ADDR+USER_DATA1_SIZE)
#define UPGRADE_DATA_SIZE (54*1024)
/*****END*****/
#endif
""", encoding="utf-8")
        self.project = self.project_dir / "ZN-DM08-IV.uvprojx"
        self.project.write_text("""<Project><Targets><Target>
<TargetName>fixture</TargetName><pArmCC>V5.06 update 6 (build 750)</pArmCC>
<TargetOption><Device>-AT32F415CBT7</Device>
<Cads><VariousControls><Define>AT32F415CBT7,BOOTLOADER</Define></VariousControls></Cads>
<OnChipMemories><OCR_RVCT4><StartAddress>0x08002000</StartAddress><Size>0xD800</Size></OCR_RVCT4></OnChipMemories>
</TargetOption><Groups><Group><Files><File><FilePath>.\\UserApp\\main.c</FilePath></File></Files></Group></Groups>
</Target></Targets></Project>""", encoding="utf-8")
        (self.project_dir / "_build").mkdir()
        (self.project_dir / "BIN").mkdir()
        self.hex = self.project_dir / "_build/APP_MCU.hex"
        self.binary = self.project_dir / "BIN/APP_MCU.bin"
        self.image = bytes.fromhex("004000208D210008")
        self.binary.write_bytes(self.image)
        self.write_hex()

    def write_hex(self, address=0x2000, image=None, eof=True):
        lines = [record(0, 4, b"\x08\x00"), record(address, 0, self.image if image is None else image)]
        if eof:
            lines.append(record(0, 1, b""))
        self.hex.write_text("\n".join(lines), encoding="ascii")

    def inspect(self):
        with patch.object(baseline, "toolchain", return_value={"available": True, "matchesDeclaredVersion": True}):
            return baseline.audit(self.root)

    def test_limited_source_pass_does_not_grant_firmware_or_hardware(self):
        result = self.inspect()
        self.assertTrue(result["sourcePreflightPassed"])
        for field in ("releaseQualified", "hardwareQualified", "firmwareRebuilt", "flashExecuted"):
            self.assertFalse(result[field])
        self.assertEqual(result["historicalImage"]["sourceAppRemainingBytes"], 54 * 1024 - 8)

    def test_historical_110kb_linker_is_blocked_even_small_image_fits(self):
        self.project.write_text(self.project.read_text().replace("0xD800", "0x1B800"))
        result = self.inspect()
        self.assertTrue(result["historicalImage"]["imageFitsSourceApp"])
        self.assertIn({"code": "LINKER_LAYOUT_CONFLICT"}, result["issues"])
        self.assertFalse(result["sourcePreflightPassed"])

    def test_hex_cannot_write_bootloader_or_configuration(self):
        for address in (0, 0xF800):
            with self.subTest(address=address):
                self.write_hex(address)
                with self.assertRaises(baseline.AuditError):
                    self.inspect()

    def test_hex_corruption_duplicate_gap_and_missing_eof_are_rejected(self):
        for kind in ("checksum", "duplicate", "gap", "missing_end"):
            with self.subTest(kind=kind):
                self.write_hex(eof=kind != "missing_end")
                text = self.hex.read_text()
                if kind == "checksum":
                    text = text.replace("8D", "8E")
                elif kind == "duplicate":
                    text = text.replace(record(0, 1, b""), record(0x2000, 0, self.image) + "\n" + record(0, 1, b""))
                elif kind == "gap":
                    text = text.replace(record(0, 1, b""), record(0x2010, 0, b"x") + "\n" + record(0, 1, b""))
                self.hex.write_text(text)
                with self.assertRaises(baseline.AuditError):
                    self.inspect()

    def test_same_size_different_bin_is_not_accepted(self):
        self.binary.write_bytes(self.image[:-1] + b"x")
        self.assertIn({"code": "HISTORICAL_HEX_BIN_DIFFER"}, self.inspect()["issues"])

    def test_missing_project_source_is_recorded_as_blocker(self):
        (self.project_dir / "UserApp/main.c").unlink()
        self.assertIn({"code": "PROJECT_SOURCES_MISSING", "count": 1}, self.inspect()["issues"])

    def test_include_only_source_changes_the_binding(self):
        before = self.inspect()["sourceBindingSha256"]
        (self.project_dir / "UserApp/unlisted.h").write_text("#define LIMIT 1")
        self.assertNotEqual(before, self.inspect()["sourceBindingSha256"])

    def test_reference_outside_source_is_rejected(self):
        self.project.write_text(self.project.read_text().replace(".\\UserApp\\main.c", "../../../../outside.c"))
        with self.assertRaises(baseline.AuditError):
            self.inspect()

    def test_windows_absolute_and_drive_relative_references_are_rejected(self):
        original = self.project.read_text()
        for reference in ("C:\\outside.c", "C:outside.c", "\\\\server\\share\\outside.c"):
            with self.subTest(reference=reference):
                self.project.write_text(original.replace(".\\UserApp\\main.c", reference))
                with self.assertRaises(baseline.AuditError):
                    self.inspect()

    def test_sources_artifacts_and_input_list_must_remain_stable_during_audit(self):
        for kind in ("source", "artifact", "new_header"):
            with self.subTest(kind=kind):
                def mutate(*args):
                    if kind == "source":
                        self.flash.write_text(self.flash.read_text() + "\n// changed")
                    elif kind == "artifact":
                        self.binary.write_bytes(self.image[:-1] + b"x")
                    else:
                        (self.project_dir / "UserApp/added.h").write_text("#define ADDED 1")
                    return {"available": True, "matchesDeclaredVersion": True}

                with patch.object(baseline, "toolchain", side_effect=mutate):
                    with self.assertRaises(baseline.AuditError):
                        baseline.audit(self.root)
                self.binary.write_bytes(self.image)

    def test_target_and_chip_macro_must_agree(self):
        self.project.write_text(self.project.read_text().replace("AT32F415CBT7,BOOTLOADER", "AT32F415RCT7,BOOTLOADER"))
        with self.assertRaises(baseline.AuditError):
            self.inspect()

    def test_layout_overflow_and_uninterpretable_expression_are_rejected(self):
        for replacement in ("(200*1024)", "unknown(54)"):
            with self.subTest(expression=replacement):
                original = self.hardware.read_text()
                self.hardware.write_text(original.replace("(54*1024)", replacement))
                with self.assertRaises(baseline.AuditError):
                    self.inspect()
                self.hardware.write_text(original)

    def test_compiler_build_1750_is_not_build_750(self):
        executable = Path(self.temp.name) / "armcc"
        executable.touch()
        for text, matched in ((b"ARM C/C++ Compiler, 5.06 [Build 750]", True),
                              (b"ARM C/C++ Compiler, 5.06 [Build 1750]", False)):
            with patch.object(baseline.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, text, b"")):
                self.assertEqual(baseline.toolchain("V5.06 update 6 (build 750)", executable)["matchesDeclaredVersion"], matched)

    def test_cli_refuses_output_inside_original_and_does_not_echo_secret(self):
        args = ["baseline", "--source-root", str(self.root), "--report", str(self.root / "secret-report.json")]
        error = io.StringIO()
        with patch.object(baseline.sys, "argv", args), contextlib.redirect_stderr(error):
            self.assertEqual(baseline.main(), 2)
        self.assertFalse((self.root / "secret-report.json").exists())
        self.assertNotIn("secret-report", error.getvalue())

    def test_cli_refuses_overwrite_and_preserves_original_input_bytes(self):
        output = Path(self.temp.name) / "report.json"
        output.write_bytes(b"existing-evidence")
        before = {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in self.root.rglob("*") if path.is_file()}
        with patch.object(baseline.sys, "argv", ["baseline", "--source-root", str(self.root), "--report", str(output)]), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(baseline.main(), 2)
        self.assertEqual(output.read_bytes(), b"existing-evidence")
        after = {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in self.root.rglob("*") if path.is_file()}
        self.assertEqual(before, after)

    def test_cli_emits_blocked_report_without_modifying_original(self):
        output = Path(self.temp.name) / "new-report.json"
        before = {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in self.root.rglob("*") if path.is_file()}
        with patch.object(baseline.sys, "argv", ["baseline", "--source-root", str(self.root), "--report", str(output)]), \
                patch.object(baseline, "toolchain", return_value={"available": False, "matchesDeclaredVersion": False}), \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(baseline.main(), 2)
        report = json.loads(output.read_text(encoding="utf-8"))
        self.assertIn({"code": "DECLARED_COMPILER_UNAVAILABLE"}, report["issues"])
        self.assertFalse(report["sourcePreflightPassed"])
        self.assertFalse(report["releaseQualified"])
        after = {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in self.root.rglob("*") if path.is_file()}
        self.assertEqual(before, after)


if __name__ == "__main__":
    unittest.main()
