"""实际BearSSL客户端的C01下行、Broker确认、缓存回复与丢PUBACK重连。"""
import json
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import threading
import traceback
import traceback

root = Path(sys.argv[1]).resolve()


def exact(stream, count):
    data = b""
    while len(data) < count:
        part = stream.recv(count-len(data))
        if not part: raise EOFError()
        data += part
    return data


def frame(stream):
    header = exact(stream, 1)[0]; length = 0; multiplier = 1
    for _ in range(4):
        digit = exact(stream, 1)[0]; length += (digit & 127)*multiplier
        if not digit & 128: break
        multiplier *= 128
    assert length <= 768
    return header, exact(stream, length)


def publish(stream, command, target="jg_m01_test", key="readDoorState", attempt=1):
    identity = f"01a12400-0000-7000-8001-{command:012x}"
    topic = f"tc/v1/host_project/jg_m01_test/down/command/{identity}".encode()
    body = json.dumps({"targetDeviceKey": target, "commandKey": key, "input": {}, "attempt": attempt}).encode()
    packet = len(topic).to_bytes(2, "big") + topic + b"\0\x63" + body
    length = len(packet); header = b"\x32"
    while length >= 128:
        header += bytes([(length & 127) | 128]); length >>= 7
    stream.sendall(header + bytes([length]) + packet)
    return identity


def reply(stream, identity, duplicate=False):
    header, data = frame(stream)
    if header == 0x40:
        assert data == b"\0\x63"
        header, data = frame(stream)
    else:
        assert duplicate, f"unexpected MQTT packet header={header:02x} data={data[:36]!r}"
    assert header == (0x3a if duplicate else 0x32)
    length = int.from_bytes(data[:2], "big")
    topic = data[2:2+length].decode()
    assert topic == f"tc/v1/host_project/jg_m01_test/up/command/{identity}/reply"
    return data[2+length:4+length], json.loads(data[4+length:]), data


results = []
for lost in (False, True):
    listener = socket.socket(); listener.bind(("127.0.0.1", 0)); listener.listen(2); listener.settimeout(10)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    context.set_ciphers("ECDHE-ECDSA-AES128-GCM-SHA256")
    context.load_cert_chain(root / "server.pem", root / "server-key.pem")
    evidence = {"lostPuback": lost, "serverPassed": False}

    def serve():
        try:
            original = None
            for attempt in range(2 if lost else 1):
                connection, _ = listener.accept(); connection.settimeout(5)
                with context.wrap_socket(connection, server_side=True) as stream:
                    header, data = frame(stream); assert header == 0x10
                    stream.sendall(b"\x20\2\0\0")
                    header, data = frame(stream); assert header == 0x82
                    stream.sendall(b"\x90\3\0\2\1")
                    if original is None:
                        header, data = frame(stream); assert header == 0x32
                        length = int.from_bytes(data[:2], "big")
                        assert json.loads(data[4+length:])["payload"] == {"online": True, "doorOpen": True}
                        stream.sendall(b"\x40\2"+data[2+length:4+length])
                        identity = publish(stream, 1)
                        packet, first, original = reply(stream, identity)
                        assert first["status"] == "SUCCESS" and first["output"] == {"doorOpen": True}
                        if lost: continue
                    else:
                        packet, first, raw = reply(stream, identity, True)
                        assert raw == original
                    stream.sendall(b"\x40\2"+packet)
                    # 重试按原commandId、messageId、发生时间及结果回放；新attempt不重新采样。
                    identity = publish(stream, 1, attempt=2)
                    packet, again, _ = reply(stream, identity); assert again == first
                    stream.sendall(b"\x40\2"+packet)
                    identity = publish(stream, 2)
                    packet, unknown, _ = reply(stream, identity)
                    assert unknown["status"] == "FAILED" and unknown["errorCode"] == "STATE_UNAVAILABLE"
                    stream.sendall(b"\x40\2"+packet)
                    identity = publish(stream, 2, attempt=4)
                    packet, again, _ = reply(stream, identity); assert again == unknown
                    stream.sendall(b"\x40\2"+packet)
                    publish(stream, 3, target="foreign")
                    assert frame(stream) == (0x40, b"\0\x63")
                    identity = publish(stream, 4, key="unlock")
                    packet, unsupported, _ = reply(stream, identity)
                    assert unsupported["status"] == "FAILED" and unsupported["errorCode"] == "UNSUPPORTED_COMMAND"
                    stream.sendall(b"\x40\2"+packet)
                    evidence["serverPassed"] = True
                    evidence["firstReply"] = first; evidence["unknownReply"] = unknown
                    try: stream.recv(1)
                    except (OSError, ssl.SSLError): pass
        except Exception as error:
            evidence["failureClass"] = type(error).__name__ + ": " + str(error)
            evidence["failureLocation"] = traceback.extract_tb(error.__traceback__)[-1].lineno
            evidence["failureLocation"] = traceback.extract_tb(error.__traceback__)[-1].lineno

    thread = threading.Thread(target=serve, daemon=True); thread.start()
    run = subprocess.run([str(root / "client_host"), str(root / "ca.der"),
        str(listener.getsockname()[1]), "command"], capture_output=True, text=True, timeout=15)
    listener.close(); thread.join(timeout=2)
    evidence.update(exit=run.returncode, output=run.stdout.strip(), stderr=run.stderr.strip())
    evidence["passed"] = run.returncode == 0 and evidence["serverPassed"]
    results.append(evidence)
    print(json.dumps(evidence), flush=True)
(root / "command-client-receipt.json").write_text(json.dumps(results, indent=2)+"\n")
raise SystemExit(0 if all(row["passed"] for row in results) else 1)
