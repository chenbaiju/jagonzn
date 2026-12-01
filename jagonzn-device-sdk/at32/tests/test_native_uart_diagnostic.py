"""UART抓取诊断离线反例；不连接探针、不派发锁控命令。"""
from pathlib import Path
import struct
import sys
import unittest

SDK = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SDK / "tools"))
from native_uart_diagnostic import analyze_capture


def packet(command=1, direction=1, payload=None):
    if payload is None:
        payload = struct.pack("<IIBBB", 42, 1791770000, 0, 0x11, 7) + bytes(11)
    header = struct.pack("<HBBH", 0xAA55, direction, command, len(payload))
    body = header + payload
    return body + bytes([sum(body) & 0xFF])


class Cases(unittest.TestCase):
    def test_known_heartbeat_keeps_only_non_sensitive_state_summary(self):
        payload = bytearray(packet()[6:-1])
        payload[11:21] = bytes(range(1, 11))  # 卡号/MAC位置仅用于验证不输出负载字段。
        report = analyze_capture(packet(payload=bytes(payload)))
        self.assertEqual(report["unknownStates"], 0)
        row = report["observations"][0]
        self.assertEqual(row["kind"], "heartbeat_state")
        self.assertEqual(row["rawState"], dict(bleFlag=0, pathNibble=1, staNibble=1))
        self.assertNotIn("payload", row)
        self.assertNotIn("unlockCount", row)
        self.assertNotIn("card", row)
        self.assertNotIn("mac", row)

    def test_unknown_sta_is_bounded_and_preserves_raw_state_and_capture_context(self):
        payload = bytearray(packet()[6:-1])
        payload[9] = 0x27  # Path 7 / 未映射 Sta 2；只测诊断，不解释业务语义。
        raw = packet(payload=bytes(payload))
        report = analyze_capture(raw, capture_tick=123456, observed_at="2026-10-16T09:30:00+08:00")
        self.assertEqual(report["unknownStates"], 1)
        row = report["observations"][0]
        self.assertEqual(row["kind"], "unknown_state")
        self.assertEqual(row["rawState"], dict(bleFlag=0, pathNibble=7, staNibble=2))
        self.assertEqual((row["direction"], row["command"], row["length"]), (1, 1, 22))
        self.assertTrue(row["checksumValid"])
        self.assertEqual(row["captureTick"], 123456)
        self.assertEqual(report["timestampScope"], "capture_window_not_per_frame")
        self.assertFalse(report["containsRawPayload"])

    def test_unknown_command_records_header_and_checksum_without_payload(self):
        raw = packet(command=0x0C, payload=b"\xAA\x55secret-card-data")
        report = analyze_capture(raw, limit=4)
        self.assertEqual(report["unknownCommands"], 1)
        row = report["observations"][0]
        self.assertEqual((row["direction"], row["command"], row["length"]), (1, 0x0C, 18))
        self.assertTrue(row["checksumValid"])
        self.assertNotIn("payload", row)
        self.assertNotIn("secret-card-data", str(report))

    def test_heartbeat_on_unexpected_direction_is_not_accepted_as_known(self):
        report = analyze_capture(packet(direction=2))
        self.assertEqual(report["unknownCommands"], 1)
        self.assertEqual(report["unknownStates"], 0)
        self.assertEqual(report["observations"][0]["kind"], "unknown_command")

    def test_corrupt_frame_is_not_misreported_as_unknown_status(self):
        raw = bytearray(packet())
        raw[6 + 9] = 0x27
        report = analyze_capture(bytes(raw), limit=4)
        self.assertEqual(report["checksumFailures"], 1)
        self.assertEqual(report["unknownStates"], 0)
        self.assertEqual(report["observations"][0]["kind"], "checksum_error")
        self.assertNotIn("rawState", report["observations"][0])

    def test_concatenation_embedded_header_and_partial_tail(self):
        normal = packet()
        unknown = packet(command=0x0C, payload=b"\x55\xAAinside")
        report = analyze_capture(b"noise" + normal + unknown[:5])
        self.assertEqual(report["framesSeen"], 1)
        self.assertEqual(report["unknownCommands"], 0)
        self.assertTrue(report["partialHeader"])
        report = analyze_capture(normal + unknown)
        self.assertEqual(report["framesSeen"], 2)
        self.assertEqual(report["unknownCommands"], 1)

    def test_malformed_lengths_resynchronize_and_output_limit_is_enforced(self):
        malformed = struct.pack("<HBBH", 0xAA55, 1, 0xEE, 281)
        unknown = packet(command=0x0C, payload=b"x")
        report = analyze_capture(malformed + unknown * 4, limit=2)
        self.assertEqual(report["malformedHeaders"], 1)
        self.assertEqual(report["unknownCommands"], 4)
        self.assertEqual(len(report["observations"]), 2)
        self.assertEqual(report["observationsDropped"], 2)

    def test_capture_and_time_arguments_are_bounded_and_explicit(self):
        with self.assertRaisesRegex(ValueError, "64KB"):
            analyze_capture(b"x" * 65537)
        with self.assertRaisesRegex(ValueError, "uint32"):
            analyze_capture(b"", capture_tick=-1)
        with self.assertRaisesRegex(ValueError, "带时区"):
            analyze_capture(b"", observed_at="2026-10-16T09:30:00")
        with self.assertRaisesRegex(ValueError, "1到64"):
            analyze_capture(b"", limit=65)


if __name__ == "__main__":
    unittest.main(verbosity=2)
