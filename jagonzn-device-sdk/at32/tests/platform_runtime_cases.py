"""正常本机API派发15命令，经真实TLS/MQTT与实际整机C运行层；UART/Flash为合成。"""
import argparse,json,os,socket,subprocess,sys,time,hashlib
from pathlib import Path
from datetime import datetime,timezone

ROOT=Path(__file__).resolve().parents[3]
if not (ROOT/'jagonzn-device-sdk/at32/src').is_dir(): ROOT=ROOT.parents[1]
SDK=ROOT/'jagonzn-device-sdk/at32'
sys.path[:0]=[str(SDK/'tools'),str(Path(__file__).resolve().parents[1]/'tools')]
from platform_uplink_cases import Api,require,setup_model,uuid7,linux_path,digest
from private_output import restrict_directory
from local_ram_recovery import decrypt
from sealed_user import seal,request_id

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('session','identity','state-dir','output','bearssl','cert','key','ca'):
        parser.add_argument('--'+name,type=Path,required=True)
    parser.add_argument('--api-base',default='http://127.0.0.1:28080')
    parser.add_argument('--bridge-bind',required=True);parser.add_argument('--allow-ip',required=True)
    parser.add_argument('--broker-port',type=int,default=21883);parser.add_argument('--hostname',default='jg-m01-test.local')
    args=parser.parse_args();require(os.name=='nt','要求Windows DPAPI/WSL')
    for path in (args.output,args.state_dir):
        require(subprocess.run(['git','check-ignore','-q',str(path.resolve())]).returncode==0,'材料必须受忽略')
        path.mkdir(parents=True,exist_ok=path==args.state_dir);restrict_directory(path)
    before={str(p):digest(p) for p in [*list((SDK/'src').glob('*.c')),*list((SDK/'src').glob('*.h')),Path(__file__),Path(__file__).with_name('platform_runtime_host.c'),Path(__file__).with_name('platform_uplink_host.c')]}
    receipt={'passed':False,'hardwareExecuted':False,'flashExecuted':False,'qualification':'local API / TLS / real C runtime; synthetic UART and in-memory Flash','commands':[],'sourceSha256':before}
    bridge=host=None;out=err=blog=None
    try:
        identity=json.loads(args.identity.read_text(encoding='utf-8'))
        state={k:v for k,v in identity.items() if k not in ('deviceId','credentialId','clientId','deviceKey')}
        state.update(deviceKey='jg_m01_runtime_host',clientId='jg_m01_runtime_host')
        state_path=args.state_dir/'identity.json'
        if state_path.exists():
            saved=json.loads(state_path.read_text(encoding='utf-8'))
            require(all(saved[k]==state[k] for k in ('projectId','projectKey','typeKey','deviceKey','clientId')),'拒绝复用另一身份')
        else:state_path.write_text(json.dumps(state,indent=2)+'\n',encoding='utf-8')
        args.project=state['projectId'];args.project_key=state['projectKey'];args.type_key=state['typeKey'];args.device_key=state['deviceKey']
        model=json.loads((SDK/'models/jg_m01_uplink.json').read_text(encoding='utf-8'))
        model.update(json.loads((SDK/'models/jg_m01_full_commands.json').read_text(encoding='utf-8')))
        api=Api(args.session,args.api_base);state=setup_model(api,args,model);receipt['identity']=state
        units=['client','command','mqtt','format','bearssl_profile','lock_uplink','lock_uart','lock_control','lock_journal','lock_runtime','lock_seal','lock_outbox','quarantine']
        executable=args.output/'platform_runtime_host'
        command=['wsl','--exec','gcc','-std=c99','-Wall','-Wextra','-Werror','-O1','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie','-I'+linux_path(SDK/'src'),'-I'+linux_path(args.bearssl/'inc'),*(linux_path(SDK/'src'/('jagonzn_'+name+'.c')) for name in units),linux_path(Path(__file__).with_name('platform_runtime_host.c')),linux_path(args.bearssl/'build/libbearssl.a'),'-o',linux_path(executable)]
        build=subprocess.run(command,capture_output=True,timeout=60);(args.output/'compile.log').write_bytes(build.stdout+build.stderr)
        require(build.returncode==0,'运行层宿主编译失败，见compile.log')
        receipt['executableSha256']=digest(executable)
        with socket.socket() as sock: sock.bind((args.bridge_bind,0));port=sock.getsockname()[1]
        blog=(args.output/'bridge.log').open('w',encoding='utf-8')
        bridge=subprocess.Popen([sys.executable,str(Path(__file__).resolve().parents[1]/'tools/local_tls_bridge.py'),'--bind',args.bridge_bind,'--allow-ip',args.allow_ip,'--port',str(port),'--cert',str(args.cert),'--key',str(args.key),'--broker-port',str(args.broker_port)],stdout=blog,stderr=blog)
        time.sleep(0.5);require(bridge.poll() is None,'TLS入口失败')
        credential=decrypt(args.state_dir/'credential.dpapi')
        out=(args.output/'runtime.jsonl').open('wb');err=(args.output/'runtime-stderr.log').open('wb')
        host=subprocess.Popen(['wsl','--exec',linux_path(executable),linux_path(args.ca),args.bridge_bind,str(port),args.hostname,state['projectKey'],state['deviceKey'],state['clientId'],state['model']['versionNumber']],stdin=subprocess.PIPE,stdout=out,stderr=err)
        host.stdin.write((credential['plainSecret']+'\n').encode());host.stdin.close()
        base=f"/api/v1/projects/{state['projectId']}/devices/{state['deviceId']}"
        deadline=time.monotonic()+20
        while True:
            shadow=api.request(base+'/shadow')
            if shadow['reported'] and json.loads(shadow['reported']).get('unlockCount')==40:break
            require(host.poll() is None and time.monotonic()<deadline,'运行层宿主未就绪/初态未入库')
        cases=[('readDoorState',{},'SUCCEEDED',{'doorOpen':False}),('readFirmwareVersion',{},'SUCCEEDED',{'controllerVersion':21}),('openLock',{},'SUCCEEDED',{'unlockCount':41}),('closeLock',{},'TIMED_OUT',None),('readRelockDelay',{},'SUCCEEDED',{'seconds':5}),('setRelockDelay',{'seconds':10},'TIMED_OUT',None),('cancelLockAlarm',{},'TIMED_OUT',None),('setBuzzer',{'operation':1},'TIMED_OUT',None),('playVoice',{'voiceId':11},'TIMED_OUT',None),('registerPasswordUser',None,'TIMED_OUT',None),('registerCardUser',None,'TIMED_OUT',None),('removePasswordUser',{'userId':9},'TIMED_OUT',None),('removeCardUser',{'userId':9},'TIMED_OUT',None),('setLockTime',{},'TIMED_OUT',None),('restoreFactory',{},'TIMED_OUT',None)]
        started=datetime.now(timezone.utc).isoformat()
        for name,body,expected,expected_output in cases:
            if body is None:
                kind=1 if name=='registerPasswordUser' else 2
                payload=bytearray([9,1,kind,1,0xE2,0x40,0,127,0,0,23,59,26,10,12,0,0,26,12,31,23,59])
                if kind==2:payload[3:7]=bytes.fromhex('001234ab')
                body=seal(state['projectKey'],state['deviceKey'],credential['plainSecret'],request_id(),name,payload)
            accepted=api.request(base+'/commands','POST',{'commandKey':name,'input':body},{'Idempotency-Key':'native-runtime-'+uuid7()})
            row={'commandKey':name,'id':accepted['id'],'expected':expected};receipt['commands'].append(row)
            deadline=time.monotonic()+35
            while True:
                terminal=api.request(base+'/commands/'+accepted['id'])
                if terminal['status'] in ('SUCCEEDED','FAILED','TIMED_OUT','REJECTED') or (expected=='TIMED_OUT' and terminal.get('acknowledgedAt')):break
                require(host.poll() is None and time.monotonic()<deadline,'平台命令未收敛')
            row['firstObservation']=terminal
            if expected=='TIMED_OUT':require(terminal.get('acknowledgedAt') and terminal['status'] not in ('SUCCEEDED','FAILED','REJECTED'),'无可靠终态命令未ACK或伪造成功')
            else:require(terminal['status']==expected,'命令终态不符: '+name+' '+terminal['status'])
            if expected_output:require(all(terminal['output'].get(k)==v for k,v in expected_output.items()),'命令输出不符')
        for row in receipt['commands']:
            deadline=time.monotonic()+40
            while True:
                terminal=api.request(base+'/commands/'+row['id'])
                if terminal['status'] in ('SUCCEEDED','FAILED','TIMED_OUT','REJECTED'):break
                require(host.poll() is None and time.monotonic()<deadline,'ACK后的三次派发未收敛')
            row['terminal']=terminal
            require(terminal['status']==row['expected'],'最终状态不符: '+row['commandKey'])
        credential.clear()
        events=api.request(base+'/events?limit=100&from='+started.replace('+','%2B'))
        receipt['eventHistory']=events
        records=[row for row in events['items'] if row['eventKey']=='unlockRecord']
        require(len(records)==2 and {row['params']['method'] for row in records}=={'REMOTE','LOCAL_PASSWORD'},'两类独立开锁事件未入库')
        require(len({row['messageId'] for row in records})==2 and all(row['eligibility']=='CURRENT' and row['thingModelVersionId']==state['model']['id'] for row in records),'事件ID/模型资格不符')
        receipt['unlockRecords']=records
        require(before=={path:digest(path) for path in before},'测试期间源码改变')
        receipt['passed']=True
    except (ValueError,OSError,subprocess.SubprocessError,KeyError,TypeError) as error:
        receipt['failureClass']=type(error).__name__;receipt['failure']=str(error) if isinstance(error,ValueError) else '环境/工具失败，见私有日志'
    finally:
        if host is not None and host.poll() is None:
            cleanup="import pathlib,os,signal,sys\nfor p in pathlib.Path('/proc').iterdir():\n if p.name.isdigit():\n  try:\n   if str((p/'exe').resolve())==sys.argv[1]:os.kill(int(p.name),signal.SIGTERM)\n  except (OSError,RuntimeError):pass"
            subprocess.run(['wsl','--exec','python3','-c',cleanup,linux_path(executable)],capture_output=True,timeout=10)
            host.wait(timeout=10)
        if out:out.close()
        if err:err.close()
        if host is not None:
            receipt['hostExit']=host.returncode
            if host.returncode:receipt['passed']=False
            rows=[json.loads(line) for line in (args.output/'runtime.jsonl').read_text(encoding='utf-8').splitlines()]
            receipt['hostSummary']=rows[-1] if rows else {}
            if receipt['hostSummary'].get('sends')!=13 or receipt['hostSummary'].get('recordsSeen')!=2 or receipt['hostSummary'].get('runtimeErrors')!=0:
                receipt['passed']=False
        if bridge is not None:bridge.terminate();bridge.wait(timeout=10)
        if blog:blog.close()
        receipt['ownedProcessesStopped']=True
        (args.output/'platform-runtime-receipt.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print(json.dumps({'passed':receipt['passed'],'failure':receipt.get('failure'),'receipt':str(args.output/'platform-runtime-receipt.json')},ensure_ascii=False))
    return 0 if receipt['passed'] else 1
if __name__=='__main__':raise SystemExit(main())
