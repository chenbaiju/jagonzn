"""固定客户端运行时的TLS+MQTT交互与断线重发；不是平台/实机验收。"""
import json
import socket
import ssl
import subprocess
import sys
import threading
from pathlib import Path

root = Path(sys.argv[1]).resolve()
results = []

def exact(stream, count):
    data = b""
    while len(data) < count:
        part = stream.recv(count-len(data))
        if not part: raise EOFError()
        data += part
    return data

def frame(stream):
    header = exact(stream, 1)[0]
    length = 0; multiplier = 1
    for _ in range(4):
        digit = exact(stream, 1)[0]; length += (digit & 127) * multiplier
        if not digit & 128: break
        multiplier *= 128
    assert length <= 512
    return header, exact(stream, length)

def string(data, offset):
    count = int.from_bytes(data[offset:offset+2], "big")
    return data[offset+2:offset+2+count], offset+2+count

for scenario, expected in [("valid", 0), ("lost-puback-reconnect", 0), ("auth-denied", 2),
                           ("status-snapshot", 0),
                           ("lock-valid", 0), ("lock-lost-puback", 0)]:
    listener = socket.socket(); listener.bind(("127.0.0.1", 0))
    listener.listen(2); listener.settimeout(10)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    context.set_ciphers("ECDHE-ECDSA-AES128-GCM-SHA256")
    context.load_cert_chain(root / "server.pem", root / "server-key.pem")
    lock_mode = scenario.startswith("lock-")
    status_mode = scenario == "status-snapshot"
    lost = scenario in ("lost-puback-reconnect", "lock-lost-puback")
    evidence = {"scenario": scenario, "serverPassed": False}

    def serve():
        try:
            prior = None; received = 0; ids = []
            for attempt in range(2 if lost or scenario == "auth-denied" else 1):
                connection, _ = listener.accept(); connection.settimeout(5)
                with context.wrap_socket(connection, server_side=True) as stream:
                    header, data = frame(stream)
                    assert header == 0x10 and data[:10] == b"\0\4MQTT\4\xc2\0\x1e"
                    client, offset = string(data, 10)
                    username, offset = string(data, offset); token, offset = string(data, offset)
                    assert client == b"jg-m01-host" and username == b"host_project/jg_m01_test"
                    assert token == b"0123456789abcdef"*4 and offset == len(data)
                    if scenario == "auth-denied":
                        stream.sendall(b"\x20\x02\x00\x05"); continue
                    for part in b"\x20\x02\x00\x00": stream.sendall(bytes([part]))
                    header, data = frame(stream)
                    assert header == 0x82 and data[:2] == b"\0\2"
                    topic, offset = string(data, 2)
                    assert topic == b"tc/v1/host_project/jg_m01_test/down/#" and data[offset:] == b"\1"
                    stream.sendall(b"\x90\3\0\2\1")
                    while received < (4 if lock_mode else 2 if status_mode else 1):
                        header, data = frame(stream)
                        assert header == (0x3a if prior is not None else 0x32)
                        topic, offset = string(data, 0); packet_id = data[offset:offset+2]
                        payload = json.loads(data[offset+2:])
                        assert payload["messageId"][14] == "7"
                        if status_mode:
                            assert topic == b"tc/v1/host_project/jg_m01_test/up/property/report"
                            assert payload["payload"] == {"online":True,"doorOpen":bool(received),
                                "unlockCount":42+received,"bleConnected":not bool(received)}
                        elif lock_mode:
                            suffix = ["property/report","property/report","event/doorChanged","event/unlockRecord"][received]
                            assert topic.decode() == "tc/v1/host_project/jg_m01_test/up/"+suffix
                            if received == 0: assert payload["payload"] == {"doorOpen":False}
                            elif received == 1: assert payload["payload"] == {"doorOpen":True,"unlockCount":42,"bleConnected":False}
                            else:
                                assert payload["modelVersion"] == "1.1.0"
                                assert payload["params"]["sourceRecordId"] == "01a12400-0000-7000-8001-000000000002"
                                assert payload["params"]["doorOpen"] is True
                                if received == 3: assert payload["params"]["method"] == "REMOTE"
                        else:
                            assert topic == b"tc/v1/host_project/jg_m01_test/up/property/report"
                            assert payload["payload"] == {"online":True}
                        if lost and not attempt and received == (2 if lock_mode else 0):
                            prior = data; break
                        if prior is not None:
                            assert data == prior; prior = None
                            evidence["retryIdentityPreserved"] = True
                        assert payload["messageId"] not in ids; ids.append(payload["messageId"])
                        stream.sendall(b"\x40\2" + packet_id); received += 1
                    if received == (4 if lock_mode else 2 if status_mode else 1):
                        evidence["serverPassed"] = True; evidence["ackedMessages"] = received
                        try: stream.recv(1)
                        except (OSError, ssl.SSLError): pass
            if scenario == "auth-denied": evidence["serverPassed"] = True
        except Exception as error:
            evidence["serverError"] = type(error).__name__ + ": " + str(error)

    thread = threading.Thread(target=serve, daemon=True); thread.start()
    completed = subprocess.run([str(root / "client_host"), str(root / "ca.der"),
                                str(listener.getsockname()[1]), *(["lock"] if lock_mode else ["status"] if status_mode else [])],
                               capture_output=True, text=True, timeout=15)
    listener.close(); thread.join(timeout=1)
    evidence.update(exit=completed.returncode, output=completed.stdout.strip())
    evidence["passed"] = completed.returncode == expected and evidence["serverPassed"]
    results.append(evidence); print(scenario, "PASS" if evidence["passed"] else "FAIL", evidence, flush=True)
(root / "client-host-receipt.json").write_text(json.dumps(results, indent=2) + "\n")
sys.exit(0 if all(row["passed"] for row in results) else 1)
