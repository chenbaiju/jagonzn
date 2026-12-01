"""F7-A本机告警闭环：实际C转换/TLS上行与API判读，专用设备无通知受众。"""
import argparse
from datetime import datetime, timezone
import ipaddress
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import time
import urllib.parse
import uuid

from platform_uplink_cases import Api, ApiError, SDK, build, digest, inputs, linux_path, require, setup_model, verify


def alarm_page(api, state):
    page = api.request(f'/api/v1/projects/{state["projectId"]}/alarms?limit=100')
    require(page["nextCursor"] is None, "告警分页不完整，拒绝判定")
    return [row for row in page["items"] if row["deviceId"] == state["deviceId"]]


def wait_alarms(api, state, count):
    deadline = time.monotonic() + 30
    while True:
        rows = alarm_page(api, state)
        if len(rows) == count:
            return rows
        require(len(rows) < count and time.monotonic() < deadline, "实例数不符合预期")
        time.sleep(0.3)


def lifecycle_matches(row, condition, ack, reason=None):
    return row["conditionState"] == condition and row["ackState"] == ack and row["clearReason"] == reason


def lifecycle_events(api, base, row):
    page = api.request(base + f'/alarms/{row["id"]}/events?limit=100')
    require(page["nextCursor"] is None, "生命周期历史不完整")
    return page["items"]


def ensure_no_outbound(api, args, state):
    # API关闭明确来自NOT_ENABLED业务码，不能把连接失败当作关闭。
    try:
        api.request(f'/api/v1/projects/{args.project}/webhooks?limit=100')
    except ApiError as error:
        require(error.status == 503 and error.code == 80002, "公开Webhook边界未确认")
    else:
        raise ValueError("公开Webhook已启用；本入口尚未提供订阅过滤判读")
    device_id = str(uuid.UUID(state["deviceId"]))
    project_id = str(uuid.UUID(args.project))
    metadata = json.loads(subprocess.check_output(["docker", "inspect", args.postgres], text=True))[0]
    environment = dict(value.split("=", 1) for value in metadata["Config"]["Env"])
    database = args.database or environment["POSTGRES_DB"]
    result = subprocess.run(["docker", "exec", args.postgres, "psql", "-U", environment["POSTGRES_USER"],
        "-d", database, "-At", "-c", "select (select count(*) from dev_device where id='"
        + device_id + "') || ':' || (select count(*) from app_user_device where project_id='"
        + project_id + "' and device_id='" + device_id + "' and status='ACTIVE');"],
        capture_output=True, text=True, timeout=15)
    require(result.returncode == 0 and result.stdout.strip() == "1:0", "数据库身份/PUSH受众未核验")
    return {"webhookDisabledCode": 80002, "activeAppDeviceRelations": 0,
            "databaseReadOnly": True, "postgresContainer": args.postgres, "database": database}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ["session", "state-dir", "output", "bearssl", "cert", "key", "ca"]:
        parser.add_argument("--" + name, type=Path, required=True)
    for name in ["project", "project-key", "bridge-bind", "allow-ip", "hostname"]:
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--api-base", default="http://127.0.0.1:8081")
    parser.add_argument("--postgres", default="tc-postgres")
    parser.add_argument("--database", help="只读核验的后端实际数据库；省略时用容器POSTGRES_DB")
    parser.add_argument("--broker-port", type=int, default=1884)
    parser.add_argument("--type-key", default="jg_m01_alarm_lab")
    parser.add_argument("--device-key", default="jg_m01_alarm_host")
    args = parser.parse_args()
    require(os.name == "nt", "入口要求Windows DPAPI和WSL")
    require(all(ipaddress.ip_address(value).is_private and not ipaddress.ip_address(value).is_unspecified
                for value in [args.bridge_bind, args.allow_ip]), "仅本机私网/指定来源")
    for path in [args.output, args.state_dir]:
        require(subprocess.run(["git", "check-ignore", str(path.resolve())],
                              capture_output=True).returncode == 0, "材料必须在忽略目录")
    args.output.mkdir(parents=True, exist_ok=False)
    args.state_dir.mkdir(parents=True, exist_ok=True)
    receipt = {"slice": "JG-M01-ALARM-5c", "passed": False, "apiBase": args.api_base,
        "qualification": "Windows-WSL host / local runtime", "hardwareExecuted": False,
        "flashExecuted": False, "startedAt": datetime.now(timezone.utc).isoformat(), "phases": []}
    bridge = None
    try:
        executable, hashes = build(args)
        receipt["sourceSha256"] = {**hashes, str(Path(__file__)): digest(__file__),
                                  str(SDK / "tests/platform_uplink_cases.py"): digest(SDK / "tests/platform_uplink_cases.py")}
        api = Api(args.session, args.api_base)
        model_path = SDK / "models/jg_m01_uplink.json"
        receipt["sourceSha256"][str(model_path)] = digest(model_path)
        receipt["quotaBefore"] = api.request(f"/api/v1/projects/{args.project}/quota")
        state = setup_model(api, args, json.loads(model_path.read_text(encoding="utf-8")))
        receipt["identity"] = state
        receipt["outboundBoundary"] = ensure_no_outbound(api, args, state)
        base = f'/api/v1/projects/{args.project}'
        device_base = base + f'/devices/{state["deviceId"]}'
        rule_path = args.state_dir / "rules.json"
        rules = json.loads(rule_path.read_text()) if rule_path.exists() else {}
        for key, alarm_type in [("abnormalOpenNotice", "JG_M01_ABNORMAL_OPEN"),
                                ("passwordTrialNotice", "JG_M01_PASSWORD_TRIAL_LIMIT")]:
            expected = {"name": alarm_type + "_" + args.device_key, "alarmType": alarm_type, "deviceId": state["deviceId"],
                "propertyKey": key, "triggerOperator": "EQ", "triggerThreshold": 1,
                "triggerDurationSeconds": 0, "clearOperator": "EQ", "clearThreshold": 0,
                "clearDurationSeconds": 0, "severity": "WARNING", "enabled": True}
            if key not in rules:
                rules[key] = api.request(base + "/alarm-rules", "POST", expected)["id"]
                rule_path.write_text(json.dumps(rules, indent=2) + "\n")
            actual = api.request(base + "/alarm-rules/" + rules[key])
            require(all(actual[k] == v for k, v in expected.items()), "规则不符合F7-A冻结")
            require(api.request(base + f'/alarm-rules/{rules[key]}/notification-bindings') == [],
                    "专用规则存在外部通知绑定")
        receipt["rules"] = rules
        require(not alarm_page(api, state), "该测试身份已有实例；重跑请使用新身份")
        with socket.socket() as sock:
            sock.bind((args.bridge_bind, 0)); port = sock.getsockname()[1]
        log = (args.output / "bridge.log").open("w", encoding="utf-8")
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
                require(time.monotonic() < deadline, "TLS入口未就绪")
                time.sleep(0.1)

        def host(label, lines, mode="once"):
            from local_ram_recovery import decrypt
            credential = decrypt(args.state_dir / "credential.dpapi")
            run = subprocess.run(["wsl", "--exec", linux_path(executable), linux_path(args.ca),
                args.bridge_bind, str(port), args.hostname, args.project_key, args.device_key,
                state["clientId"], state["model"]["versionNumber"], mode],
                input=credential["plainSecret"] + "\n" + "\n".join(lines) + "\n",
                capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=45)
            credential.clear()
            (args.output / (label + ".jsonl")).write_text(run.stdout, encoding="utf-8")
            (args.output / (label + ".log")).write_text(run.stderr, encoding="utf-8")
            require(run.returncode == 0, "实际C宿主失败：" + label)
            rows = [json.loads(line) for line in run.stdout.splitlines()]
            if mode != "emit":
                require(rows[-1]["acked"] == len(lines), "本阶段PUBACK不完整")
            return rows[:-1]

        def send(label, messages):
            return host(label, [f'message {m["kind"]} ' + json.dumps(m["body"], separators=(",", ":"))
                                for m in messages])

        first = host("01-converter", inputs(), "emit")
        second = host("02-new-converter", inputs(), "emit")
        notices = [m for m in first if m["kind"] == 0 and
                   any(k in m["body"]["payload"] for k in rules)]
        new_abnormal = next(m for m in second if m["kind"] == 0 and
                            "abnormalOpenNotice" in m["body"]["payload"])
        warning_events = [m for m in first if m["kind"] in (3, 4)]
        send("03-events-only", warning_events)
        deadline = time.monotonic() + 30
        while True:
            events = api.request(device_base + "/events?limit=100")
            if {e["messageId"] for e in events["items"]} == {m["body"]["messageId"] for m in warning_events}:
                break
            require(time.monotonic() < deadline, "事件未实际入库")
            time.sleep(0.3)
        require(not alarm_page(api, state), "事件上报产生告警副作用")
        receipt["phases"].append({"name": "events-only", "eventHistory": events, "alarmCount": 0})
        send("04-first-notices", notices[:2])
        initial = wait_alarms(api, state, 2)
        require(all(lifecycle_matches(r, "ACTIVE", "UNACKNOWLEDGED") and r["severity"] == "WARNING"
                    and r["ruleId"] in rules.values() for r in initial), "首次实例不符合冻结")
        receipt["phases"].append({"name": "first-activation", "instances": initial})
        send("05-active-new-and-replay", [new_abnormal, notices[2], *notices[:2]])
        # 等待遥测历史屏障，避免只凭PUBACK观察尚未处理的告警。
        expected_counts = {"abnormalOpenNotice": 2, "passwordTrialNotice": 2}

        def history_barrier():
            deadline = time.monotonic() + 30
            while True:
                pages = {k: api.request(device_base + "/telemetry/property?" +
                         urllib.parse.urlencode({"propertyKey": k, "limit": 100})) for k in rules}
                if all(len(pages[k]["items"]) == expected_counts[k] for k in rules):
                    return pages
                require(time.monotonic() < deadline, "通知属性历史不符合精确重放幂等")
                time.sleep(0.3)

        active_history = history_barrier()
        merged = wait_alarms(api, state, 2)
        require({r["id"] for r in merged} == {r["id"] for r in initial}, "活动实例未合并")
        for row in merged:
            types = [e["eventType"] for e in lifecycle_events(api, base, row)]
            require(types.count("ACTIVATED") == 1 and types.count("PENDING") == 1,
                    "新发生/精确重放重复激活")
        normal = [m for m in second if m["kind"] == 0 and
                  not any(k in m["body"]["payload"] for k in rules)]
        send("06-door-and-client-restart", normal)
        require(all(lifecycle_matches(r, "ACTIVE", "UNACKNOWLEDGED") for r in wait_alarms(api, state, 2)),
                "普通门变化或宿主重连误解除")
        receipt["phases"].append({"name": "active-merge-replay-door-restart", "instances": merged,
                                   "propertyHistory": active_history})
        cleared = []
        for row in merged:
            path = base + f'/alarms/{row["id"]}'
            if row["alarmType"] == "JG_M01_ABNORMAL_OPEN":
                row = api.request(path + "/ack", "POST", {"version": row["version"]})
                require(lifecycle_matches(row, "ACTIVE", "ACKNOWLEDGED"), "确认错误解除告警")
            row = api.request(path + "/clear", "POST", {"version": row["version"]})
            expected_ack = "ACKNOWLEDGED" if row["alarmType"] == "JG_M01_ABNORMAL_OPEN" else "UNACKNOWLEDGED"
            require(lifecycle_matches(row, "CLEARED", expected_ack, "MANUAL"), "人工清除/确认维度错误")
            row["verifiedEvents"] = lifecycle_events(api, base, row)
            require(any(e["eventType"] == "CLEARED" and e["clearReason"] == "MANUAL"
                        and e["actorId"] for e in row["verifiedEvents"]), "缺人工清除审计")
            cleared.append(row)
        send("07-old-after-clear", notices[:2])
        history_barrier()
        require(all(r["conditionState"] == "CLEARED" for r in wait_alarms(api, state, 2)),
                "旧已接受消息在清除后重建告警")
        receipt["phases"].append({"name": "ack-manual-clear-old-replay", "instances": cleared})
        new_password = next(m for m in second if m["kind"] == 0 and "passwordTrialNotice" in m["body"]["payload"])
        third = host("08-new-converter", inputs(), "emit")
        third_abnormal = next(m for m in third if m["kind"] == 0 and "abnormalOpenNotice" in m["body"]["payload"])
        send("09-new-after-clear", [third_abnormal, new_password])
        final = wait_alarms(api, state, 4)
        new_ids = {r["id"] for r in final} - {r["id"] for r in initial}
        require(len(new_ids) == 2 and all(lifecycle_matches(r, "ACTIVE", "UNACKNOWLEDGED")
                                        for r in final if r["id"] in new_ids), "新发生未新建实例")
        receipt["phases"].append({"name": "new-occurrences-after-clear", "instances": final})
        receipt["notificationDeliveries"] = api.request(base + "/alarm-notification-deliveries?limit=100")
        require(receipt["notificationDeliveries"]["items"] == [], "本机出现外部通知意图")
        unique = {}
        for path in sorted(args.output.glob("*.jsonl")):
            if "converter" in path.name:
                continue
            for line in path.read_text(encoding="utf-8").splitlines():
                message = json.loads(line)
                if "body" in message:
                    unique[message["body"]["messageId"]] = message
        receipt["uplinkHistory"] = verify(api, state, list(unique.values()))
        receipt["passed"] = True
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        receipt["failure"] = str(error) if isinstance(error, ValueError) else "环境/工具失败，检查本轮日志"
        receipt["failureClass"] = type(error).__name__
    finally:
        if bridge is not None:
            bridge.terminate(); bridge.wait(timeout=10)
            log.close()
            receipt["ownedBridgeStopped"] = True
        (args.output / "platform-receipt.json").write_text(json.dumps(receipt, ensure_ascii=False, indent=2)
                                                         + "\n", encoding="utf-8")
    print(json.dumps({"passed": receipt["passed"], "failure": receipt.get("failure"),
                      "receipt": str(args.output / "platform-receipt.json")}, ensure_ascii=False))
    return 0 if receipt["passed"] else 1


if __name__ == "__main__":
    sys.path.insert(0, str(SDK / "tools"))
    raise SystemExit(main())
