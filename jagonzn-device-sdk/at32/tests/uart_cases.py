"""UART真实线格式到开锁事件的边界向量；不会发送开锁动作或访问锁具。"""
import json
import struct
import subprocess
import unittest
from lock_uplink_cases import source, UTC


def packet(path=1, occurred=1, count=42, utc=UTC, ble=1, index=7, card=b"\x00\x12\x34\xab",
           command=1, direction=1):
    body = struct.pack("<IIBBB", count, utc, ble, path | occurred << 4, index) + card + bytes(7)
    raw = struct.pack("<HBBH", 0xAA55, direction, command, len(body)) + body
    return raw + bytes([sum(raw) & 255])


def frame(command=1, body=b"", direction=1, checksum=None):
    """构造任意命令/长度帧；校验和可显式破坏，用于分类诊断反例。"""
    raw = struct.pack("<HBBH", 0xAA55, direction, command, len(body)) + body
    if checksum is None:
        checksum = sum(raw) & 255
    return raw + bytes([checksum & 255])


class Cases(unittest.TestCase):
    def run_input(self, *groups):
        lines = []
        tick = 0
        for group in groups:
            if isinstance(group, bytes):
                for byte in group:
                    lines.append(f"byte {tick & 0xffffffff} {byte:02x}")
                    tick += 1
            elif isinstance(group, int):
                tick += group
            else:
                lines.append(group)
        result = subprocess.run(RUN, input="\n".join(lines) + "\n", capture_output=True, text=True,
                                encoding="utf-8", errors="replace", timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        return [json.loads(line) for line in result.stdout.splitlines()]

    def test_remote_and_local_password_both_emit_unlock_records(self):
        rows = self.run_input(packet(1), f"record {source(1)} 1 0", packet(3, count=43), f"record {source(2)} 1 0")
        records = [row for row in rows if "messages" in row]
        for row, method in zip(records, ("REMOTE", "LOCAL_PASSWORD")):
            event = next(message["body"] for message in row["messages"] if message["kind"] == 2)
            self.assertEqual(event["params"]["method"], method)
            self.assertNotIn("password", event["params"])
            if method == "LOCAL_PASSWORD":
                self.assertEqual(event["params"]["passwordIndex"], 7)
            else:
                self.assertNotIn("passwordIndex", event["params"])
        # 开锁记录来自锁控报告，不要求门磁已打开。
        self.assertTrue(all(not row["messages"][0]["body"]["payload"]["doorOpen"] for row in records))

    def test_dynamic_password_and_card_preserve_original_mapping(self):
        rows = self.run_input(packet(2, index=0), f"record {source(1)} 1 1",
                              packet(4), f"record {source(2)} 1 1")
        events = [row["messages"][-1]["body"]["params"] for row in rows if "messages" in row]
        self.assertEqual(events[0]["method"], "DYNAMIC_PASSWORD")
        self.assertEqual(events[0]["passwordIndex"], 0)
        self.assertEqual(events[1]["method"], "MF_CARD")
        self.assertEqual(events[1]["cardUid"], "001234AB")

    def test_idle_and_undefined_paths_do_not_invent_unlock_or_alarm(self):
        for path, occurred in ((1, 0), (0, 1), (5, 1), (15, 1)):
            row = self.run_input(packet(path, occurred), f"record {source(1)} 1 1")[-1]
            self.assertEqual(row, {"result": 0, "messages": []})

    def test_password_trial_and_abnormal_open_have_separate_facts(self):
        for path, kind, raw_type, notice in ((6, 4, 13, "passwordTrialNotice"),
                                             (7, 3, 15, "abnormalOpenNotice")):
            row = self.run_input(packet(path), f"record {source(1)} 1 1")[-1]
            event = next(message["body"] for message in row["messages"] if message["kind"] == kind)
            self.assertEqual(event["params"]["rawRecordType"], raw_type)
            self.assertNotIn("method", event["params"])
            self.assertNotIn("attemptCount", event["params"])
            self.assertEqual(row["messages"][0]["body"]["payload"][notice], 1)
        # 关门不会生成异常开门；试错报告不因门关而丢失，也不生成告警恢复。
        self.assertEqual(self.run_input(packet(7), f"record {source(1)} 1 0")[-1], {"result": 0, "messages": []})
        trial = self.run_input(packet(6), f"record {source(1)} 1 0")[-1]
        self.assertTrue(any(message["kind"] == 4 for message in trial["messages"]))

    def test_unknown_door_or_time_requires_retaining_input(self):
        self.assertEqual(self.run_input(packet(), f"record {source(1)} 0 0")[-1]["result"], -1)
        self.assertEqual(self.run_input(packet(utc=0), f"record {source(1)} 1 1")[-1]["result"], -3)

    def test_fragment_noise_and_two_complete_frames(self):
        raw = packet()
        rows = self.run_input(b"\x00\x55", raw[:9], raw[9:], packet(3, count=43))
        accepted = [row for row in rows if row["result"] == 1]
        self.assertEqual([(row["path"], row["count"]) for row in accepted], [(1, 42), (3, 43)])

    def test_corrupt_checksum_and_invalid_status_reject_without_new_fact(self):
        raw = packet()
        for invalid in (raw[:-1] + bytes([raw[-1] ^ 1]), packet(ble=2), packet(occurred=2)):
            rows = self.run_input(invalid, packet(3, count=43))
            self.assertTrue(any(row["result"] == -1 for row in rows))
            self.assertEqual(sum(row["result"] == 1 for row in rows), 1)
            self.assertEqual(rows[-1]["path"], 3)

    def test_direction_and_other_command_payload_not_treated_as_occurrence(self):
        for invalid in (packet(direction=2), packet(command=0xA2)):
            rows = self.run_input(invalid, packet(3))
            self.assertEqual(sum(row["result"] == 1 for row in rows), 1)
        embedded = packet()
        raw = struct.pack("<HBBH", 0xAA55, 1, 0x0E, len(embedded)) + embedded
        rows = self.run_input(raw + bytes([sum(raw) & 255]), packet(3))
        self.assertEqual(sum(row["result"] == 1 for row in rows), 1)

    def test_sample_gap_truncated_and_oversize_frames_resynchronize(self):
        raw = packet()
        rows = self.run_input(raw[:12], 51, raw[12:], packet(3))
        self.assertEqual(sum(row["result"] == 1 for row in rows), 1)
        rows = self.run_input(struct.pack("<HBBH", 0xAA55, 1, 1, 65535), packet())
        self.assertTrue(any(row["result"] == -1 for row in rows))
        self.assertEqual(rows[-1]["result"], 1)

    def test_only_path8_allows_observed_sta2_without_converting_it_to_record(self):
        rows = self.run_input(packet(8, occurred=2))
        accepted = [row for row in rows if row['result'] == 1]
        self.assertEqual(len(accepted), 1)
        self.assertEqual(accepted[0]['path'], 8)
        for path in (0, 1, 7, 9):
            rows = self.run_input(packet(path, occurred=2))
            self.assertFalse(any(row['result'] == 1 for row in rows))

    def test_same_explicit_source_replay_and_distinct_source_are_separate(self):
        rows = self.run_input(packet(3), f"record {source(1)} 1 1", f"record {source(1)} 1 1",
                              f"record {source(2)} 1 1")
        messages = [row for row in rows if "messages" in row]
        self.assertEqual([row["result"] for row in messages], [2, 0, 2])

    def test_full_u32_counter_is_not_network_message_count(self):
        for count in (0, 255, 65535, 4294967295):
            row = self.run_input(packet(3, count=count), f"record {source(1)} 1 1")[-1]
            self.assertEqual(row["messages"][-1]["body"]["params"]["unlockCount"], count)

    def diag(self, *groups):
        row = self.run_input(*groups, "diag")[-1]
        return row["diag"]

    def test_unknown_command_0c_is_classified_without_business_fact(self):
        diag = self.diag(frame(0x0C, b"\x01"))
        self.assertEqual(diag[10] & 0xffff, 1)          # 未知命令
        self.assertEqual(diag[10] >> 16, 0)             # 不是已知命令长度错误
        self.assertEqual(diag[0], 0)                    # 不产生有效业务帧
        self.assertEqual(diag[9] & 0xffff, 0)           # 校验和正确
        self.assertEqual(diag[14] & 0xff, 0x0C)
        self.assertEqual((diag[14] >> 8) & 0xffff, 1)
        self.assertEqual((diag[14] >> 24) & 1, 1)
        self.assertGreater(diag[15], 0)

    def test_unknown_command_bad_checksum_is_visible_and_not_accepted(self):
        good = frame(0x0C, b"\x01")
        diag = self.diag(good[:-1] + bytes([good[-1] ^ 1]))
        self.assertEqual(diag[10] & 0xffff, 1)
        self.assertEqual(diag[9] & 0xffff, 1)           # 校验错误
        self.assertEqual(diag[0], 0)
        self.assertEqual((diag[14] >> 24) & 1, 0)

    def test_embedded_heartbeat_inside_unknown_payload_is_skipped(self):
        diag = self.diag(frame(0x0C, packet(3, count=43)))
        self.assertEqual(diag[0], 0)                    # 不把载荷内55AA当有效帧
        self.assertEqual(diag[1], 0)
        self.assertEqual(diag[10] & 0xffff, 1)
        self.assertEqual((diag[14] >> 24) & 1, 1)       # 外层未知帧校验正确

    def test_direction_and_length_errors_are_separate_from_unknown(self):
        diag = self.diag(packet(direction=2), frame(1, bytes(10)))
        self.assertEqual(diag[9] >> 16, 1)              # 方向错误
        self.assertEqual(diag[10] >> 16, 1)             # 已知命令长度错误
        self.assertEqual(diag[10] & 0xffff, 0)
        self.assertEqual(diag[0], 0)

    def test_heartbeat_path_and_status_classification_keeps_raw_only(self):
        diag = self.diag(packet(8, occurred=1), packet(8, occurred=2),
                         packet(5, occurred=1), packet(9, occurred=1),
                         packet(1, occurred=2))
        self.assertEqual(diag[1], 5)
        self.assertEqual(diag[0], 5)
        self.assertEqual(diag[12] & 0xffff, 1)          # Path8 Sta1
        self.assertEqual(diag[12] >> 16, 1)             # Path8 Sta2
        self.assertEqual(diag[13] & 0xffff, 1)          # Path5
        self.assertEqual(diag[11] >> 16, 1)             # 未知Path9
        self.assertEqual(diag[11] & 0xffff, 1)          # 非Path8的Sta2状态错误
        self.assertEqual(diag[5], 1 | 2 << 4)           # 末次原始Path/Sta
        idle = self.diag(packet(0, occurred=0))
        self.assertEqual(idle[0], 1)
        self.assertEqual(idle[11], 0)                   # 已核实空闲Path0/Sta0不是未知

    def test_known_reply_frames_and_oversize_length_are_counted(self):
        diag = self.diag(frame(0xA2, b"\x00"), frame(9, b"\x00"), frame(10, b""))
        self.assertEqual(diag[7], 1)                    # A2
        self.assertEqual(diag[8], 0)
        self.assertEqual(diag[13] >> 16, 2)             # 09/0A
        self.assertEqual(diag[0], 3)
        self.assertEqual(diag[1], 0)
        oversize = self.diag(struct.pack("<HBBH", 0xAA55, 1, 1, 281))
        self.assertEqual(oversize[2], 1)
