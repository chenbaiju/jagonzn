"""本机台架TLS接入口；仅转发至既有回环Broker，不替换认证、ACL或计量。"""
from __future__ import annotations
import argparse
import ipaddress
import json
import socket
import ssl
import threading


def serve(args):
    address = ipaddress.ip_address(args.bind)
    sources = frozenset(ipaddress.ip_address(p) for p in
                        ([args.allow_ip] if isinstance(args.allow_ip,str) else args.allow_ip))
    if (not address.is_private or address.is_unspecified or address.is_multicast or
            not sources or any(p.is_unspecified or p.is_multicast for p in sources)):
        raise ValueError("只允许指定私网/回环地址，不能监听全部网卡")
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    context.set_ciphers("ECDHE-ECDSA-AES128-GCM-SHA256")
    context.load_cert_chain(args.cert, args.key)
    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind((str(address), args.port)); listener.listen(4)
    print(json.dumps({"listening": str(address), "port": args.port,
                      "allowedSources": sorted(str(p) for p in sources), "upstream": "127.0.0.1",
                      "upstreamPort": args.broker_port, "tls": "TLS1.2-ECDHE-ECDSA-AES128-GCM-SHA256"}), flush=True)

    def handle(raw, peer):
        secure = backend = None
        try:
            raw.settimeout(8)
            secure = context.wrap_socket(raw, server_side=True)
            backend = socket.create_connection(("127.0.0.1", args.broker_port), timeout=3)
            secure.settimeout(45); backend.settimeout(45)

            def copy(input_stream, output_stream):
                try:
                    while True:
                        data = input_stream.recv(1024)
                        if not data: break
                        output_stream.sendall(data)
                except (OSError, ssl.SSLError):
                    pass
                finally:
                    for stream in (secure, backend):
                        try: stream.shutdown(socket.SHUT_RDWR)
                        except OSError: pass

            outbound = threading.Thread(target=copy, args=(secure, backend), daemon=True)
            outbound.start(); copy(backend, secure); outbound.join(timeout=1)
        except (OSError, ssl.SSLError) as error:
            # 只登记连接错误类别，不打印凭据、报文或异常中的报文内容。
            print(json.dumps({"source": peer[0], "failure": type(error).__name__}), flush=True)
        finally:
            for stream in (secure, backend, raw):
                if stream is not None: stream.close()

    while True:
        raw, peer = listener.accept()
        if ipaddress.ip_address(peer[0]) not in sources:
            raw.close(); continue
        threading.Thread(target=handle, args=(raw, peer), daemon=True).start()

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bind", required=True)
    parser.add_argument("--allow-ip", required=True, action="append")
    parser.add_argument("--port", type=int, default=18883)
    parser.add_argument("--broker-port", type=int, default=1883)
    parser.add_argument("--cert", required=True)
    parser.add_argument("--key", required=True)
    try:
        serve(parser.parse_args())
    except (ValueError, OSError, ssl.SSLError):
        parser.exit(2, "TLS接入口未启动；检查指定地址、端口和EC证书/私钥。\n")
