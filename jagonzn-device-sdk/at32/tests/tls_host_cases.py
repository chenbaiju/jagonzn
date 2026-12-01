"""在Linux/WSL运行固定BearSSL profile的真实TLS正反例；证书仅从指定夹具目录读取。"""
import json
import socket
import ssl
import subprocess
import sys
import threading
import time
from pathlib import Path

root = Path(sys.argv[1]).resolve()
results = []
for name, cert, ca, hostname, utc, entropy, expected in [
    ("valid", "server", "ca", "jg-m01-test.local", int(time.time()), "seed", 0),
    ("wrong-host", "server", "ca", "other.local", int(time.time()), "seed", 2),
    ("wrong-ca", "server", "other-ca", "jg-m01-test.local", int(time.time()), "seed", 2),
    ("expired", "expired", "ca", "jg-m01-test.local", int(time.time()), "seed", 2),
    ("future-clock", "server", "ca", "jg-m01-test.local", 4102444800, "seed", 2),
    ("no-entropy", "server", "ca", "jg-m01-test.local", int(time.time()), "no-entropy", 2),
]:
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0)); listener.listen(1); listener.settimeout(5)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    context.set_ciphers("ECDHE-ECDSA-AES128-GCM-SHA256")
    context.load_cert_chain(root / (cert + ".pem"), root / "server-key.pem")

    def serve():
        try:
            connection, _ = listener.accept()
            connection.settimeout(5)
            with context.wrap_socket(connection, server_side=True) as stream:
                request = b""
                while len(request) < 4:
                    part = stream.recv(4 - len(request))
                    if not part: return
                    request += part
                if request == b"ping": stream.sendall(b"pong")
        except (OSError, ssl.SSLError):
            pass

    thread = threading.Thread(target=serve, daemon=True); thread.start()
    completed = subprocess.run([str(root / "tls_host"), str(root / (ca + ".der")),
                                hostname, str(utc), str(listener.getsockname()[1]), entropy],
                               capture_output=True, text=True, timeout=8)
    listener.close(); thread.join(timeout=0.1)
    passed = completed.returncode == expected
    results.append({"case": name, "passed": passed, "exit": completed.returncode,
                    "output": completed.stdout.strip()})
    print(name, "PASS" if passed else "FAIL", completed.stdout.strip(), flush=True)
(root / "tls-host-receipt.json").write_text(json.dumps(results, indent=2) + "\n")
sys.exit(0 if all(row["passed"] for row in results) else 1)
