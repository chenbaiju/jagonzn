"""台架签名授时端点；显式密钥文件/可信时钟健康策略，不生成或内置生产密钥。"""
import argparse
import ipaddress
import struct
import time
from http.server import HTTPServer, BaseHTTPRequestHandler
from pathlib import Path
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

MIN_UTC = 1704067200000
MAX_UTC = 4102444799999

def listener_policy(bind, allowed):
    """台架只监听明确IPv4地址；对外服务必须显式列出允许来源。"""
    address = ipaddress.IPv4Address(bind)
    private = any(address in ipaddress.IPv4Network(n) for n in
                  ('10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16'))
    if not address.is_loopback and not private:
        raise ValueError('授时只允许指定回环或RFC1918私网地址')
    peers = frozenset(str(ipaddress.IPv4Address(p)) for p in allowed)
    if not address.is_loopback and not peers:
        raise ValueError('私网授时必须指定允许来源')
    for p in peers:
        peer = ipaddress.IPv4Address(p)
        if peer.is_unspecified or peer.is_multicast or peer == ipaddress.IPv4Address('255.255.255.255'):
            raise ValueError('允许来源必须是明确单播地址')
    return str(address), peers

class TimeSigner:
    def __init__(self, key, clock, clock_healthy):
        if not isinstance(key, ec.EllipticCurvePrivateKey) or not isinstance(key.curve, ec.SECP256R1):
            raise ValueError('签名密钥必须为P-256')
        self.key, self.clock, self.clock_healthy = key, clock, clock_healthy
        self.last_time = None

    def respond(self, request):
        if len(request) != 80 or request[:8] != b'TLTQ\x01\x00P\x00' or any(request[8:16]):
            raise ValueError('非法授时请求')
        if not any(request[16:48]) or not any(request[48:80]):
            raise ValueError('缺身份或挑战')
        if not self.clock_healthy():
            raise RuntimeError('可信时钟未就绪')
        now = self.clock()
        if type(now) is not int or not MIN_UTC <= now <= MAX_UTC or (self.last_time is not None and now < self.last_time):
            raise RuntimeError('时钟越界或回退')
        body = b'TLTR\x01\x00\xa0\x00' + bytes(8) + request[16:80] + struct.pack('<QI', now, 1000) + bytes(4)
        r, s = decode_dss_signature(self.key.sign(body, ec.ECDSA(hashes.SHA256())))
        self.last_time = now
        return body + r.to_bytes(32, 'big') + s.to_bytes(32, 'big')

class TimeServer(HTTPServer):
    def __init__(self, address, signer, *, allowed_ips=()):
        bind, self.allowed_ips = listener_policy(address[0], allowed_ips)
        self.signer, self.buckets = signer, {}
        super().__init__((bind, address[1]), TimeHandler)
    def verify_request(self, request, client_address):
        return not self.allowed_ips or client_address[0] in self.allowed_ips
    def get_request(self):
        sock, address = super().get_request()
        sock.settimeout(2)
        return sock, address

class TimeHandler(BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass  # 不记录挑战、身份、密钥或消息正文。
    def do_POST(self):
        if self.path != '/device/bootstrap/time' or self.headers.get('Transfer-Encoding'):
            self.send_error(404); return
        if self.headers.get('Content-Length') != '80':
            self.send_error(400); return
        now = time.monotonic(); peer = self.client_address[0]
        # 固定上限的每秒限流表；不因任意来源地址无限占用内存。
        buckets = self.server.buckets
        if peer not in buckets and len(buckets) >= 128:
            for old in list(buckets):
                if now - buckets[old][0] >= 1:del buckets[old]
        if peer not in buckets and len(buckets) >= 128:
            self.send_error(429); return
        start, count = buckets.get(peer, (now, 0))
        if now - start >= 1: start, count = now, 0
        buckets[peer] = (start, count + 1)
        if count >= 5:
            self.send_error(429); return
        try:
            request = self.rfile.read(80)
            response = self.server.signer.respond(request)
        except ValueError:
            self.send_error(400); return
        except (RuntimeError, OSError):
            self.send_error(503); return
        self.send_response(200)
        self.send_header('Content-Type', 'application/octet-stream')
        self.send_header('Cache-Control', 'no-store')
        self.send_header('Content-Length', str(len(response)))
        self.end_headers(); self.wfile.write(response)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    keys=parser.add_mutually_exclusive_group(required=True)
    keys.add_argument('--key', type=Path)
    keys.add_argument('--key-dpapi',type=Path,help='当前用户DPAPI封存的签名私钥，不导出PEM文件')
    health=parser.add_mutually_exclusive_group(required=True)
    health.add_argument('--clock-health-marker', type=Path,
                        help='外部可信时钟监测器维护的健康文件，超过2秒不签名；不能用启动时固定文件冒充持续健康')
    health.add_argument('--roughtime-client',type=Path,help='固定公钥Roughtime探测器，不使用本机墙钟')
    health.add_argument('--chrony-client',type=Path,help='在chronyd所在Linux环境使用本地NTS认证时钟')
    health.add_argument('--native-nts-probe',type=Path,help='共享OS单调时钟的原生NTS双来源区间时钟')
    parser.add_argument('--native-nts-probe-sha256')
    parser.add_argument('--chrony-client-sha256')
    parser.add_argument('--chrony-socket',help='私有Unix套接字，chronyd应以-x运行且仅配置NTS来源')
    parser.add_argument('--roughtime-client-sha256',help='已审查探测器二进制SHA256')
    health.add_argument('--windows-time-source',action='append',help='明确允许的Windows Time来源；实时检查同步状态、年龄和100ms误差预算，可重复指定')
    parser.add_argument('--port', type=int, default=18884)
    parser.add_argument('--bind', default='127.0.0.1', help='明确的回环或RFC1918 IPv4地址')
    parser.add_argument('--allow-ip', action='append', default=[], help='允许的单个来源IPv4，可重复；私网监听必填')
    args = parser.parse_args()
    if args.key_dpapi:
        from local_ram_recovery import decrypt
        sealed=decrypt(args.key_dpapi)
        try:key=serialization.load_pem_private_key(sealed['pem'].encode('ascii'),password=None)
        finally:sealed.clear()
    else:key = serialization.load_pem_private_key(args.key.read_bytes(), password=None)
    def healthy():
        try:
            age = time.time() - args.clock_health_marker.stat().st_mtime
            return 0 <= age <= 2
        except OSError:
            return False
    if args.windows_time_source:
        from windows_time_health import WindowsTimeHealth
        healthy=WindowsTimeHealth(args.windows_time_source)
    clock=lambda: time.time_ns() // 1000000
    if args.roughtime_client:
        if not args.roughtime_client_sha256:parser.error('Roughtime模式必须绑定已审查客户端摘要')
        from roughtime_clock import RoughtimeClock
        healthy=RoughtimeClock(args.roughtime_client,args.roughtime_client_sha256)
        clock=healthy.now
    if args.chrony_client:
        if not args.chrony_client_sha256 or not args.chrony_socket:parser.error('chrony模式必须指定客户端摘要和私有套接字')
        from chrony_clock import ChronyClock
        healthy=ChronyClock(args.chrony_client,args.chrony_client_sha256,args.chrony_socket)
        clock=healthy.now
    if args.native_nts_probe:
        if not args.native_nts_probe_sha256:parser.error('原生NTS模式必须绑定已审查客户端摘要')
        from native_nts_clock import NativeNtsClock
        healthy=NativeNtsClock(args.native_nts_probe,args.native_nts_probe_sha256)
        healthy.start();healthy.ready.wait(timeout=12);clock=healthy.now
    server=None
    try:
        signer = TimeSigner(key, clock, healthy)
        server=TimeServer((getattr(args,'bind','127.0.0.1'), args.port), signer,
                          allowed_ips=getattr(args,'allow_ip',[]))
        server.serve_forever()
    finally:
        if server is not None:server.server_close()
        if args.native_nts_probe:healthy.close()

if __name__ == '__main__':
    main()
