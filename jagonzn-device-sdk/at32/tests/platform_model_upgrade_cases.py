"""R02-B3：独立在线身份经公开API升级，再核实际C/TLS上行与历史/影子/告警隔离。"""
import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import socket
import subprocess
import sys
import time
import urllib.parse

from platform_uplink_cases import Api, SDK, build, digest, linux_path, require, uuid7, verify
from platform_tamper_cases import notice_line
from platform_alarm_cases import alarm_page, ensure_no_outbound, lifecycle_matches, wait_alarms


def main(args):
    from local_ram_recovery import decrypt
    from private_output import restrict_directory
    require(not args.output.exists() and not args.output.is_symlink(), '回执必须使用新目录')
    require(subprocess.run(['git', 'check-ignore', '-q', '--', str(args.output.resolve())]).returncode == 0,
            '回执必须被Git忽略')
    args.output.mkdir(parents=True); restrict_directory(args.output)
    state = json.loads((args.state_dir/'identity.json').read_text(encoding='utf-8'))
    require(state['deviceId'] != args.physical_device and state['projectId'] == args.project, '身份范围错误')
    api = Api(args.session, args.api_base, allow_owned_8080=args.api_base == 'http://127.0.0.1:8080')
    base = f'/api/v1/projects/{args.project}'
    tb = base+'/device-types/'+state['typeId']; db = base+'/devices/'+state['deviceId']
    receipt = dict(slice='R02-B3', passed=False, phases=[], hardwareExecuted=False, flashExecuted=False,
                   physicalCommandsSent=False, physicalModelBindingChanged=False, identity=state.copy())
    bridge = log = rule = physical = expected = None
    def save():
        (args.output/'receipt.json').write_text(json.dumps(receipt, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
    def phase(name, **facts):
        receipt['phases'].append(dict(name=name, **facts)); save(); print(name+' PASS', flush=True)
    try:
        physical = api.request(base+'/devices/'+args.physical_device+'/thing-model-binding')
        receipt['physicalBindingBefore'] = physical
        frozen = api.request(tb+'/thing-model-versions/'+state['model']['id'])
        current = api.request(db+'/thing-model-binding')
        require(current['version'] == state['model'], '当前绑定与独立身份原回执不符，拒绝盲目重跑')
        old_model = dict(state['model'])
        old_events = api.request(db+'/events?limit=100')
        require(old_events['nextCursor'] is None, '旧事件基线不完整')
        receipt['outboundBoundary'] = ensure_no_outbound(api, args, state)
        prior_alarms = alarm_page(api, state)
        require(all(a['conditionState'] == 'CLEARED' for a in prior_alarms), '独立身份仍有活动事故')
        rule = api.request(base+'/alarm-rules/'+args.rule)
        require(rule['deviceId'] == state['deviceId'] and rule['propertyKey'] == 'tamperNotice'
                and rule['enabled'] is False, '规则不属于该独立身份或已启用')
        require(api.request(base+'/alarm-rules/'+args.rule+'/notification-bindings') == [], '存在外部通知绑定')
        exe, hashes = build(args)
        receipt['sourceSha256'] = {**hashes, str(Path(__file__)): digest(__file__)}
        # 不变快照的PATCH也产生独立冻结身份，精确证明解释资格随绑定升级而改变。
        publish = dict(versionNumber=args.target_version, changeLevel='PATCH', modelSnapshot=frozen['modelSnapshot'])
        new_model = api.request(tb+'/thing-model-versions', 'POST', publish)
        require(new_model['versionNumber'] == args.target_version and new_model['id'] != old_model['id'], '未产生新版本身份')
        require(api.request(tb+'/thing-model-versions', 'POST', publish) == new_model, '发布重放不一致')
        request = dict(expectedCurrentVersionId=old_model['id'], targetVersionId=new_model['id'], transitionKey=uuid7())
        changed = api.request(db+'/thing-model-binding/upgrades', 'POST', request)
        receipt.update(oldModel=old_model, newModel=new_model, transition=changed); save()
        require(api.request(db+'/thing-model-binding/upgrades', 'POST', request) == changed, '升级重放不一致')
        require(api.request(db+'/thing-model-binding')['version'] == new_model, '绑定未推进')
        require(api.request(tb+'/thing-model-versions/'+old_model['id']) == frozen, '旧快照被改写')
        state['model'] = new_model
        phase('public-publish-upgrade-replay', old=old_model, new=new_model, transition=changed)
        expected = {k:v for k,v in rule.items() if k in ('name','alarmType','deviceId','propertyKey','triggerOperator',
                    'triggerThreshold','triggerDurationSeconds','clearOperator','clearThreshold','clearDurationSeconds','severity','description')}
        expected.update(enabled=True, version=rule['version'])
        enabled = api.request(base+'/alarm-rules/'+args.rule, 'PUT', expected)
        with socket.socket() as sock: sock.bind((args.bridge_bind,0)); port = sock.getsockname()[1]
        log = (args.output/'bridge.log').open('w', encoding='utf-8')
        bridge = subprocess.Popen([sys.executable, str(SDK/'tools/local_tls_bridge.py'), '--bind', args.bridge_bind,
            '--allow-ip', args.allow_ip, '--port', str(port), '--cert', str(args.cert), '--key', str(args.key),
            '--broker-port', str(args.broker_port)], stdout=log, stderr=log)
        until = time.monotonic()+5
        while True:
            require(bridge.poll() is None, 'TLS桥退出')
            try:
                with socket.create_connection((args.bridge_bind,port), timeout=.2): break
            except OSError: require(time.monotonic()<until, 'TLS桥未就绪'); time.sleep(.1)
        def host(label, lines, version, mode='once'):
            secret = decrypt(args.state_dir/'credential.dpapi')
            run = subprocess.run(['wsl','--exec',linux_path(exe),linux_path(args.ca),args.bridge_bind,str(port),
                args.hostname,state['projectKey'],state['deviceKey'],state['clientId'],version,mode],
                input=secret['plainSecret']+'\n'+'\n'.join(lines)+'\n',capture_output=True,encoding='utf-8',errors='replace',timeout=45)
            secret.clear()
            (args.output/(label+'.jsonl')).write_text(run.stdout,encoding='utf-8')
            (args.output/(label+'.log')).write_text(run.stderr,encoding='utf-8')
            require(run.returncode == 0, 'C/TLS执行失败：'+label)
            return [json.loads(line) for line in run.stdout.splitlines() if '"body"' in line]
        def send(label, messages):
            return host(label,['message '+str(m['kind'])+' '+json.dumps(m['body'],separators=(',',':')) for m in messages],args.target_version)
        utc = int(time.time())-30
        fresh = host('01-current-converter',[notice_line(uuid7(),utc,31)],args.target_version,'emit')
        require([m['kind'] for m in fresh] == [0,5], '转换器未输出防拆属性/事件')
        send('02-current-event',[m for m in fresh if m['kind'] == 5])
        verify(api,state,[m for m in fresh if m['kind'] == 5])
        require(len(alarm_page(api,state)) == len(prior_alarms), '仅事件误触发属性规则')
        send('03-current-property',[m for m in fresh if m['kind'] == 0])
        observation = verify(api,state,fresh)
        active = next(a for a in wait_alarms(api,state,len(prior_alarms)+1) if a['id'] not in {r['id'] for r in prior_alarms})
        require(active['ruleId'] == args.rule and lifecycle_matches(active,'ACTIVE','UNACKNOWLEDGED'), '新版本未激活专用告警')
        send('04-current-replay',fresh)
        receipt['currentUplink'] = verify(api,state,fresh)
        require(len(alarm_page(api,state)) == len(prior_alarms)+1, '精确重放重复建事故')
        phase('current-version-properties-events-shadow-alarm', messages=fresh, alarm=active)
        cleared = api.request(base+'/alarms/'+active['id']+'/clear','POST',dict(version=active['version']))
        require(cleared['conditionState'] == 'CLEARED', '本轮告警未清除')
        shadow_before = api.request(db+'/shadow')
        # 旧版新ID/较晚发生时间仍只能入历史；不能推进影子或再次激活告警。
        old = host('05-old-version-converter',[notice_line(uuid7(),utc+15,99)],old_model['versionNumber'],'emit')
        send('06-old-version-new-messages',old)
        end = time.monotonic()+45
        old_event = next(m for m in old if m['kind'] == 5)['body']
        from platform_uplink_cases import ApiError
        while True:
            try: detail = api.request(db+'/events/'+old_event['messageId']); break
            except ApiError as error:
                require(error.status == 404 and time.monotonic()<end, '旧版事件未按历史接收'); time.sleep(.5)
        require(detail['thingModelVersionId'] == old_model['id'] and detail['eligibility'] == 'HISTORY_ONLY'
                and detail['occurredAt'] == old_event['occurredAt'] and detail['params'] == old_event['params'], '旧版事件资格/正文错误')
        history = api.request(db+'/telemetry/property?'+urllib.parse.urlencode(dict(propertyKey='tamperNotice',
                             **{'from':old_event['occurredAt']},limit=100)))
        require(history['nextCursor'] is None and len(history['items']) == 1
                and history['items'][0]['thingModelVersionId'] == old_model['id'], '旧版属性未保留原模型历史')
        require(api.request(db+'/shadow') == shadow_before, '旧版HISTORY_ONLY推进了影子')
        require(all(a['conditionState']=='CLEARED' for a in alarm_page(api,state))
                and len(alarm_page(api,state)) == len(prior_alarms)+1, '旧版历史重新激活事故')
        receipt['oldVersionHistoryOnly'] = dict(messages=old,event=detail,propertyHistory=history,shadowUnchanged=True)
        for row in old_events['items']:
            require(api.request(db+'/events/'+row['messageId']) == row, '原版本旧事件历史被重写')
        require(api.request(tb+'/thing-model-versions/'+old_model['id']) == frozen, '升级后旧快照改变')
        phase('old-version-history-only-isolation', oldEventsPreserved=len(old_events['items']))
        receipt['passed'] = True
    except Exception as error:
        receipt.update(failure=str(error) if isinstance(error,ValueError) else type(error).__name__)
        import traceback
        (args.output/'failure.log').write_text(traceback.format_exc(),encoding='utf-8')
    finally:
        if bridge is not None: bridge.terminate(); bridge.wait(timeout=10)
        if log is not None: log.close()
        try:
            if expected is not None:
                for row in alarm_page(api,state):
                    if row['id'] not in {r['id'] for r in prior_alarms} and row['conditionState']!='CLEARED':
                        api.request(base+'/alarms/'+row['id']+'/clear','POST',dict(version=row['version']))
                row=api.request(base+'/alarm-rules/'+args.rule)
                api.request(base+'/alarm-rules/'+args.rule,'PUT',dict(expected,enabled=False,version=row['version']))
                receipt['testRuleDisabled']=True
            if physical is not None:
                require(api.request(base+'/devices/'+args.physical_device+'/thing-model-binding') == physical,
                        '实板绑定改变')
                receipt['physicalBindingUnchanged']=True
            receipt['notificationDeliveries']=api.request(base+'/alarm-notification-deliveries?limit=100')
            require(receipt['notificationDeliveries']['items']==[],'产生外部通知意图')
        except Exception as error: receipt.update(passed=False,cleanupFailure=type(error).__name__)
        save()
    print(json.dumps(dict(passed=receipt['passed'],failure=receipt.get('failure'),receipt=str(args.output/'receipt.json')),ensure_ascii=False),flush=True)
    return 0 if receipt['passed'] else 1


if __name__ == '__main__':
    sys.path.insert(0,str(SDK/'tools'))
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('session','state-dir','output','bearssl','cert','key','ca'): parser.add_argument('--'+name,type=Path,required=True)
    for name in ('project','physical-device','rule','target-version','bridge-bind','allow-ip','hostname'): parser.add_argument('--'+name,required=True)
    parser.add_argument('--api-base',default='http://127.0.0.1:8080')
    parser.add_argument('--postgres',default='tc-postgres'); parser.add_argument('--database')
    parser.add_argument('--broker-port',type=int,default=1883)
    raise SystemExit(main(parser.parse_args()))
