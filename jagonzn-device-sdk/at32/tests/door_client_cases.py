"""实际TLS客户端的命令读取时效、采样空洞及首次终态重放；不接触实物。"""
import json
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import threading


def exact(stream, count):
    data = b""
    while len(data) < count:
        part = stream.recv(count - len(data))
        if not part:
            raise EOFError()
        data += part
    return data


def frame(stream):
    header = exact(stream, 1)[0]
    size, shift = 0, 0
    for _ in range(4):
        digit = exact(stream, 1)[0]
        size |= (digit & 127) << shift
        if not digit & 128:
            assert size <= 768
            return header, exact(stream, size)
        shift += 7
    raise ValueError("invalid MQTT length")


def publish(stream, number, attempt=1):
    identity = f"01a12400-0000-7000-8001-{number:012x}"
    topic = f"tc/v1/host_project/jg_m01_test/down/command/{identity}".encode()
    body = json.dumps({"targetDeviceKey": "jg_m01_test", "commandKey": "readDoorState",
                       "input": {}, "attempt": attempt}).encode()
    data = len(topic).to_bytes(2, "big") + topic + b"\x00\x63" + body
    size, length = len(data), bytearray()
    while True:
        digit = size & 127
        size >>= 7
        length.append(digit | (128 if size else 0))
        if not size:
            break
    stream.sendall(b"\x32" + length + data)
    return identity


def reply(stream, identity):
    assert frame(stream) == (0x40, b"\x00\x63")
    header, data = frame(stream)
    assert header == 0x32
    size = int.from_bytes(data[:2], "big")
    assert data[2:2 + size].decode() == f"tc/v1/host_project/jg_m01_test/up/command/{identity}/reply"
    stream.sendall(b"\x40\x02" + data[2 + size:4 + size])
    return json.loads(data[4 + size:])


def run_case(root, mode):
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    listener.settimeout(5)
    port = listener.getsockname()[1]
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    context.set_ciphers("ECDHE-ECDSA-AES128-GCM-SHA256")
    context.load_cert_chain(root / "server.pem", root / "server-key.pem")
    evidence = {"scenario": mode, "serverPassed": False}

    def serve():
        try:
            connection, _ = listener.accept()
            connection.settimeout(5)
            with context.wrap_socket(connection, server_side=True) as stream:
                assert frame(stream)[0] == 0x10
                stream.sendall(b"\x20\x02\x00\x00")
                assert frame(stream)[0] == 0x82
                stream.sendall(b"\x90\x03\x00\x02\x01")
                header, data = frame(stream)
                assert header == 0x32
                size = int.from_bytes(data[:2], "big")
                stream.sendall(b"\x40\x02" + data[2 + size:4 + size])
                first = reply(stream, publish(stream, 1))
                evidence["firstReply"] = first
                if mode == "door-live":
                    assert first["status"] == "SUCCESS" and first["output"] == {"doorOpen": True}
                else:
                    assert first["status"] == "FAILED" and first["errorCode"] == "STATE_UNAVAILABLE"
                # 重新连续采样后，同ID仍须沿用首次结果，新ID才读取当前状态。
                repeated = reply(stream, publish(stream, 1, 2))
                assert repeated == first
                fresh = reply(stream, publish(stream, 2))
                if mode in ("door-live", "door-gap"):
                    assert fresh["status"] == "SUCCESS" and fresh["output"] == {"doorOpen": False}
                else:
                    assert fresh["status"] == "FAILED" and fresh["errorCode"] == "STATE_UNAVAILABLE"
                evidence.update(serverPassed=True, firstReply=first, newReply=fresh)
                try:
                    stream.recv(1)
                except (OSError, ssl.SSLError):
                    pass
        except Exception as error:
            evidence["failureClass"] = type(error).__name__

    thread = threading.Thread(target=serve, daemon=True)
    thread.start()
    try:
        run = subprocess.run([str(root / "client_host"), str(root / "ca.der"), str(port), mode],
                             capture_output=True, text=True, timeout=15)
        evidence.update(exit=run.returncode, output=run.stdout.strip(), stderr=run.stderr.strip())
    finally:
        listener.close()
        thread.join(timeout=6)
    evidence["passed"] = evidence.get("exit") == 0 and evidence["serverPassed"]
    return evidence


if __name__ == "__main__":
    root = Path(sys.argv[1]).resolve()
    modes = sys.argv[2:] or ["door-live", "door-gap", "door-invalid", "door-failed"]
    results = [run_case(root, mode) for mode in modes]
    for row in results:
        print(json.dumps(row), flush=True)
    (root / "door-client-receipt.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    raise SystemExit(0 if all(row["passed"] for row in results) else 1)
