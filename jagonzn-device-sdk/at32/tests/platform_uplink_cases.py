"""JG-M01专用宿主设备的本机模型/TLS/历史验证；不连接探针或烧录。"""
from __future__ import annotations
import argparse
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import socket
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid

SDK = Path(__file__).resolve().parents[1]
EVENT_KEYS = {1: "doorChanged", 2: "unlockRecord", 3: "abnormalOpen", 4: "passwordTrialLimit", 5: "tamperNotice"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def protect(data):
    class DataBlob(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("data", ctypes.POINTER(ctypes.c_ubyte))]
    buffer = ctypes.create_string_buffer(data)
    source = DataBlob(len(data), ctypes.cast(buffer, ctypes.POINTER(ctypes.c_ubyte)))
    target = DataBlob()
    dll = ctypes.WinDLL("crypt32", use_last_error=True)
    dll.CryptProtectData.argtypes = [ctypes.POINTER(DataBlob), wintypes.LPCWSTR,
                                    ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                                    wintypes.DWORD, ctypes.POINTER(DataBlob)]
    dll.CryptProtectData.restype = wintypes.BOOL
    require(dll.CryptProtectData(ctypes.byref(source), "JG-M01 host test", None, None,
                                None, 1, ctypes.byref(target)), "DPAPI保护失败")
    try:
        return ctypes.string_at(target.data, target.size)
    finally:
        kernel = ctypes.WinDLL("kernel32")
        kernel.LocalFree.argtypes = [ctypes.c_void_p]
        kernel.LocalFree(target.data)


class ApiError(ValueError):
    def __init__(self, method, status, code):
        self.status, self.code = status, code
        super().__init__(f"本机API拒绝: {method} HTTP {status}, code={code}")


class Api:
    def __init__(self, session, base_url="http://127.0.0.1:8081", *, allow_owned_8080=False):
        require(re.fullmatch(r"http://127\.0\.0\.1:[0-9]{2,5}", base_url) is not None
                and (base_url != "http://127.0.0.1:8080" or allow_owned_8080),
                "测试API必须指向本机；8080须明确授权本轮拥有的后端")
        self.base_url = base_url
        from local_ram_recovery import decrypt
        self.path = session
        self.session = decrypt(session)
        self.opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        self.next_request = 0.0

    def request(self, path, method="GET", body=None, headers=None):
        # 新测试租户FREE为60请求/分钟，按正常额度节流；不重试不确定的写请求。
        time.sleep(max(0.0, self.next_request - time.monotonic()))
        self.next_request = time.monotonic() + 1.1
        expires = datetime.fromisoformat(self.session["expiresAt"].replace("Z", "+00:00"))
        if expires.timestamp() < time.time() + 60:
            request = urllib.request.Request(self.base_url + "/api/v1/auth/refresh",
                                            data=b"", method="POST",
                                            headers={"Cookie": self.session.get("cookie", "")})
            with self.opener.open(request, timeout=10) as response:
                self.session = json.load(response)
                self.session["cookie"] = "; ".join(
                    value.split(";", 1)[0] for value in response.headers.get_all("Set-Cookie", []))
            self.path.write_bytes(protect(json.dumps(self.session).encode()))
        request = urllib.request.Request(self.base_url + path, method=method,
                                         data=None if body is None else json.dumps(body).encode(),
                                         headers={"Authorization": "Bearer " + self.session["accessToken"],
                                                  "Content-Type": "application/json", **(headers or {})})
        try:
            with self.opener.open(request, timeout=10) as response:
                raw = response.read()
                return json.loads(raw) if raw else None
        except urllib.error.HTTPError as error:
            # 不输出服务端正文、请求报文或认证材料。
            try:
                code = json.loads(error.read()).get("code")
            except (ValueError, AttributeError):
                code = None
            raise ApiError(method, error.code, code) from None


def matches(actual, expected):
    if isinstance(expected, dict):
        return isinstance(actual, dict) and all(matches(actual.get(k), v) for k, v in expected.items())
    if isinstance(expected, list):
        return isinstance(actual, list) and len(actual) == len(expected) and all(
            matches(a, b) for a, b in zip(actual, expected))
    return type(actual) is type(expected) and actual == expected if isinstance(expected, bool) else actual == expected


def point_value(value):
    # 平台NUMBER历史公开为double；32位计数在此范围精确，不以JSON文本尺度比较。
    if type(value) is bool:
        return ("SWITCH", value)
    require(type(value) in (int, float), "属性历史不是声明的标量类型")
    return ("NUMBER", value)


def setup_model(api, args, model):
    base = f"/api/v1/projects/{args.project}"
    state_path = args.state_dir / "identity.json"
    if state_path.exists():
        state = json.loads(state_path.read_text(encoding="utf-8"))
        require(state["projectId"] == args.project and state["projectKey"] == args.project_key
                and state["deviceKey"] == args.device_key
                and state["typeKey"] == args.type_key, "拒绝复用其他测试身份")
    else:
        existing = api.request(base + "/device-types")
        require(not any(row["typeKey"] == args.type_key for row in existing), "同名类型已存在但缺少回执")
        state = {"projectId": args.project, "projectKey": args.project_key,
                 "typeKey": args.type_key, "deviceKey": args.device_key, "clientId": args.device_key}

    def save():
        state_path.write_text(json.dumps(state, indent=2) + "\n", encoding="utf-8")

    if "typeId" not in state:
        row = api.request(base + "/device-types", "POST", {
            "typeKey": args.type_key, "name": "JG-M01上行宿主验证", "deviceKind": "DIRECT",
            "payloadProtocol": "STANDARD", "networkType": "ETHERNET"})
        state["typeId"] = row["id"]; save()
    type_base = base + f'/device-types/{state["typeId"]}'
    current_type = api.request(type_base)
    collections = [("properties", "propertyKey"), ("events", "eventKey")]
    if "commands" in model:
        collections.append(("commands", "commandKey"))
    for collection, key in collections:
        existing = {row[key]: row for row in api.request(type_base + "/" + collection)}
        require(set(existing) <= {row[key] for row in model[collection]}, "测试类型含未声明定义")
        for definition in model[collection]:
            if definition[key] not in existing:
                require(current_type["status"] == "DRAFT", "已发布模型缺定义，拒绝修改")
                api.request(type_base + "/" + collection, "POST", definition)
            else:
                observed, declared = dict(existing[definition[key]]), dict(definition)
                for field in ("inputSchema", "outputSchema"):
                    if field in declared:
                        actual_schema = json.loads(observed.pop(field))
                        expected_schema = json.loads(declared.pop(field))
                        require(matches(actual_schema, expected_schema) and matches(expected_schema, actual_schema),
                                "现有Schema结构与候选不一致")
                require(matches(observed, declared), "现有定义与候选不一致")
    if current_type["status"] == "DRAFT":
        api.request(type_base + "/publish", "POST", {})
    version = api.request(type_base + "/thing-model-versions/latest")
    state["model"] = version; save()
    if "deviceId" not in state:
        row = api.request(base + "/devices", "POST", {
            "deviceTypeId": state["typeId"], "deviceKey": args.device_key,
            "name": "JG-M01上行宿主测试", "description": "合成记录；独立身份，不连接实物锁",
            "location": "本机WSL宿主"})
        state["deviceId"] = row["id"]; save()
    device = api.request(base + f'/devices/{state["deviceId"]}')
    require(device["deviceTypeId"] == state["typeId"] and device["deviceKey"] == args.device_key,
            "设备模型/身份不匹配")
    credential_path = args.state_dir / "credential.dpapi"
    if "credentialId" not in state:
        require(not credential_path.exists(), "凭据回执缺失，拒绝自动轮换")
        credential = api.request(base + f'/devices/{state["deviceId"]}/credentials', "POST", {})
        credential_path.write_bytes(protect(json.dumps(credential).encode()))
        state["credentialId"] = credential["id"]; save()
    return state


def uuid7():
    value = int.from_bytes(os.urandom(16), "big")
    value = (value & ((1 << 80) - 1)) | int(time.time() * 1000) << 80
    value = (value & ~(15 << 76)) | 7 << 76
    value = (value & ~(3 << 62)) | 2 << 62
    return str(uuid.UUID(int=value))


def inputs():
    # 独立CRC查表，与原记录的板端编码一致；合成卡号，不含真实用户材料。
    from lock_uplink_cases import CRC_TABLE
    utc = int(time.time()) - 60
    lines = [f"sensor {uuid7()} {utc} 0"]
    for index, (kind, door, count, flags, password, card) in enumerate([
        (11, 1, 42, 0, 0, 0), (10, 1, 255, 1, 0, 0),
        (12, 1, 4294967295, 2, 0, 0x1234AB), (14, 0, 0, 1, 255, 0),
        (15, 1, 42, 0, 0, 0), (13, 1, 42, 0, 0, 0), (13, 1, 42, 0, 0, 0)
    ]):
        second = utc + min(index + 1, 6)  # 两个不同来源的密码试错同秒同计数。
        raw = struct.pack("<IIHBI", second, count, kind << 1 | door | (index % 2) << 9,
                          password, card)
        crc = 0
        for byte in raw:
            crc = CRC_TABLE[crc ^ byte]
        lines.append(f"record {uuid7()} {(raw + bytes([crc])).hex()} {flags}")
    return lines


def linux_path(path):
    value = Path(path).resolve().as_posix()
    return f"/mnt/{value[0].lower()}{value[2:]}"


def build(args):
    lock = json.loads((SDK / "dependencies.lock.json").read_text())
    version = subprocess.run(["git", "-C", str(args.bearssl), "rev-parse", "HEAD"],
                             capture_output=True, text=True, check=True).stdout.strip()
    require(version == lock["bearssl"]["commit"], "BearSSL提交与锁文件不一致")
    library = args.bearssl / "build/libbearssl.a"
    require(library.is_file(), "缺少固定BearSSL宿主库；先按工程说明构建")
    source = args.bearssl / "src/rand/sysrng.c"
    system_random = args.output / "sysrng_nohost.o"
    include = "-I" + linux_path(args.bearssl / "inc")
    common = ["wsl", "--exec", "gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-O1"]
    commands = [[*common, include, "-I" + linux_path(args.bearssl / "src"),
                 "-DBR_RDRAND=0", "-DBR_USE_GETENTROPY=0",
                 "-DBR_USE_URANDOM=0", "-DBR_USE_WIN32_RAND=0", "-c", linux_path(source),
                 "-o", linux_path(system_random)]]
    units = [SDK / "src" / (name + ".c") for name in [
        "jagonzn_client", "jagonzn_lock_uplink", "jagonzn_mqtt", "jagonzn_bearssl_profile", "jagonzn_command", "jagonzn_format"]]
    units.append(SDK / "tests/platform_uplink_host.c")
    executable = args.output / "platform_uplink_host"
    commands.append([*common, "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-no-pie",
                     include, "-I" + linux_path(SDK / "src"), *(linux_path(p) for p in units),
                     linux_path(system_random), linux_path(library), "-o", linux_path(executable)])
    for index, command in enumerate(commands):
        result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8",
                                errors="replace", timeout=60)
        (args.output / f"compile-{index}.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        require(result.returncode == 0, f"宿主编译失败，见compile-{index}.log")
    headers = list((SDK / "src").glob("*.h"))
    return executable, {str(p): digest(p) for p in [*units, *headers, source, library, executable]}


def verify(api, state, messages, observation=None):
    base = f'/api/v1/projects/{state["projectId"]}/devices/{state["deviceId"]}'
    expected_events = {m["body"]["messageId"]: m for m in messages if m["kind"]}
    properties = [m["body"] for m in messages if not m["kind"]]
    start = min(m["body"]["occurredAt"] for m in messages)
    deadline = time.monotonic() + 90
    while True:
        page = api.request(base + "/events?" + urllib.parse.urlencode({"from": start, "limit": 100}))
        require(page["nextCursor"] is None, "专用设备历史超出单页，拒绝不完整判定")
        ids = [row["messageId"] for row in page["items"]]
        require(len(ids) == len(set(ids)), "事件重放产生重复历史")
        histories = {key: api.request(base + "/telemetry/property?" + urllib.parse.urlencode(
            {"propertyKey": key, "from": start, "limit": 100})) for key in
            {key for body in properties for key in body["payload"]}}
        if observation is not None:
            observation.update(eventHistory=page, propertyHistory=histories)
        counts = all(len(histories[key]["items"]) == sum(key in body["payload"] for body in properties)
                     for key in histories)
        if set(ids) == set(expected_events) and counts:
            break
        require(time.monotonic() < deadline, "平台历史未满足预期；PUBACK不能代替入库")
        time.sleep(0.5)
    for row in page["items"]:
        message = expected_events[row["messageId"]]
        require(row["eventKey"] == EVENT_KEYS[message["kind"]] and
                row["modelVersion"] == state["model"]["versionNumber"] and
                row["thingModelVersionId"] == state["model"]["id"] and
                row["eligibility"] == "CURRENT" and
                set(row["params"]) == set(message["body"]["params"]) and
                matches(row["params"], message["body"]["params"]) and
                row["occurredAt"] == message["body"]["occurredAt"] and
                row["level"] == ("INFO" if message["kind"] < 3 else "WARNING"), "事件解释不一致")
        require(api.request(base + "/events/" + row["messageId"]) == row, "事件详情与列表不一致")
    for key, history in histories.items():
        require(history["nextCursor"] is None, "属性历史不完整")
        expected = sorted((body["occurredAt"], point_value(body["payload"][key]))
                          for body in properties if key in body["payload"])
        actual = sorted((row["ts"], point_value(row["value"])) for row in history["items"])
        require(actual == expected, "属性时间/数值/重放结果不一致")
        require(all(row["thingModelVersionId"] == state["model"]["id"] and
                    row["modelVersion"] == state["model"]["versionNumber"] and
                    row["dataType"] == point_value(row["value"])[0]
                    for row in history["items"]), "属性类型/绑定版本不一致")
    shadow = api.request(base + "/shadow")
    latest = {}
    # 当前影子按设备发生时间推进；晚到旧消息仍有历史，不回退影子。
    for body in sorted(properties, key=lambda item: item["occurredAt"]):
        latest.update(body["payload"])
    # 新设备仅有事件时尚无属性影子；不能因此把已入库事件误判为失败。
    require(shadow["reported"] is not None or not properties, "属性已上报但当前影子为空")
    reported = {} if shadow["reported"] is None else json.loads(shadow["reported"])
    require(matches(reported, latest), "当前影子与最后有效采样不一致")
    return {"eventHistory": page, "propertyHistory": histories, "shadow": shadow,
            "eventDetailsMatched": len(expected_events), "preciseReplayAddedNoHistory": True}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ["session", "state-dir", "output", "bearssl", "cert", "key", "ca"]:
        parser.add_argument("--" + name, type=Path, required=True)
    for name in ["project", "project-key", "bridge-bind", "allow-ip", "hostname"]:
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--type-key", default="jg_m01_uplink_lab")
    parser.add_argument("--device-key", default="jg_m01_uplink_host")
    parser.add_argument("--api-base", default="http://127.0.0.1:8081")
    parser.add_argument("--broker-port", type=int, default=1884)
    parser.add_argument("--full-model", action="store_true", help="登记整机全部命令定义；本入口只验证上行链路")
    args = parser.parse_args()
    require(os.name == "nt", "当前入口要求Windows DPAPI和WSL GCC")
    require(ipaddress.ip_address(args.bridge_bind).is_private and
            not ipaddress.ip_address(args.bridge_bind).is_unspecified, "仅指定本机私网地址")
    require(ipaddress.ip_address(args.allow_ip).is_private, "仅允许指定本机WSL来源")
    for value in [args.project_key, args.type_key, args.device_key]:
        require(re.fullmatch(r"[A-Za-z0-9_-]{1,64}", value), "非法身份键")
    for path in [args.output, args.state_dir]:
        ignored = subprocess.run(["git", "check-ignore", str(path.resolve())], capture_output=True)
        require(ignored.returncode == 0, "证据和DPAPI材料必须位于忽略目录")
    args.output.mkdir(parents=True, exist_ok=False)
    args.state_dir.mkdir(parents=True, exist_ok=True)
    receipt = {"slice": "JG-M01-UPLINK-5b", "qualification": "Windows-WSL host / local platform",
               "passed": False, "hardwareExecuted": False, "flashExecuted": False,
               "startedAt": datetime.now(timezone.utc).isoformat()}
    bridge = None
    try:
        executable, hashes = build(args)
        model_path = SDK / "models/jg_m01_uplink.json"
        receipt["sourceSha256"] = {**hashes, str(model_path): digest(model_path),
                                    str(Path(__file__)): digest(__file__)}
        api = Api(args.session, args.api_base)
        quota = api.request(f"/api/v1/projects/{args.project}/quota")
        for metric in quota["project"]["dailyMetrics"]:
            if metric["metric"] in {"UPLINK_MESSAGE", "UPLINK_BYTES"}:
                require(metric["status"] == "NORMAL", "上行额度不具备启动资格")
        receipt["quotaBefore"] = quota
        model = json.loads(model_path.read_text(encoding="utf-8"))
        if args.full_model:
            full_model_path = SDK / "models/jg_m01_full_commands.json"
            model.update(json.loads(full_model_path.read_text(encoding="utf-8")))
            receipt["sourceSha256"][str(full_model_path)] = digest(full_model_path)
            receipt["commandExecutionQualified"] = False
        state = setup_model(api, args, model)
        receipt["identity"] = state
        # 只创建本轮私网来源白名单入口；结束时只停止本轮进程。
        with socket.socket() as sock:
            sock.bind((args.bridge_bind, 0)); port = sock.getsockname()[1]
        with (args.output / "bridge.log").open("w", encoding="utf-8") as log:
            bridge = subprocess.Popen([sys.executable, str(SDK / "tools/local_tls_bridge.py"),
                "--bind", args.bridge_bind, "--allow-ip", args.allow_ip, "--port", str(port),
                "--cert", str(args.cert), "--key", str(args.key), "--broker-port", str(args.broker_port)], stdout=log, stderr=log)
            deadline = time.monotonic() + 5
            while True:
                require(bridge.poll() is None, "本轮TLS入口未启动")
                try:
                    with socket.create_connection((args.bridge_bind, port), timeout=0.2):
                        break
                except OSError:
                    require(time.monotonic() < deadline, "本轮TLS入口未就绪")
                    time.sleep(0.1)
            from local_ram_recovery import decrypt
            credential = decrypt(args.state_dir / "credential.dpapi")
            commands = inputs()
            receipt["syntheticInputs"] = commands
            run = subprocess.run(["wsl", "--exec", linux_path(executable), linux_path(args.ca),
                args.bridge_bind, str(port), args.hostname, args.project_key, args.device_key,
                state["clientId"], state["model"]["versionNumber"]],
                input=credential["plainSecret"] + "\n" + "\n".join(commands) + "\n",
                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60)
            credential.clear()
            (args.output / "host-stdout.jsonl").write_text(run.stdout, encoding="utf-8")
            (args.output / "host-stderr.log").write_text(run.stderr, encoding="utf-8")
            require(run.returncode == 0, "实际TLS客户端失败；见宿主日志")
            rows = [json.loads(line) for line in run.stdout.splitlines()]
            messages, summary = rows[:-1], rows[-1]
            require(summary["acked"] == len(messages)*2, "未确认全部首次/精确重放消息")
            receipt["transport"] = summary
            receipt["apiObservation"] = {}
            receipt.update(verify(api, state, messages, receipt["apiObservation"]))
            del receipt["apiObservation"]
            receipt["passed"] = True
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        receipt["failureClass"] = type(error).__name__
        receipt["failure"] = str(error) if isinstance(error, ValueError) else "环境/工具失败，检查本轮日志"
    finally:
        if bridge is not None:
            bridge.terminate()
            bridge.wait(timeout=10)
            receipt["ownedBridgeStopped"] = True
        (args.output / "platform-receipt.json").write_text(json.dumps(receipt, ensure_ascii=False, indent=2)
                                                         + "\n", encoding="utf-8")
    print(json.dumps({"passed": receipt["passed"], "receipt": str(args.output / "platform-receipt.json"),
                      "failure": receipt.get("failure")}, ensure_ascii=False))
    return 0 if receipt["passed"] else 1


if __name__ == "__main__":
    sys.path.insert(0, str(SDK / "tools"))
    raise SystemExit(main())
