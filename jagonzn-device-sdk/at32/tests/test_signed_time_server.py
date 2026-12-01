import sys, unittest, threading, urllib.request, urllib.error,socket
from unittest.mock import patch,MagicMock
from types import SimpleNamespace
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from signed_time_server import TimeSigner, TimeServer, listener_policy
from native_nts_clock import IntervalClock
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import encode_dss_signature

class Cases(unittest.TestCase):
    def test_private_listener_requires_explicit_sources(self):
        for bind in ('0.0.0.0','8.8.8.8','192.0.2.1','::1'):
            with self.assertRaises(ValueError):listener_policy(bind,[])
        with self.assertRaises(ValueError):listener_policy('192.168.1.99',[])
        for source in ('0.0.0.0','224.0.0.1','255.255.255.255'):
            with self.assertRaises(ValueError):listener_policy('192.168.1.99',[source])
        self.assertEqual(listener_policy('192.168.1.99',['192.168.1.61']),
                         ('192.168.1.99',frozenset(['192.168.1.61'])))
    def test_disallowed_http_source_never_calls_signer(self):
        signer=MagicMock()
        server=TimeServer(('127.0.0.1',0),signer,allowed_ips=['127.0.0.2'])
        thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start()
        try:
            sock=socket.create_connection(server.server_address,timeout=2)
            sock.sendall(b'POST /device/bootstrap/time HTTP/1.0\r\nContent-Length: 80\r\n\r\n'+b'x'*80)
            self.assertEqual(sock.recv(100),b'');sock.close();signer.respond.assert_not_called()
        finally:server.shutdown();server.server_close();thread.join(3)
    def setUp(self):
        self.key=ec.generate_private_key(ec.SECP256R1());self.now=1792650000000
        self.signer=TimeSigner(self.key,lambda:self.now,lambda:True)
        self.request=b'TLTQ\x01\x00P\x00'+bytes(8)+b'i'*32+b'n'*32
    def test_signature_covers_exact_body(self):
        response=self.signer.respond(self.request);self.assertEqual(len(response),160)
        signature=encode_dss_signature(int.from_bytes(response[96:128],'big'),int.from_bytes(response[128:],'big'))
        self.key.public_key().verify(signature,response[:96],ec.ECDSA(hashes.SHA256()))
        self.assertEqual(response[16:80],self.request[16:80])
    def test_all_truncations_and_reserved_rejected(self):
        for length in range(80):
            with self.assertRaises(ValueError):self.signer.respond(self.request[:length])
        for offset in (0,4,5,6,7,8,15):
            bad=bytearray(self.request);bad[offset]^=1
            with self.assertRaises(ValueError):self.signer.respond(bytes(bad))
    def test_clock_failure_and_rollback(self):
        self.signer.respond(self.request);self.now-=1
        with self.assertRaises(RuntimeError):self.signer.respond(self.request)
        with self.assertRaises(RuntimeError):TimeSigner(self.key,lambda:self.now,lambda:False).respond(self.request)
        with self.assertRaises(ValueError):TimeSigner(ec.generate_private_key(ec.SECP384R1()),lambda:self.now,lambda:True)
    def test_http_contract_and_rate_limit(self):
        server=TimeServer(('127.0.0.1',0),self.signer)
        thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start()
        url='http://127.0.0.1:'+str(server.server_port)+'/device/bootstrap/time'
        try:
            with urllib.request.urlopen(urllib.request.Request(url,data=self.request),timeout=3) as response:
                self.assertEqual(len(response.read()),160);self.assertEqual(response.headers['Cache-Control'],'no-store')
            for _ in range(4):urllib.request.urlopen(urllib.request.Request(url,data=self.request),timeout=3).close()
            with self.assertRaises(urllib.error.HTTPError) as error:urllib.request.urlopen(urllib.request.Request(url,data=self.request),timeout=3)
            self.assertEqual(error.exception.code,429)
        finally:server.shutdown();server.server_close();thread.join(3)
    def test_http_expired_clock_and_conflict_fail_closed_then_fresh_recovery(self):
        tick=[1];clock=IntervalClock(monotonic=lambda:tick[0])
        def add(source,offset=0):clock.add(dict(verified=True,source=source,anchor_mono_seconds=tick[0],utc_ms=self.now+tick[0]*1000+offset,bound_ms=20))
        for source in ('time.cloudflare.com','nts.meta.com'):add(source)
        server=TimeServer(('127.0.0.1',0),TimeSigner(self.key,clock.now,clock));thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start()
        url=f'http://127.0.0.1:{server.server_port}/device/bootstrap/time'
        def query():return urllib.request.urlopen(urllib.request.Request(url,data=self.request),timeout=2)
        try:
            with query() as response:self.assertEqual(response.status,200)
            tick[0]=122
            with self.assertRaises(urllib.error.HTTPError) as error:query()
            self.assertEqual(error.exception.code,503)
            for source in ('time.cloudflare.com','nts.meta.com'):add(source)
            with query() as response:self.assertEqual(response.status,200)
            with self.assertRaises(ValueError):add('nts.meta.com',1000)
            with self.assertRaises(urllib.error.HTTPError) as error:query()
            self.assertEqual(error.exception.code,503)
        finally:server.shutdown();server.server_close();thread.join(3)
    def test_sampler_closed_when_http_bind_fails(self):
        import signed_time_server
        from cryptography.hazmat.primitives import serialization
        pem=self.key.private_bytes(serialization.Encoding.PEM,serialization.PrivateFormat.PKCS8,serialization.NoEncryption())
        args=SimpleNamespace(key=MagicMock(),key_dpapi=None,windows_time_source=None,roughtime_client=None,chrony_client=None,native_nts_probe=Path('synthetic'),native_nts_probe_sha256='a'*64,port=0)
        args.key.read_bytes.return_value=pem
        occupied=socket.socket();occupied.bind(('127.0.0.1',0));occupied.listen();args.port=occupied.getsockname()[1]
        try:
            with patch('argparse.ArgumentParser.parse_args',return_value=args),patch('native_nts_clock.NativeNtsClock') as clock:
                with self.assertRaises(OSError):signed_time_server.main()
                clock.return_value.close.assert_called_once()
        finally:occupied.close()
if __name__=='__main__':unittest.main()
