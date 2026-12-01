"""真实TLS内通用命令ACK、异步终态、输入冲突和丢PUBACK重连；无实物串口。"""
import json
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import threading

root=Path(sys.argv[1]).resolve()
def exact(stream,count):
    data=b""
    while len(data)<count:
        chunk=stream.recv(count-len(data))
        if not chunk: raise EOFError()
        data+=chunk
    return data
def frame(stream):
    head=exact(stream,1)[0]; size=0; scale=1
    for _ in range(4):
        digit=exact(stream,1)[0]; size+=(digit&127)*scale
        if not digit&128: break
        scale*=128
    assert size<=768
    return head,exact(stream,size)
def publish(stream,seconds,attempt):
    topic=b"tc/v1/host_project/jg_m01_test/down/command/01a12400-0000-7000-8001-000000000001"
    body=json.dumps(dict(targetDeviceKey="jg_m01_test",commandKey="setRelockDelay",input=dict(seconds=seconds),attempt=attempt),separators=(",",":")).encode()
    payload=len(topic).to_bytes(2,"big")+topic+b"\0\x63"+body
    size=len(payload); head=b"\x32"
    while size>=128: head+=bytes([(size&127)|128]); size>>=7
    stream.sendall(head+bytes([size])+payload)
def report(stream,skip=False):
    head,data=frame(stream)
    if head==0x40:
        assert data==b"\0\x63"; head,data=frame(stream)
    assert head==(0x3a if skip else 0x32)
    size=int.from_bytes(data[:2],"big")
    assert data[2:2+size].decode().endswith("/up/command/01a12400-0000-7000-8001-000000000001/reply")
    return data[2+size:4+size],json.loads(data[4+size:]),data
results=[]
for lost,unknown in ((False,False),(True,False),(False,True),(True,True)):
    listener=socket.socket(); listener.bind(("127.0.0.1",0)); listener.listen(2); listener.settimeout(10)
    context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version=context.maximum_version=ssl.TLSVersion.TLSv1_2
    context.set_ciphers("ECDHE-ECDSA-AES128-GCM-SHA256"); context.load_cert_chain(root/"server.pem",root/"server-key.pem")
    evidence=dict(lostPuback=lost,unknownResult=unknown,serverPassed=False)
    def serve():
        try:
            original=None
            for attempt in range(2 if lost else 1):
                connection,_=listener.accept(); connection.settimeout(5)
                with context.wrap_socket(connection,server_side=True) as stream:
                    assert frame(stream)[0]==0x10; stream.sendall(b"\x20\2\0\0")
                    assert frame(stream)[0]==0x82; stream.sendall(b"\x90\3\0\2\1")
                    if original is None:
                        head,data=frame(stream); assert head==0x32; size=int.from_bytes(data[:2],"big")
                        assert json.loads(data[4+size:])["modelVersion"]=="1.2.0"
                        stream.sendall(b"\x40\2"+data[2+size:4+size]); publish(stream,5,1)
                        packet,body,original=report(stream); assert body["status"]=="ACK"
                        if lost: continue
                    else:
                        packet,body,again=report(stream,True); assert again==original
                    stream.sendall(b"\x40\2"+packet)
                    packet,terminal,original_terminal=report(stream)
                    if unknown:
                        assert terminal["status"]=="FAILED" and terminal["errorCode"]=="EXECUTION_RESULT_UNKNOWN" and terminal["output"]=={}
                    else:
                        assert terminal["status"]=="SUCCESS" and terminal["output"]==dict(seconds=5)
                    assert terminal["messageId"]!=body["messageId"]
                    stream.sendall(b"\x40\2"+packet)
                    publish(stream,6,2); assert frame(stream)==(0x40,b"\0\x63")
                    publish(stream,5,3); packet,again,raw=report(stream)
                    assert again==terminal
                    stream.sendall(b"\x40\2"+packet); evidence["serverPassed"]=True
                    try: stream.recv(1)
                    except OSError: pass
        except Exception as error:
            evidence["error"]=type(error).__name__+": "+str(error)
    thread=threading.Thread(target=serve,daemon=True); thread.start()
    run=subprocess.run([str(root/"client_host"),str(root/"ca.der"),str(listener.getsockname()[1]),"control-unknown" if unknown else "control"],capture_output=True,text=True,timeout=15)
    listener.close(); thread.join(timeout=2)
    evidence.update(exit=run.returncode,output=run.stdout.strip(),stderr=run.stderr.strip())
    evidence["passed"]=run.returncode==0 and evidence["serverPassed"]; results.append(evidence); print(json.dumps(evidence),flush=True)
(root/"control-client-receipt.json").write_text(json.dumps(results,indent=2)+"\n")
raise SystemExit(0 if all(r["passed"] for r in results) else 1)
