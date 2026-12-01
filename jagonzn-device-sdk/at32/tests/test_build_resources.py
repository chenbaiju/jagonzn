"""实际链接压缩后的Flash用量及独立64字节诊断区容量守卫。"""
import importlib.util
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch

SDK = Path(__file__).resolve().parents[1]
for ancestor in SDK.parents:
    public_tools = ancestor / "jagonzn-device-sdk/at32/tools"
    if (public_tools / "baseline.py").is_file():
        sys.path.insert(0, str(public_tools))
        break
sys.path.insert(0, str(SDK / "tools"))
spec = importlib.util.spec_from_file_location("candidate_build", SDK / "tools/build_test_candidate.py")
builder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(builder)


def summary(rom, ram):
    return (f"Total ROM Size (Code + RO Data + RW Data) {rom} (51.16kB)\n"
            f"Total RW Size (RW Data + ZI Data) {ram} (24.47kB)\n")


class ResourceTests(unittest.TestCase):
    def test_compact_recipe_is_explicit_and_preserves_default_optimization(self):
        vendor = Path('synthetic-vendor')
        for name, level in [('src/ssl/ssl_hs_client.c', 2), ('src/ec/ec_p256_m31.c', 2),
                            ('src/int/i31_decmod.c', 2), ('src/ssl/prf.c', 2),
                            ('src/symcipher/aes_ct.c', 1), ('src/int/i31_muladd.c', 1),
                            ('src/hash/multihash.c', 2)]:
            self.assertEqual(builder.unit_optimization(vendor/name, vendor, 3, True), level)
            self.assertEqual(builder.unit_optimization(vendor/name, vendor, 3, False), 3)
        self.assertEqual(builder.unit_optimization(vendor/'src/ssl/ssl_engine.c', vendor, 3, True), 3)
        self.assertEqual(builder.unit_optimization(Path('src/aes_ct.c'), vendor, 3, True), 3)

    def test_missing_or_invalid_door_polarity_stops_before_compiler_or_output(self):
        for value in (None, False, True, -1, 2, 0.0, "1"):
            with self.subTest(value=value), patch.object(builder, "run") as compiler:
                with self.assertRaisesRegex(ValueError, "门磁关门电平"):
                    builder.build(SimpleNamespace(door_closed_level=value))
                compiler.assert_not_called()

    def test_compressed_rw_uses_actual_flash_and_uncompressed_ram(self):
        self.assertEqual(builder.validate_resource_sizes(52388, 41916, 10328, 368, 24688,
                                                         summary(52388, 25056)),
                         {"ROM": 52388, "RW": 25056})

    def test_uncompressed_and_exact_capacity_boundaries(self):
        self.assertEqual(builder.validate_resource_sizes(55296, 54000, 1000, 296, 32472,
                                                         summary(55296, 32768)),
                         {"ROM": 55296, "RW": 32768})

    def test_image_mismatch_or_unexplained_larger_load_is_rejected(self):
        for image, text in [(52387, summary(52388, 25056)),
                            (53000, summary(53000, 25056))]:
            with self.assertRaises(ValueError):
                builder.validate_resource_sizes(image, 41916, 10328, 368, 24688, text)

    def test_execution_ram_not_compressed_flash_is_capacity_basis(self):
        with self.assertRaises(ValueError):
            builder.validate_resource_sizes(1000, 800, 100, 40000, 0, summary(1000, 40000))
        with self.assertRaises(ValueError):
            builder.validate_resource_sizes(55297, 54000, 1000, 297, 0, summary(55297, 297))

    def test_ram_total_includes_trace_and_must_not_exceed_physical_ram(self):
        with self.assertRaises(ValueError):
            builder.validate_resource_sizes(1000, 800, 100, 100, 32669, summary(1000, 32769))

    def test_missing_duplicate_or_inconsistent_map_is_rejected(self):
        for text in ("", summary(52388, 25056) * 2, summary(52388, 144),
                     summary(52388, 25056).replace("52388", "-1")):
            with self.assertRaises(ValueError):
                builder.validate_resource_sizes(52388, 41916, 10328, 368, 24688, text)


if __name__ == "__main__":
    unittest.main()
