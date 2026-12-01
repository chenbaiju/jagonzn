"""C01专用宿主的实际模型/API派发/TLS回复；诊断无物理锁具及UART动作。"""
import argparse
import base64
from datetime import datetime, timezone
import json
from pathlib import Path
import socket
import subprocess
import sys
import time
import urllib.request
from platform_uplink_cases import Api, SDK, build, digest, linux_path, require, setup_model, uuid7


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ["session", "state-dir", "output", "bearssl", "cert", "key", "ca", "broker-credential"]:
        parser.add_argument("--"+name, type=Path, required=True)
    for name in ["project", "project-key", "bridge-bind", "allow-ip", "hostname"]:
        parser.add_argument("--"+name, required=True)
    parser.add_argument("--api-base", default="http://127.0.0.1:8081")
    parser.add_argument("--broker-port", type=int, default=1884)
    parser.add_argument("--type-key", default="jg_m01_command_lab")
    parser.add_argument("--device-key", default="jg_m01_command_host")
    args = parser.parse_args()
    for path in [args.output, args.state_dir]:
        require(subprocess.run(["git", "check-ignore", str(path.resolve())], capture_output=True).returncode == 0,
                "凭据和证据必须在忽略目录")
    args.output.mkdir(parents=True, exist_ok=False); args.state_dir.mkdir(parents=True, exist_ok=True)
    receipt = {"slice": "JG-M01-COMMAND-5a", "passed": False, "qualification": "Windows-WSL / local platform",
        "flashExecuted": False, "hardwareExecuted": False, "apiBase": args.api_base,
        "startedAt": datetime.now(timezone.utc).isoformat(), "commands": []}
    bridge = host = None
    try:
        executable, hashes = build(args)
        model_path = SDK / "models/jg_m01_uplink.json"
        command_path = SDK / "models/jg_m01_diagnostic.json"
        receipt["sourceSha256"] = {**hashes, str(model_path): digest(model_path),
            str(command_path): digest(command_path), str(Path(__file__)): digest(__file__),
            str(SDK / "tests/platform_uplink_cases.py"): digest(SDK / "tests/platform_uplink_cases.py")}
        api = Api(args.session, args.api_base)
        model = json.loads(model_path.read_text(encoding="utf-8"))
        model.update(json.loads(command_path.read_text(encoding="utf-8")))
        state = setup_model(api, args, model); receipt["identity"] = state
        base = f'/api/v1/projects/{args.project}/devices/{state["deviceId"]}'
        with socket.socket() as sock:
            sock.bind((args.bridge_bind, 0)); port = sock.getsockname()[1]
        bridge_log = (args.output / "bridge.log").open("w", encoding="utf-8")
        bridge = subprocess.Popen([sys.executable, str(SDK / "tools/local_tls_bridge.py"),
            "--bind", args.bridge_bind, "--allow-ip", args.allow_ip, "--port", str(port),
            "--cert", str(args.cert), "--key", str(args.key), "--broker-port", str(args.broker_port)],
            stdout=bridge_log, stderr=bridge_log)
        time.sleep(1); require(bridge.poll() is None, "本轮TLS入口启动失败")

        def launch(label, mode, lines):
            from local_ram_recovery import decrypt
            credential = decrypt(args.state_dir / "credential.dpapi")
            stdout = (args.output / (label+".jsonl")).open("w", encoding="utf-8")
            stderr = (args.output / (label+".log")).open("w", encoding="utf-8")
            process = subprocess.Popen(["wsl", "--exec", linux_path(executable), linux_path(args.ca),
                args.bridge_bind, str(port), args.hostname, args.project_key, args.device_key,
                state["clientId"], state["model"]["versionNumber"], mode], stdin=subprocess.PIPE,
                stdout=stdout, stderr=stderr)
            process.stdin.write((credential["plainSecret"]+"\n"+"".join(line+"\n" for line in lines)).encode())
            process.stdin.close(); credential.clear()
            return process, stdout, stderr

        def submit(label):
            key = "jg-m01-c01-"+uuid7()
            row = api.request(base+"/commands", "POST", {"commandKey":"readDoorState","input":{}},
                              {"Idempotency-Key":key})
            receipt["commands"].append({"case":label,"idempotencyKey":key,"accepted":row})
            return row

        def terminal(command):
            deadline = time.monotonic()+35
            while True:
                row = api.request(base+"/commands/"+command["id"])
                if row["status"] in {"SUCCEEDED","FAILED","TIMED_OUT","REJECTED"}:
                    return row
                require(time.monotonic() < deadline, "平台命令未到终态")
                time.sleep(0.3)

        sample_time = int(time.time())
        host, out, err = launch("01-known", "diagnostic-open", [f"sensor {uuid7()} {sample_time} 1"])
        since = datetime.fromtimestamp(sample_time, timezone.utc).isoformat().replace("+00:00", "Z")
        deadline = time.monotonic()+20
        while True:
            points = api.request(base+"/telemetry/property?propertyKey=doorOpen&from="+since+"&limit=10")
            if any(p["value"] is True for p in points["items"]): break
            require(host.poll() is None and time.monotonic() < deadline, "已知状态宿主未上线/采样未入库")
            time.sleep(0.3)
        opened = terminal(submit("known-open")); receipt["commands"][-1]["terminal"] = opened
        require(opened["status"] == "SUCCEEDED" and opened["output"] == {"doorOpen":True}, "开启门状态未正确回复")
        from local_ram_recovery import decrypt
        key = decrypt(args.broker_credential)
        access = api.request(base+"/access-config")
        require(access["protocol"] == "MQTT" and access["enabled"] and str(access["configVersion"]).isdigit(),
                "当前MQTT配置路由不完整")
        # ADR0194：管理API发布使用服务器设备/配置命名空间，不能发布裸wire Topic。
        payload = {"topic":f'tc/private/device/{state["deviceId"]}/{access["configVersion"]}/tc/v1/{args.project_key}/{args.device_key}/down/command/{opened["id"]}',
                   "payload":json.dumps({"targetDeviceKey":args.device_key,"commandKey":"readDoorState",
                                         "input":{},"attempt":2}),"qos":1,"retain":False}
        auth = base64.b64encode((key["api_key"]+":"+key["api_secret"]).encode()).decode()
        request = urllib.request.Request("http://127.0.0.1:18084/api/v5/publish", data=json.dumps(payload).encode(),
            headers={"Authorization":"Basic "+auth,"Content-Type":"application/json"})
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(request, timeout=10) as response:
            require(response.status in (200,202), "Broker未受理诊断重试")
        key.clear()
        receipt["retryRoute"] = {"deviceId":state["deviceId"],"configVersion":access["configVersion"],
                                  "internalTopic":payload["topic"],"brokerApi":"127.0.0.1:18084"}
        time.sleep(0.5)
        closed = terminal(submit("new-command-closed")); receipt["commands"][-1]["terminal"] = closed
        require(closed["status"] == "SUCCEEDED" and closed["output"] == {"doorOpen":False}, "新命令未读取当前关闭状态")
        require(host.wait(timeout=10) == 0, "诊断回复/精确重放未获得全部PUBACK")
        out.close(); err.close(); host = None
        reread = api.request(base+"/commands/"+opened["id"])
        require(reread == opened, "相同commandId重试改变原平台终态")
        receipt["preciseRetryTerminalUnchanged"] = reread
        unknown_time = int(time.time())
        host, out, err = launch("02-unknown", "diagnostic-unknown", [])
        since = datetime.fromtimestamp(unknown_time, timezone.utc).isoformat().replace("+00:00", "Z")
        deadline = time.monotonic()+20
        while True:
            points = api.request(base+"/telemetry/property?propertyKey=online&from="+since+"&limit=10")
            if any(p["value"] is True for p in points["items"]): break
            require(host.poll() is None and time.monotonic() < deadline, "未知状态宿主未上线/本轮online未入库")
            time.sleep(0.3)
        unknown = terminal(submit("state-unavailable")); receipt["commands"][-1]["terminal"] = unknown
        require(unknown["status"] == "FAILED" and unknown["failureCode"] == "STATE_UNAVAILABLE", "未知状态被伪造为成功")
        require(host.wait(timeout=10) == 0, "未知诊断回复未获得PUBACK")
        out.close(); err.close(); host = None
        receipt["passed"] = True
    except (ValueError, TypeError, OSError, subprocess.SubprocessError) as error:
        receipt["failureClass"] = type(error).__name__
        receipt["failure"] = str(error) if isinstance(error, ValueError) else "环境/工具失败，检查本轮日志"
    finally:
        if host is not None:
            # Windows WSL包装器退出不等价于Linux子进程退出；仅匹配本轮独有可执行路径。
            cleanup = "import os,pathlib,signal,sys; target=sys.argv[1]\nfor p in pathlib.Path('/proc').iterdir():\n if p.name.isdigit():\n  try:\n   if str((p/'exe').resolve())==target: os.kill(int(p.name),signal.SIGTERM)\n  except (OSError,RuntimeError): pass\n"
            subprocess.run(["wsl","--exec","python3","-c",cleanup,linux_path(executable)],
                           capture_output=True,timeout=10)
            host.wait(timeout=10); out.close(); err.close()
        if bridge is not None:
            bridge.terminate(); bridge.wait(timeout=10); bridge_log.close()
        receipt["ownedProcessesStopped"] = True
        (args.output / "platform-receipt.json").write_text(json.dumps(receipt, ensure_ascii=False, indent=2)+"\n",
                                                         encoding="utf-8")
    print(json.dumps({"passed":receipt["passed"],"failure":receipt.get("failure"),
                      "receipt":str(args.output/"platform-receipt.json")},ensure_ascii=False))
    return 0 if receipt["passed"] else 1


if __name__ == "__main__":
    sys.path.insert(0,str(SDK / "tools"))
    raise SystemExit(main())
