"""实际C01解析器/缓存/MQTT路由的有界反例；ASan/UBSan宿主资格。"""
import argparse
import json
from pathlib import Path
import subprocess
import unittest
from platform_uplink_cases import SDK, digest, linux_path


def request(index=1, body=None, device="device", project="project"):
    if body is None:
        body = {"targetDeviceKey": "device", "commandKey": "readDoorState", "input": {}, "attempt": 1}
    text = json.dumps(body, separators=(",", ":")) if isinstance(body, dict) else body
    return f'command tc/v1/{project}/{device}/down/command/01a12400-0000-7000-8001-{index:012x} {text}'


class Cases(unittest.TestCase):
    def run_lines(self, *lines):
        result = subprocess.run(["wsl", "--exec", linux_path(EXECUTABLE)], input="\n".join(lines)+"\n",
                                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        return [json.loads(line) for line in result.stdout.splitlines()]

    def test_open_closed_and_wire_correlation(self):
        rows = self.run_lines("state 1 1", request(), "state 1 0", request(2))
        self.assertEqual([r["body"]["output"] for r in rows], [{"doorOpen": True}, {"doorOpen": False}])
        packet = bytes.fromhex(rows[0]["packet"])
        self.assertEqual(packet[0], 0x32)
        offset = 1
        while packet[offset] & 128: offset += 1
        offset += 1
        length = int.from_bytes(packet[offset:offset+2], "big"); offset += 2
        self.assertEqual(packet[offset:offset+length].decode(),
                         "tc/v1/project/device/up/command/01a12400-0000-7000-8001-000000000001/reply")
        offset += length
        self.assertEqual(packet[offset:offset+2], b"\0*")
        self.assertEqual(json.loads(packet[offset+2:]), rows[0]["body"])

    def test_unknown_stays_original_failed_across_retry(self):
        retry = {"targetDeviceKey": "device", "commandKey": "readDoorState", "input": {}, "attempt": 9}
        rows = self.run_lines(request(), "state 1 1", request(body=retry))
        self.assertEqual(rows[0]["body"]["errorCode"], "STATE_UNAVAILABLE")
        self.assertEqual(rows[0]["body"], rows[1]["body"])

    def test_duplicate_preserves_first_sample_id_and_time(self):
        rows = self.run_lines("state 1 1", request(), "state 1 0", request())
        self.assertEqual(rows[0], rows[1])
        self.assertEqual(rows[1]["cached"], 1)

    def test_input_closed_and_unsupported_has_no_action(self):
        for input_value in ({"force": True}, [], None, 1):
            row = self.run_lines(request(body={"targetDeviceKey": "device", "commandKey": "readDoorState",
                                               "input": input_value}))[0]
            self.assertEqual(row["body"]["errorCode"], "INVALID_INPUT")
        row = self.run_lines(request(body={"targetDeviceKey": "device", "commandKey": "unlock", "input": {}}))[0]
        self.assertEqual(row["body"]["errorCode"], "UNSUPPORTED_COMMAND")

    def test_target_topic_attempt_and_duplicates_fail_before_cache(self):
        good = {"targetDeviceKey": "device", "commandKey": "readDoorState", "input": {}}
        lines = [request(device="foreign"), request(project="foreign"), request(body=dict(good, targetDeviceKey="foreign")),
                 request(body='{"targetDeviceKey":"device","targetDeviceKey":"foreign","commandKey":"readDoorState","input":{}}'),
                 request(body='{"targetDeviceKey":"device","commandKey":"readDoorState","input":{"x":1,"x":2}}'),
                 request(body=json.dumps(good)+" trailing")]
        lines += [request(body=dict(good, attempt=v)) for v in (0, -1, 1.5, 2147483648, True, "1")]
        for row in self.run_lines(*lines): self.assertEqual(row, {"result": -1, "cached": 0})

    def test_cache_full_and_conflicting_request_do_not_evict(self):
        conflict = {"targetDeviceKey": "device", "commandKey": "readDoorState", "input": {"force": True}}
        rows = self.run_lines("state 1 1", *(request(i) for i in range(1, 18)), request(body=conflict), request())
        self.assertEqual(rows[16], {"result": -2, "cached": 16})
        self.assertEqual(rows[17], {"result": -1, "cached": 16})
        self.assertEqual(rows[0]["body"], rows[18]["body"])

    def test_json_bounds_depth_and_missing_fields(self):
        body = {"targetDeviceKey": "device", "commandKey": "readDoorState", "input": {}}
        invalid = ['[]', '{', json.dumps(dict(body, extra=True)),
                   '{"targetDeviceKey":"device","commandKey":"readDoorState","input":' + '['*10+'0'+']'*10+'}',
                   json.dumps(dict(body, input={"x": "a"*512}))]
        invalid += [json.dumps({k: v for k, v in body.items() if k != missing}) for missing in body]
        for row in self.run_lines(*(request(body=b) for b in invalid)):
            self.assertEqual(row, {"result": -1, "cached": 0})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(); args.output.mkdir(parents=True, exist_ok=False)
    EXECUTABLE = args.output / "command_host"
    sources = [SDK / "src/jagonzn_command.c", SDK / "src/jagonzn_mqtt.c", SDK / "tests/command_host.c"]
    command = ["wsl", "--exec", "gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-O1",
        "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie", "-I"+linux_path(SDK / "src"),
        *(linux_path(p) for p in sources), "-o", linux_path(EXECUTABLE)]
    result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30)
    (args.output / "compile.log").write_text(result.stdout+result.stderr, encoding="utf-8")
    if result.returncode: raise SystemExit("C01编译失败，见compile.log")
    result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(Cases))
    receipt = {"passed": result.wasSuccessful(), "tests": result.testsRun, "flashExecuted": False,
        "qualification": "host converter/cache/MQTT vectors only", "sourceSha256":
        {str(p): digest(p) for p in [*sources, SDK / "src/jagonzn_command.h", SDK / "src/jagonzn_mqtt.h", Path(__file__)]}}
    (args.output / "command-receipt.json").write_text(json.dumps(receipt, indent=2)+"\n")
    raise SystemExit(0 if result.wasSuccessful() else 1)
