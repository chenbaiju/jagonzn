"""先验证判读器的值/类型边界，避免在真实平台误报或漏报。"""
import unittest
from unittest.mock import Mock, patch
from pathlib import Path
import sys
import types
from platform_uplink_cases import matches, point_value, uuid7, inputs, Api
import uuid
import json
from platform_uplink_cases import SDK


class Cases(unittest.TestCase):
    def test_8080_requires_explicit_owned_backend_and_stays_loopback(self):
        decrypt = Mock(return_value={})
        with patch.dict(sys.modules, {'local_ram_recovery': types.SimpleNamespace(decrypt=decrypt)}):
            with self.assertRaises(ValueError): Api(Path('unused'), 'http://127.0.0.1:8080')
            with self.assertRaises(ValueError): Api(Path('unused'), 'http://192.168.1.99:8080', allow_owned_8080=True)
            decrypt.assert_not_called()
            self.assertEqual(Api(Path('unused'), 'http://127.0.0.1:8080', allow_owned_8080=True).base_url,
                             'http://127.0.0.1:8080')

    def test_alarm_model_allows_explicit_recovery_threshold(self):
        model = json.loads((SDK / "models/jg_m01_uplink.json").read_text(encoding="utf-8"))
        notices = [p for p in model["properties"] if p["propertyKey"].endswith("Notice")]
        self.assertEqual(len(notices), 2)
        self.assertTrue(all(p["minimumValue"] == 0 and p["maximumValue"] == 1 for p in notices))
    def test_tamper_candidate_preserves_old_model_and_has_no_recovery_state(self):
        old = json.loads((SDK / "models/jg_m01_uplink.json").read_text(encoding="utf-8"))
        new = json.loads((SDK / "models/jg_m01_tamper_notice.json").read_text(encoding="utf-8"))
        self.assertEqual(new['properties'][:-1], old['properties'])
        self.assertEqual(new['events'][:-1], old['events'])
        self.assertEqual(new['events'][-1]['eventKey'], 'tamperNotice')
        self.assertNotIn('tamperActive', {p['propertyKey'] for p in new['properties']})
        self.assertEqual({p['parameterKey'] for p in new['events'][-1]['parameters']},
                         {'sourceRecordId', 'rawPath', 'rawState', 'unlockCount'})
        rule = json.loads((SDK / 'models/jg_m01_tamper_alarm.template.json').read_text(encoding='utf-8'))
        self.assertEqual((rule['triggerOperator'], rule['triggerThreshold']), ('EQ', 1))
        self.assertEqual((rule['clearOperator'], rule['clearThreshold']), ('LT', 0))
        # 发生通知合法值均不能自动清警，人工清除策略不得退回EQ0。
        for value in (0, 1):
            self.assertFalse(value < rule['clearThreshold'])
        self.assertIs(rule['enabled'], False)
        self.assertIsNone(rule['deviceId'])

    def test_number_history_representation_and_uint32_are_exact(self):
        for value in (0, 42, 255, 65535, 4294967295):
            self.assertEqual(point_value(value), point_value(float(value)))
        self.assertNotEqual(point_value(4294967295), point_value(4294967294.0))

    def test_switch_is_never_number(self):
        self.assertNotEqual(point_value(True), point_value(1))
        self.assertNotEqual(point_value(False), point_value(0))
        self.assertFalse(matches({"doorOpen": 1}, {"doorOpen": True}))
        for value in (None, "42", {}, []):
            with self.assertRaises(ValueError):
                point_value(value)

    def test_model_enum_and_required_field_comparison(self):
        expected = {"dataType": "ENUM", "required": True, "enumOptions": ["REMOTE", "MF_CARD"]}
        self.assertTrue(matches(dict(expected, id="public-id"), expected))
        for field, value in [("required", False), ("required", 1),
                             ("enumOptions", ["REMOTE"]), ("dataType", "TEXT")]:
            actual = dict(expected); actual[field] = value
            self.assertFalse(matches(actual, expected))

    def test_run_sources_are_distinct_uuid7_and_collision_case_is_explicit(self):
        value = uuid.UUID(uuid7())
        self.assertEqual(value.version, 7)
        commands = inputs()
        self.assertEqual(len(commands), 8)
        ids = [uuid.UUID(line.split()[1]) for line in commands]
        self.assertEqual(len(set(ids)), 8)
        self.assertTrue(all(identity.version == 7 for identity in ids))
        # 最后两个同秒/同计数的真实来源不得被折叠为一个ID。
        first = bytes.fromhex(commands[-2].split()[2])
        second = bytes.fromhex(commands[-1].split()[2])
        self.assertEqual(first[:8], second[:8])
        self.assertEqual(int.from_bytes(first[4:8], "little"), 42)
        self.assertEqual((first[8] >> 1) & 15, 13)
        self.assertEqual((second[8] >> 1) & 15, 13)


if __name__ == "__main__":
    unittest.main()
