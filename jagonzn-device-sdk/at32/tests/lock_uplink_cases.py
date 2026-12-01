"""编译实际C转换器，以独立JSON/MQTT断言验证；不连接平台或锁具。"""
import argparse
import datetime as dt
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import unittest

SDK = Path(__file__).resolve().parents[1]
UTC = int(dt.datetime(2026, 10, 10, 4, tzinfo=dt.timezone.utc).timestamp())
# 原CRC8表的独立查表实现，避免测试复写被测移位实现。
CRC_TABLE = bytes([
0,94,188,226,97,63,221,131,194,156,126,32,163,253,31,65,
157,195,33,127,252,162,64,30,95,1,227,189,62,96,130,220,
35,125,159,193,66,28,254,160,225,191,93,3,128,222,60,98,
190,224,2,92,223,129,99,61,124,34,192,158,29,67,161,255,
70,24,250,164,39,121,155,197,132,218,56,102,229,187,89,7,
219,133,103,57,186,228,6,88,25,71,165,251,120,38,196,154,
101,59,217,135,4,90,184,230,167,249,27,69,198,152,122,36,
248,166,68,26,153,199,37,123,58,100,134,216,91,5,231,185,
140,210,48,110,237,179,81,15,78,16,242,172,47,113,147,205,
17,79,173,243,112,46,204,146,211,141,111,49,178,236,14,80,
175,241,19,77,206,144,114,44,109,51,209,143,12,82,176,238,
50,108,142,208,83,13,239,177,240,174,76,18,145,207,45,115,
202,148,118,40,171,245,23,73,8,86,180,234,105,55,213,139,
87,9,235,181,54,104,138,212,149,203,41,119,244,170,72,22,
233,183,85,11,136,214,52,106,43,117,151,201,74,20,246,168,
116,42,200,150,21,75,169,247,182,232,10,84,215,137,107,53])

def source(n):
    return f"01a12400-0000-7000-8001-{n:012x}"

def record(kind, door=1, count=42, utc=UTC, ble=0, index=0, card=0):
    raw = struct.pack("<IIHBI", utc, count, kind << 1 | door | ble << 9, index, card)
    crc = 0
    for byte in raw:
        crc = CRC_TABLE[crc ^ byte]
    return (raw + bytes([crc])).hex()

def rec(n, kind, flags=0, **kwargs):
    return f"record {source(n)} {record(kind, **kwargs)} {flags}"

def sensor(n, door, utc=UTC):
    return f"sensor {source(n)} {utc} {door}"

def linux_path(path):
    value = path.resolve().as_posix()
    return f"/mnt/{value[0].lower()}{value[2:]}" if os.name == "nt" else value

class Cases(unittest.TestCase):
    def run_input(self, *commands, version="1.1.0"):
        completed = subprocess.run(RUN, input="\n".join([f"init {version}", *commands])+"\n",
                                   capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=20)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        rows = [json.loads(line) for line in completed.stdout.splitlines()]
        self.assertEqual(len(rows), len(commands)+1)
        self.assertEqual(rows[0]["result"], 0)
        for row in rows:
            self.assertEqual(len(row["messages"]), max(0, row["result"]))
            for msg in row["messages"]:
                body = msg["body"]
                keys = {"messageId", "modelVersion", "occurredAt", "payload"} if msg["kind"] == 0 else {
                    "messageId", "modelVersion", "occurredAt", "params"}
                self.assertEqual(set(body), keys)
                self.assertEqual(body['modelVersion'],version)
                self.assertEqual(body["messageId"][14], "7")
                wire = bytes.fromhex(msg["wire"])
                self.assertEqual(wire[0], 0x32)  # QoS1、非retained
                offset, length, shift = 1, 0, 0
                while True:
                    byte = wire[offset]; offset += 1
                    length |= (byte & 127) << shift; shift += 7
                    if not byte & 128: break
                self.assertEqual(len(wire)-offset, length)
                size = int.from_bytes(wire[offset:offset+2], "big"); offset += 2
                suffix = ["property/report", "event/doorChanged", "event/unlockRecord",
                          "event/abnormalOpen", "event/passwordTrialLimit", "event/tamperNotice"][msg["kind"]]
                self.assertEqual(wire[offset:offset+size].decode(),
                                 "tc/v1/host_project/jg_m01_test/up/"+suffix)
                offset += size
                self.assertEqual(wire[offset:offset+2], b"\x00\x0a")
                self.assertEqual(json.loads(wire[offset+2:]), body)
        EVIDENCE.append({"case": self.id().split(".")[-1], "rows": rows})
        return rows[1:]

    def test_tamper_notice_has_own_route_and_never_updates_door(self):
        first, notice = self.run_input(sensor(1,1), f"tamper {source(2)} {UTC} 4294967295", version='1.3.0')
        self.assertEqual(notice['result'], 2)
        self.assertEqual((notice['known'], notice['door']), (1,1))
        self.assertEqual(notice['messages'][0]['body']['payload'], {'tamperNotice':1})
        self.assertEqual(notice['messages'][1]['kind'], 5)
        self.assertEqual(notice['messages'][1]['body']['params'],
                         {'sourceRecordId':source(2), 'rawPath':8, 'rawState':1, 'unlockCount':4294967295})
        self.assertEqual(notice['messages'][1]['body']['occurredAt'],
                         dt.datetime.fromtimestamp(UTC, dt.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'))

    def test_tamper_invalid_time_and_identity_fail_without_partial_messages(self):
        for utc in (0, 1704067199, 4102444800):
            row = self.run_input(f"tamper {source(1)} {utc} 10")[-1]
            self.assertEqual(row['result'], -3)
            self.assertEqual(row['known'], 0)
        for mode in (1,2,3):
            row=self.run_input(f"mode {mode}",f"tamper {source(1)} {UTC} 10")[-1]
            self.assertLess(row['result'],0)
            self.assertEqual(row['messages'],[])

    def test_tamper_binary_identity_cache_replay_and_conflict_keep_door(self):
        rows = self.run_input(sensor(1,1), f"tamper {source(2)} {UTC} 10",
                              f"tamper {source(2)} {UTC} 10", f"tamper {source(2)} {UTC} 11")
        self.assertEqual([r['result'] for r in rows], [1,2,0,-4])
        self.assertTrue(all((r['known'],r['door'])==(1,1) for r in rows))

    def test_door_initial_change_repeat_and_unknown(self):
        a,b,c,d,e = self.run_input(sensor(1,0), sensor(2,1), sensor(2,1), sensor(3,1), sensor(4,0,0))
        self.assertEqual([r["result"] for r in (a,b,c,d,e)], [1,2,0,0,-3])
        self.assertEqual(a["messages"][0]["body"]["payload"], {"doorOpen": False})
        params = b["messages"][1]["body"]["params"]
        self.assertEqual(params, {"sourceRecordId":source(2), "doorOpen":True})

    def test_sensor_record_merge_both_orders(self):
        rows = self.run_input(sensor(1,0), sensor(2,1), rec(2,11), rec(2,11), sensor(2,1))
        self.assertEqual([r["result"] for r in rows], [1,2,2,0,0])
        self.assertEqual([m["kind"] for m in rows[2]["messages"]], [0,2])
        rows = self.run_input(sensor(1,0), rec(2,11), sensor(2,1))
        self.assertEqual([r["result"] for r in rows], [1,3,0])

    def test_unlock_methods_and_optional_values(self):
        rows = self.run_input(rec(1,10,1,index=0), rec(2,11,3,index=255,card=0x1234ab),
                              rec(3,12,2,card=0x1234ab), rec(4,14,1,index=255))
        events = [r["messages"][-1]["body"]["params"] for r in rows]
        self.assertEqual([e["method"] for e in events], ["DYNAMIC_PASSWORD","REMOTE","MF_CARD","LOCAL_PASSWORD"])
        self.assertEqual(events[0]["passwordIndex"], 0)
        self.assertNotIn("passwordIndex",events[1]); self.assertNotIn("cardUid",events[1])
        self.assertEqual(events[2]["cardUid"], "001234AB")
        self.assertEqual(events[3]["passwordIndex"], 255)

    def test_invalid_optional_fields_omitted(self):
        rows = self.run_input(rec(1,10,index=255), rec(2,12,card=0x1234ab))
        self.assertNotIn("passwordIndex",rows[0]["messages"][-1]["body"]["params"])
        self.assertNotIn("cardUid",rows[1]["messages"][-1]["body"]["params"])

    def test_counter_boundaries_reset_and_ble(self):
        counts = [0,255,65535,4294967295,0]
        rows = self.run_input(*(rec(i+1,1,count=c,ble=i%2) for i,c in enumerate(counts)))
        for i, row in enumerate(rows):
            self.assertEqual(row["result"],1)
            payload = row["messages"][0]["body"]["payload"]
            self.assertEqual(payload,{"doorOpen":True,"unlockCount":counts[i],"bleConnected":bool(i%2)})

    def test_alarm_occurrences_without_door_change(self):
        rows = self.run_input(sensor(1,1), rec(2,15), rec(3,13), rec(4,13,door=0))
        self.assertEqual([r["result"] for r in rows], [1,2,2,3])
        for row, key, kind in [(rows[1],"abnormalOpenNotice",3),(rows[2],"passwordTrialNotice",4),(rows[3],"passwordTrialNotice",4)]:
            self.assertEqual(row["messages"][0]["body"]["payload"][key],1)
            self.assertEqual(row["messages"][-1]["kind"],kind)
            self.assertNotIn("attemptCount",row["messages"][-1]["body"]["params"])

    def test_no_alarm_clear_or_false_unlock(self):
        rows = self.run_input(rec(1,15,door=0),rec(2,2,door=0),rec(3,1),rec(4,0),rec(5,5,ble=1))
        for row in rows:
            self.assertTrue(all(m["kind"] in (0,1) for m in row["messages"]))
            self.assertNotIn("abnormalOpenNotice",row["messages"][0]["body"]["payload"])
            self.assertNotIn("passwordTrialNotice",row["messages"][0]["body"]["payload"])

    def test_duplicate_vs_distinct_same_second_counter(self):
        rows = self.run_input(rec(1,13), rec(1,13), rec(2,13))
        self.assertEqual([r["result"] for r in rows], [2,0,2])
        ids = [m["body"]["messageId"] for r in rows for m in r["messages"]]
        self.assertEqual(len(ids),len(set(ids)))
        self.assertNotEqual(rows[0]["messages"][1]["body"]["params"]["sourceRecordId"],
                            rows[2]["messages"][1]["body"]["params"]["sourceRecordId"])

    def test_identity_conflict_is_not_silently_dropped(self):
        rows = self.run_input(rec(1,13), rec(1,13,count=43), rec(1,13,1), sensor(1,0), sensor(1,1,UTC+1))
        self.assertEqual([r["result"] for r in rows],[2,-4,-4,-4,-4])

    def test_crc_and_length_rejection_do_not_claim_source(self):
        raw = record(13)
        bad = raw[:-2] + f"{int(raw[-2:],16)^1:02x}"
        rows = self.run_input(f"record {source(1)} {bad} 0",f"record {source(1)} {raw[:-2]} 0",rec(1,13))
        self.assertEqual([r["result"] for r in rows],[-1,-1,2])

    def test_unknown_time_retained_by_caller_then_retried(self):
        rows = self.run_input(rec(1,13,utc=0),rec(1,13))
        self.assertEqual([r["result"] for r in rows],[-3,2])

    def test_late_record_keeps_time_without_door_regression(self):
        rows = self.run_input(sensor(1,1),rec(2,13,door=0,utc=UTC-3600))
        self.assertEqual(rows[1]["result"],2); self.assertEqual(rows[1]["door"],1)
        self.assertEqual(rows[1]["messages"][1]["body"]["occurredAt"],"2026-10-10T03:00:00Z")

    def test_utc_leap_and_u32_max(self):
        seconds = int(dt.datetime(2024,2,29,23,59,59,tzinfo=dt.timezone.utc).timestamp())
        rows = self.run_input(rec(1,13,utc=seconds),rec(2,13,utc=4294967295))
        self.assertEqual(rows[0]["messages"][0]["body"]["occurredAt"],"2024-02-29T23:59:59Z")
        self.assertEqual(rows[1]["messages"][0]["body"]["occurredAt"],"2106-02-07T06:28:15Z")

    def test_source_capacity_backpressure_preserves_duplicates(self):
        rows = self.run_input(*(rec(i,13) for i in range(1,10)),rec(1,13))
        self.assertEqual([r["result"] for r in rows],[2]*8+[-2,0])

    def test_id_callback_failure_atomic_state_and_invalid_uuid(self):
        for mode in (1,2):
            rows = self.run_input(f"mode {mode}",rec(1,13),"mode 0",rec(1,13))
            self.assertEqual(rows[1]["result"],-1); self.assertEqual(rows[1]["known"],0)
            self.assertEqual(rows[3]["result"],2)
        rows = self.run_input("mode 3",rec(1,13),"mode 0",rec(1,13))
        self.assertEqual(rows[1]["result"],-4); self.assertEqual(rows[1]["known"],0)
        self.assertEqual(rows[3]["result"],2)

    def test_invalid_inputs_and_version(self):
        rows = self.run_input("sensor invalid 1 1",sensor(1,2),rec(1,13,4))
        self.assertEqual([r["result"] for r in rows],[-1,-1,-1])
        for version in ('1','01.1.0','1.1.0\"','1.1.0-beta','65536.0.0','0.65536.0','0.0.65536'):
            run = subprocess.run(RUN,input=f"init {version}\n",capture_output=True,text=True,
                                 encoding='utf-8',errors='replace',timeout=20)
            self.assertEqual(json.loads(run.stdout)["result"],-1)
        rows = self.run_input(rec(1,13),version='65535.65535.65535')
        self.assertEqual(rows[0]['messages'][1]['body']['modelVersion'],
                         '65535.65535.65535')

if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--output',type=Path,required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True,exist_ok=True)
    exe = args.output / 'lock_uplink_host'
    prefix = ['wsl','--exec'] if os.name == 'nt' else []
    units = [SDK/'src/jagonzn_lock_uplink.c',SDK/'src/jagonzn_mqtt.c',SDK/'tests/lock_uplink_host.c']
    build = [*prefix,'gcc','-std=c99','-Wall','-Wextra','-Werror','-g','-O1',
             '-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie',
             '-I'+linux_path(SDK/'src'),*(linux_path(p) for p in units),'-o',linux_path(exe)]
    completed = subprocess.run(build,capture_output=True,text=True,encoding='utf-8',errors='replace',timeout=60)
    (args.output/'compile.log').write_text(completed.stdout+completed.stderr,encoding='utf-8')
    if completed.returncode: raise SystemExit(completed.stderr)
    RUN = [*prefix,linux_path(exe)]
    EVIDENCE = []
    result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(Cases))
    receipt = {'passed':result.wasSuccessful(),'tests':result.testsRun,'qualification':'L0/L1-host-only',
               'sanitizers':['AddressSanitizer','UndefinedBehaviorSanitizer'],
               'sources':{str(p.relative_to(SDK)):hashlib.sha256(p.read_bytes()).hexdigest() for p in units},
               'cases':EVIDENCE,'hardwareExecuted':False,'platformExecuted':False}
    (args.output/'uplink-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    raise SystemExit(0 if result.wasSuccessful() else 1)
