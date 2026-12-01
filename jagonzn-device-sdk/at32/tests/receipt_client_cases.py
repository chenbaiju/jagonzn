"""实际C/BearSSL客户端接收业务回执；不连接实板或真实平台。"""
import json
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import threading

root=Path(sys.argv[1]);errors=[]
def exact(stream,n):
    data=b''
    while len(data)<n:
        part=stream.recv(n-len(data))
        if not part:raise EOFError()
        data+=part
    return data
def frame(stream):
    header=exact(stream,1)[0];n=0;factor=1
    for _ in range(4):
        v=exact(stream,1)[0];n+=(v&127)*factor;factor*=128
        if not v&128:break
    assert n<=768
    return header,exact(stream,n)
listener=socket.socket();listener.bind(('127.0.0.1',0));listener.listen(1);listener.settimeout(10)
context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
context.load_cert_chain(root/'server.pem',root/'server-key.pem')
context.maximum_version=context.minimum_version=ssl.TLSVersion.TLSv1_2
context.set_ciphers('ECDHE-ECDSA-AES128-GCM-SHA256')
body=dict(messageId='01a15d03-2b8f-7911-b343-255865c1492b',modelVersion='1.2.0',kind='EVENT',status='PERSISTED')
def publish(stream,payload,wrong=False):
    topic=('tc/v1/host_project/'+('foreign' if wrong else 'jg_m01_test')+'/down/uplink/receipt').encode()
    data=len(topic).to_bytes(2,'big')+topic+b'\0\x65'+payload.encode();n=len(data);prefix=b'\x32'
    while n>=128:prefix+=bytes([(n&127)|128]);n>>=7
    stream.sendall(prefix+bytes([n])+data)
def serve():
    try:
        conn,_=listener.accept();conn.settimeout(5)
        with context.wrap_socket(conn,server_side=True) as stream:
            assert frame(stream)[0]==0x10;stream.sendall(b'\x20\2\0\0')
            assert frame(stream)[0]==0x82;stream.sendall(b'\x90\3\0\2\1')
            header,data=frame(stream);assert header==0x32
            length=int.from_bytes(data[:2],'big');packet=data[2+length:4+length]
            publish(stream,json.dumps(body)) # 回执可先于上行PUBACK到达。
            assert frame(stream)==(0x40,b'\0\x65');stream.sendall(b'\x40\2'+packet)
            for payload,wrong in [(json.dumps(body),True),(json.dumps(dict(body,status='RECEIVED')),False),
                                  (json.dumps(body)[:-1]+',"status":"PERSISTED"}',False),('{}',False)]:
                publish(stream,payload,wrong);assert frame(stream)==(0x40,b'\0\x65')
            publish(stream,json.dumps(body));assert frame(stream)==(0x40,b'\0\x65')
            publish(stream,json.dumps(dict(body,kind='PROPERTY')))
            while True:
                header,data=frame(stream)
                if header==0x40:continue
                assert header==0x32
                length=int.from_bytes(data[:2],'big')
                assert data[2:2+length].decode()=='tc/v1/host_project/jg_m01_test/up/uplink/receipt/query'
                assert json.loads(data[4+length:])==dict(messageId=body['messageId'],modelVersion='1.2.0',kind='EVENT')
                stream.sendall(b'\x40\2'+data[2+length:4+length]);break
    except Exception as e:errors.append(type(e).__name__+': '+str(e))
thread=threading.Thread(target=serve,daemon=True);thread.start()
run=subprocess.run([str(root/'client_host'),str(root/'ca.der'),str(listener.getsockname()[1]),'receipt'],
                   capture_output=True,text=True,timeout=15)
thread.join(timeout=2);listener.close()
receipt=dict(passed=run.returncode==0 and 'receipts=3' in run.stdout and not errors,exit=run.returncode,
             output=run.stdout,errors=errors)
(root/'business-receipt-client.json').write_text(json.dumps(receipt,indent=2))
print(json.dumps(receipt));raise SystemExit(0 if receipt['passed'] else 1)
