"""仅验证台架TLS入口的字节转发和来源拒绝，不使用平台凭据。"""
import json
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

root = Path(sys.argv[1]).resolve()
bridge_script = Path(__file__).resolve().parents[1] / "tools/local_tls_bridge.py"
results = []
for scenario, allow, expected in [("allowed", "127.0.0.1", 0), ("source-denied", "127.0.0.2", 2)]:
    backend = socket.socket(); backend.bind(("127.0.0.1", 0)); backend.listen(1); backend.settimeout(5)
    with socket.socket() as reserved:
        reserved.bind(("127.0.0.1", 0)); port = reserved.getsockname()[1]
    forwarded = []

    def echo():
        try:
            connection, _ = backend.accept()
            with connection:
                connection.settimeout(3)
                data = b""
                while len(data) < 4:
                    part = connection.recv(4-len(data))
                    if not part: return
                    data += part
                forwarded.append(data == b"ping")
                if data == b"ping": connection.sendall(b"pong")
        except OSError:
            pass

    thread = threading.Thread(target=echo, daemon=True); thread.start()
    with (root / ("bridge-" + scenario + ".stderr.log")).open("w") as stderr:
        process = subprocess.Popen([sys.executable, str(bridge_script), "--bind", "127.0.0.1",
            "--allow-ip", allow, "--port", str(port), "--broker-port", str(backend.getsockname()[1]),
            "--cert", str(root / "server.pem"), "--key", str(root / "server-key.pem")],
            stdout=subprocess.PIPE, stderr=stderr, text=True)
        try:
            startup = json.loads(process.stdout.readline())
            client = subprocess.run([str(root / "tls_host"), str(root / "ca.der"), "jg-m01-test.local",
                                     str(int(time.time())), str(port), "seed"], capture_output=True, text=True, timeout=8)
            passed = client.returncode == expected and (bool(forwarded) if scenario == "allowed" else not forwarded)
            results.append({"case": scenario, "passed": passed, "exit": client.returncode})
            print(scenario, "PASS" if passed else "FAIL", client.stdout.strip(), flush=True)
        finally:
            process.terminate(); process.wait(timeout=3)
            backend.close(); thread.join(timeout=0.1)
(root / "tls-bridge-receipt.json").write_text(json.dumps(results, indent=2) + "\n")
sys.exit(0 if all(row["passed"] for row in results) else 1)
