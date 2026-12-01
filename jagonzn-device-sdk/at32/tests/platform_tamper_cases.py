"""R02-B独立合成设备的实际C/TLS/MQTT、历史与防拆告警闭环；不操作实板。"""
import argparse
from datetime import datetime,timezone
import json
from pathlib import Path
import socket
import struct
import subprocess
import sys
import time
from types import SimpleNamespace

from platform_uplink_cases import Api,ApiError,SDK,build,digest,require,setup_model,uuid7,verify
from platform_alarm_cases import alarm_page,wait_alarms,lifecycle_matches,lifecycle_events,ensure_no_outbound


def model_candidate():
    model=json.loads((SDK/'models/jg_m01_tamper_notice.json').read_text(encoding='utf-8'))
    old=json.loads((SDK/'models/jg_m01_uplink.json').read_text(encoding='utf-8'))
    for collection,key in (('properties','propertyKey'),('events','eventKey')):
        observed={item[key]:item for item in model[collection]}
        require(all(observed.get(item[key])==item for item in old[collection]),'新模型改变了旧定义')
    model['commands']=json.loads((SDK/'models/jg_m01_full_commands.json').read_text(encoding='utf-8'))['commands']
    require([len(model[c]) for c in ('properties','events','commands')]==[7,5,15],'防拆模型范围不符')
    return model


def notice_line(source,utc,count):
    from lock_uplink_cases import CRC_TABLE
    raw=struct.pack('<II',utc,count)+bytes(7)
    crc=0
    for value in raw:crc=CRC_TABLE[crc^value]
    return f'record {source} {(raw+bytes([crc])).hex()} 4'


def main(args):
    from private_output import restrict_directory
    from local_ram_recovery import decrypt
    require(args.output.resolve()!=args.state_dir.resolve(),'状态与回执需分开目录')
    for path in (args.output,args.state_dir):
        require(not path.is_symlink(),'测试目录不能是符号链接')
        existing=path.exists()
        require(not existing or (path==args.state_dir and args.resume_state and (path/'identity.json').is_file()),'复用身份需明确恢复本轮状态；回执必须新建')
        require(subprocess.run(['git','check-ignore','-q','--',str(path.resolve())]).returncode==0,'测试材料必须受Git忽略')
        if not existing:path.mkdir(parents=True);restrict_directory(path)
    receipt=dict(slice='R02-B-tamper-platform',passed=False,hardwareExecuted=False,flashExecuted=False,
                 physicalCommandsSent=False,physicalModelBindingChanged=False,phases=[],
                 scope='independent synthetic device; real local API/Broker/DB; not physical acceptance')
    api=Api(args.session,args.api_base,allow_owned_8080=args.api_base=='http://127.0.0.1:8080')
    bridge=None;log=None;rule_id=None;state=None;expected=None
    base=f'/api/v1/projects/{args.project}'
    def save():
        (args.output/'platform-receipt.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    def phase(name,**facts):
        receipt['phases'].append(dict(name=name,**facts));save();print(name+' PASS',flush=True)
    try:
        api.request(base+'/devices/'+args.physical_device)
        physical_type=api.request(base+'/devices/'+args.physical_device)['deviceTypeId']
        physical_model=api.request(base+'/device-types/'+physical_type+'/thing-model-versions/latest')
        receipt['physicalModelBefore']=physical_model
        receipt['quotaBefore']=api.request(base+'/quota')
        model=model_candidate()
        exe,hashes=build(args)
        receipt['sourceSha256']={**hashes,str(Path(__file__)):digest(__file__),
            **{str(p):digest(p) for p in (SDK/'models/jg_m01_tamper_notice.json',SDK/'models/jg_m01_full_commands.json',SDK/'models/jg_m01_tamper_alarm.template.json')}}
        state=setup_model(api,args,model)
        require(state['deviceId']!=args.physical_device,'不得复用实板身份')
        receipt['identity']=state
        receipt['outboundBoundary']=ensure_no_outbound(api,SimpleNamespace(project=args.project,postgres=args.postgres,database=args.database),state)
        type_base=base+'/device-types/'+state['typeId']
        for collection,key in (('properties','propertyKey'),('events','eventKey'),('commands','commandKey')):
            require({row[key] for row in api.request(type_base+'/'+collection)}=={row[key] for row in model[collection]},'发布后定义缺失')
        # 只对本轮新类型测试冻结拒绝，不触碰原实板类型。
        try:api.request(type_base+'/properties','POST',dict(propertyKey='unexpectedAfterPublish',name='冻结拒绝测试',accessType='REPORT',dataType='NUMBER',sortOrder=99))
        except ApiError as error:
            require(error.status==409 and error.code==30005,'冻结拒绝不是预期业务错误')
            frozen_rejection=dict(status=error.status,code=error.code)
        else:raise ValueError('发布后的类型允许新增属性')
        require(api.request(type_base+'/thing-model-versions/latest')==state['model'],'冻结版本被修改')
        phase('model-published-initial-binding',definitions=dict(properties=7,events=5,commands=15),frozenRejection=frozen_rejection,
              version=state['model'],sameTypeVersionUpgradeExecuted=False)
        expected=json.loads((SDK/'models/jg_m01_tamper_alarm.template.json').read_text(encoding='utf-8'))
        expected.update(name='R02防拆独立宿主_'+args.device_key,deviceId=state['deviceId'],enabled=True)
        expected.pop('version',None)
        if args.resume_rule:
            require(args.resume_state,'复用规则必须同时恢复所属身份')
            row=api.request(base+'/alarm-rules/'+args.resume_rule)
            require(row['enabled'] is False and all(row[k]==v for k,v in expected.items() if k!='enabled'),'复用规则不属于明确测试身份或未停用')
            row=api.request(base+'/alarm-rules/'+args.resume_rule,'PUT',dict(expected,version=row['version']))
        else:row=api.request(base+'/alarm-rules','POST',expected)
        rule_id=row['id'];receipt['ruleId']=rule_id;save()
        require(api.request(base+f'/alarm-rules/{rule_id}/notification-bindings')==[],'测试规则存在外部通知绑定')
        require(not alarm_page(api,state),'新设备已有告警')
        with socket.socket() as sock:sock.bind((args.bridge_bind,0));port=sock.getsockname()[1]
        log=(args.output/'bridge.log').open('w',encoding='utf-8')
        bridge=subprocess.Popen([sys.executable,str(SDK/'tools/local_tls_bridge.py'),'--bind',args.bridge_bind,
            '--allow-ip',args.allow_ip,'--port',str(port),'--cert',str(args.cert),'--key',str(args.key),'--broker-port',str(args.broker_port)],stdout=log,stderr=log)
        until=time.monotonic()+5
        while True:
            require(bridge.poll() is None,'独立TLS桥启动失败')
            try:
                with socket.create_connection((args.bridge_bind,port),timeout=.2):break
            except OSError:require(time.monotonic()<until,'独立TLS桥未就绪');time.sleep(.1)
        unique={}
        def host(label,lines,mode='once'):
            credential=decrypt(args.state_dir/'credential.dpapi')
            run=subprocess.run(['wsl','--exec',__import__('platform_uplink_cases').linux_path(exe),
                __import__('platform_uplink_cases').linux_path(args.ca),args.bridge_bind,str(port),args.hostname,args.project_key,
                args.device_key,state['clientId'],state['model']['versionNumber'],mode],
                input=credential['plainSecret']+'\n'+'\n'.join(lines)+'\n',capture_output=True,encoding='utf-8',errors='replace',timeout=45)
            credential.clear()
            (args.output/(label+'.jsonl')).write_text(run.stdout,encoding='utf-8')
            (args.output/(label+'.log')).write_text(run.stderr,encoding='utf-8')
            require(run.returncode==0,'C/TLS上行失败：'+label)
            messages=[json.loads(line) for line in run.stdout.splitlines() if '"body"' in line]
            if mode!='emit':
                for message in messages:
                    mid=message['body']['messageId']
                    require(mid not in unique or unique[mid]==message,'同ID正文变化')
                    unique[mid]=message
            return messages
        def send(label,messages):
            return host(label,['message '+str(m['kind'])+' '+json.dumps(m['body'],separators=(',',':')) for m in messages])
        def history():
            return verify(api,state,list(unique.values()))
        utc=int(time.time())-60
        first=host('01-converter',[notice_line(uuid7(),utc,10)],'emit')
        require([m['kind'] for m in first]==[0,5],'未由实际C转换器输出防拆属性/事件')
        event=[m for m in first if m['kind']==5];notice=[m for m in first if m['kind']==0]
        send('02-events-only',event);history()
        require(not alarm_page(api,state),'事件本身误建属性规则告警')
        phase('tamper-event-only',alarmCount=0,messages=event)
        send('03-first-notice',notice);history()
        initial=wait_alarms(api,state,1)[0]
        require(initial['ruleId']==rule_id and lifecycle_matches(initial,'ACTIVE','UNACKNOWLEDGED'),'首次防拆未激活')
        phase('first-tamper-activation',alarm=initial)
        second=host('04-next-converter',[notice_line(uuid7(),utc+10,10)],'emit')
        send('05-active-new-and-replay',second+first);history()
        active=wait_alarms(api,state,1)[0]
        require(active['id']==initial['id'],'活动通知被重复建事故')
        events=lifecycle_events(api,base,active)
        require(sum(e['eventType']=='ACTIVATED' for e in events)==1,'重放重复激活')
        # 普通门磁及宿主重连不是防拆恢复信号。
        host('06-door-and-reconnect',[f'sensor {uuid7()} {utc+20} 0']);history()
        require(lifecycle_matches(wait_alarms(api,state,1)[0],'ACTIVE','UNACKNOWLEDGED'),'门磁/重连误清警')
        phase('active-notices-replay-and-unrelated-door',alarm=active,lifecycle=events)
        alarm_base=base+'/alarms/'+active['id']
        acked=api.request(alarm_base+'/ack','POST',dict(version=active['version']))
        require(lifecycle_matches(acked,'ACTIVE','ACKNOWLEDGED'),'平台确认误解除条件')
        cleared=api.request(alarm_base+'/clear','POST',dict(version=acked['version']))
        require(lifecycle_matches(cleared,'CLEARED','ACKNOWLEDGED','MANUAL'),'人工清除合同错误')
        send('07-old-after-clear',first+second);observed=history()
        require(lifecycle_matches(wait_alarms(api,state,1)[0],'CLEARED','ACKNOWLEDGED','MANUAL'),'旧已处理消息重建事故')
        require(json.loads(observed['shadow']['reported'])['tamperNotice']==1,'人工清警不应伪造防拆恢复属性')
        phase('ack-manual-clear-old-replay',alarm=cleared,shadow=observed['shadow'])
        third=host('08-new-occurrence',[notice_line(uuid7(),utc+30,10)])
        receipt['uplinkHistory']=history()
        final=wait_alarms(api,state,2)
        new=next(r for r in final if r['id']!=initial['id'])
        require(lifecycle_matches(new,'ACTIVE','UNACKNOWLEDGED'),'清除后新发生未新建实例')
        phase('new-notice-after-clear',alarms=final,messages=third)
        receipt['lifecycleByAlarm']={row['id']:lifecycle_events(api,base,row) for row in final}
        deliveries=api.request(base+'/alarm-notification-deliveries?limit=100')
        require(not deliveries['items'] and deliveries['nextCursor'] is None,'独立测试产生了外部通知意图')
        receipt['notificationDeliveries']=deliveries
        receipt['passed']=True
    except Exception as error:
        receipt.update(failure=str(error) if isinstance(error,ValueError) else type(error).__name__,failureClass=type(error).__name__)
        import traceback
        (args.output/'failure-traceback.log').write_text(traceback.format_exc(),encoding='utf-8')
    finally:
        if bridge is not None:bridge.terminate();bridge.wait(timeout=10);receipt['ownedBridgeStopped']=True
        if log is not None:log.close()
        try:
            if state is not None and rule_id is not None:
                # 仅收尾本轮规则和实例，保留所有历史证据。
                for row in alarm_page(api,state):
                    if row['conditionState']!='CLEARED':
                        api.request(base+'/alarms/'+row['id']+'/clear','POST',dict(version=row['version']))
                current=api.request(base+'/alarm-rules/'+rule_id)
                body=dict(expected,enabled=False,version=current['version'])
                disabled=api.request(base+'/alarm-rules/'+rule_id,'PUT',body)
                require(disabled['enabled'] is False,'未停用测试规则')
                receipt['testRuleDisabled']=True
            current=api.request(base+'/devices/'+args.physical_device)
            latest=api.request(base+'/device-types/'+current['deviceTypeId']+'/thing-model-versions/latest')
            require(latest==receipt['physicalModelBefore'],'原实板冻结模型发生变化')
            receipt['physicalModelUnchanged']=True
        except Exception as error:
            receipt.update(passed=False,cleanupFailure=type(error).__name__)
        save()
    print(json.dumps(dict(passed=receipt['passed'],failure=receipt.get('failure'),receipt=str(args.output/'platform-receipt.json')),ensure_ascii=False),flush=True)
    return 0 if receipt['passed'] else 1


if __name__=='__main__':
    sys.path.insert(0,str(SDK/'tools'))
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('session','state-dir','output','bearssl','cert','key','ca'):parser.add_argument('--'+name,type=Path,required=True)
    for name in ('project','project-key','physical-device','bridge-bind','allow-ip','hostname','type-key','device-key'):parser.add_argument('--'+name,required=True)
    parser.add_argument('--api-base',default='http://127.0.0.1:8081')
    parser.add_argument('--postgres',default='tc-postgres')
    parser.add_argument('--database')
    parser.add_argument('--resume-state',action='store_true')
    parser.add_argument('--resume-rule')
    parser.add_argument('--broker-port',type=int,default=1883)
    raise SystemExit(main(parser.parse_args()))
