"""离线迁移预检不删除来源，也不把可解析解释成可烧录。"""
import struct
import unittest
import zlib
from outbox_migration_review import START, crc8, parse_page, review, version_valid


def seal(page):
    struct.pack_into('<II', page, 1016, zlib.crc32(page[:1016]), 0x43514C54)
    return page


def page(fmt=3, generation=1, utc=1703675705):
    data = bytearray(b'\xff' * 1024)
    struct.pack_into('<10I', data, 0, 0x31514C54, generation, 1, 1, 10, 0, 1, 0, utc, fmt)
    data[40:73] = b'1.0.0\0' + bytes(27)
    struct.pack_into('<I', data, 76, 0)
    for index in range(4):
        value = bytearray(16)
        value[6], value[8], value[15] = 0x70, 0x80, index + 1
        data[80 + index * 16:96 + index * 16] = value
    raw = bytearray(16)
    struct.pack_into('<II', raw, 0, utc, 10)
    raw[15] = crc8(raw[:15])
    data[144:160] = raw
    struct.pack_into('<4I', data, 160, 0, 2, 0, 0)
    data[944:976] = bytes(range(32))
    if fmt == 4:
        struct.pack_into('<3I', data, 976, 1, 1792368000, 10)
    return seal(data)


def image(first, second=None):
    data = bytearray(b'\xff' * 131072)
    data[START:START + 1024] = first
    if second is not None:
        data[START + 1024:START + 2048] = second
    return bytes(data)


class Cases(unittest.TestCase):
    def test_nonempty_old_model_and_unknown_time_remain_blocked(self):
        original = image(page())
        result = review(original, original, '1.3.0')
        self.assertTrue(result['nonemptyModelConflict'])
        self.assertFalse(result['migrationExecutable'])
        self.assertFalse(result['sourceConfirmationAuthorized'])
        self.assertFalse(result['flashExecuted'])
        self.assertEqual(len(result['quarantinedSourceIds']), 1)
        self.assertEqual(result['active']['count'], 1)
        self.assertEqual(original, image(page()))

    def test_matching_model_is_not_authorization(self):
        original = image(page())
        result = review(original, original, '1.0.0')
        self.assertFalse(result['nonemptyModelConflict'])
        self.assertFalse(result['migrationExecutable'])

    def test_v4_signature_is_preserved_in_inventory(self):
        original = image(page(4))
        result = review(original, original, '1.3.0')
        self.assertEqual(result['active']['tamperSignature'], page(4)[976:988].hex())
        self.assertEqual(result['active']['format'], 4)

    def test_page_selection_wrap_and_ambiguity(self):
        original = image(page(generation=0xFFFFFFFF), page(generation=1))
        self.assertEqual(review(original, original, '1.3.0')['activePage'], 1)
        for generation in (1, 0x80000001):
            original = image(page(), page(generation=generation))
            with self.assertRaisesRegex(ValueError, '代际歧义'):
                review(original, original, '1.3.0')

    def test_torn_page_falls_back_without_repair(self):
        bad = page(generation=2)
        bad[1020] ^= 1
        original = image(page(), bad)
        self.assertEqual(review(original, original, '1.3.0')['activePage'], 0)

    def test_invalid_entries_rejected_even_with_valid_page_crc(self):
        variants = []
        for offset, value in ((160, 4), (164, 32), (172, 1), (36, 6)):
            bad = page()
            struct.pack_into('<I', bad, offset, value)
            variants.append(seal(bad))
        bad = page()
        bad[96:112] = bad[80:96]
        variants.append(seal(bad))
        bad = page()
        bad[144] ^= 1
        variants.append(seal(bad))
        for bad in variants:
            with self.subTest():
                self.assertIsNone(parse_page(bad))

    def test_backup_disagreement_and_empty_storage_refused(self):
        original = image(page())
        for other in (original[:-1], bytes(131072)):
            with self.assertRaises(ValueError):
                review(original, other, '1.3.0')
        with self.assertRaises(ValueError):
            review(bytes(131072), bytes(131072), '1.3.0')

    def test_exact_model_version_bounds(self):
        self.assertTrue(version_valid('65535.65535.65535'))
        for value in ('01.0.0', '65536.0.0', '1.3', '1.3.0-beta', '1.3.0\n', None):
            self.assertFalse(version_valid(value))

    def test_v5_source_models_and_third_version_guard(self):
        mixed = page(4)
        struct.pack_into('<I', mixed, 36, 5)
        struct.pack_into('<3H', mixed, 988, 65535, 65535, 65535)
        original = image(seal(mixed))
        result = review(original, original, '1.0.0')
        self.assertEqual(result['active']['sources'][0]['modelVersion'], '65535.65535.65535')
        self.assertFalse(result['nonemptyModelConflict'])
        struct.pack_into('<I', mixed, 172, 1)
        self.assertEqual(parse_page(seal(mixed))['sources'][0]['modelVersion'], '1.0.0')
        result = review(original, original, '1.4.0')
        self.assertIn('third model rejected', result['requiredWork'])
        self.assertFalse(result['migrationExecutable'])

    def test_v5_bad_selector_extension_and_equal_models_refused(self):
        mixed = page(4)
        struct.pack_into('<I', mixed, 36, 5)
        struct.pack_into('<3H', mixed, 988, 1, 2, 0)
        for offset in (172, 994):
            bad = bytearray(mixed)
            bad[offset] = 2
            self.assertIsNone(parse_page(seal(bad)))
        struct.pack_into('<3H', mixed, 988, 1, 0, 0)
        self.assertIsNone(parse_page(seal(mixed)))

    def test_empty_v5_still_requires_explicit_slot_advancement(self):
        mixed=page(4)
        struct.pack_into('<I',mixed,36,5)
        struct.pack_into('<I',mixed,8,0)
        struct.pack_into('<3H',mixed,988,1,2,0)
        original=image(seal(mixed))
        result=review(original,original,'1.4.0')
        self.assertFalse(result['nonemptyModelConflict'])
        self.assertTrue(result['modelChangeConflict'])
        self.assertFalse(result['migrationExecutable'])


if __name__ == '__main__':
    unittest.main()
