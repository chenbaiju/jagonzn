"""原生候选的显式PC恢复守护；不会烧录、自动复位、派发锁动作或安装计划任务。"""
import argparse
from datetime import datetime,timezone
import json
from pathlib import Path
import subprocess
import sys
import time

def waiting(phase,config_ready,features_ready):
    return phase==1 and config_ready==0 and features_ready==0

def recovery_allowed(restores,now):
    # 未来/回拨的历史也占额度，不通过重启或调慢系统时间规避上限。
    return len([at for at in restores if now-at<3600])<3

def main():
    private=Path(__file__).resolve().parent
    public=next(a/'jagonzn-device-sdk/at32/tools' for a in private.parents if (a/'jagonzn-device-sdk/at32/src/jagonzn_client.c').is_file())
    sys.path.insert(0,str(public))
    from native_probe import Commander
    from native_runtime import profile,provision,verify_runtime
    from private_output import restrict_directory
    from local_ram_recovery import decrypt,transport_present
    import msvcrt
    parser=argparse.ArgumentParser(description=__doc__)
    for key in ('application','boot','identity','credential','anchor','qualifications','state-dir','jlink'):
        parser.add_argument('--'+key,type=Path,required=True)
    parser.add_argument('--approved-app-sha',required=True); parser.add_argument('--probe-serial',type=int,required=True)
    parser.add_argument('--broker-ip',required=True); parser.add_argument('--device-ip',required=True)
    parser.add_argument('--port',type=int,required=True); parser.add_argument('--host-clock-uncertainty-ms',type=int,required=True)
    parser.add_argument('--watch',action='store_true'); args=parser.parse_args()
    if not args.watch: raise ValueError('需要明确本轮恢复守护授权')
    candidate=profile(args.application.resolve(),args.boot.resolve(),args.approved_app_sha)
    state=args.state_dir.resolve()
    if subprocess.run(['git','check-ignore','-q','--',str(state)]).returncode: raise ValueError('守护状态必须放Git忽略目录')
    if not state.exists(): state.mkdir(parents=True); restrict_directory(state)
    lock=(state/'watch.lock').open('a+b'); lock.seek(0); lock.write(b'0'); lock.flush(); lock.seek(0)
    msvcrt.locking(lock.fileno(),msvcrt.LK_NBLCK,1)
    restores=[]; events=state/'events.jsonl'
    if events.exists():
        for line in events.read_text(encoding='utf-8').splitlines():
            row=json.loads(line)
            if row['event']=='ram_restored': restores.append(datetime.fromisoformat(row['at']).timestamp())
    def event(name,**fields):
        row=dict(at=datetime.now(timezone.utc).isoformat(),event=name,**fields)
        with events.open('a',encoding='utf-8') as stream: stream.write(json.dumps(row,ensure_ascii=False)+'\n')
        (state/'status.json').write_text(json.dumps(row,ensure_ascii=False)+'\n',encoding='utf-8')
    identity=json.loads(args.identity.read_text(encoding='utf-8')); anchor=json.loads(args.anchor.read_text(encoding='utf-8'))
    qualifications=json.loads(args.qualifications.read_text(encoding='utf-8')); failures=0
    try:
        while not (state/'stop.request').exists():
            connections=subprocess.run(['netstat','-an','-p','tcp'],capture_output=True,check=True,timeout=5).stdout.decode(errors='replace')
            if transport_present(connections,args.broker_ip,args.port,args.device_ip):
                event('transport_present',probeSkipped=True,mqttBusinessVerified=False)
            else:
                probe=None; credential={}
                try:
                    probe=Commander(args.jlink,args.probe_serial,state)
                    verify_runtime(probe,candidate)
                    addresses=candidate['addresses']
                    phase=probe.read32(addresses['tl_board_phase'])
                    config=probe.read32(addresses['tl_ram_config']); features=probe.read32(addresses['tl_ram_features'])
                    if waiting(phase,config,features):
                        if not recovery_allowed(restores,time.time()): raise ValueError('一小时三次恢复上限；停止，不重复置备')
                        credential=decrypt(args.credential)
                        receipt=provision(probe,candidate,identity,credential,anchor,qualifications,args.broker_ip,args.port,args.host_clock_uncertainty_ms)
                        restores.append(time.time()); event('ram_restored',**receipt)
                    else: event('not_waiting',phase=phase,ramReady=config!=0,flashWritten=False)
                    failures=0
                except (ValueError,OSError,RuntimeError,subprocess.SubprocessError):
                    failures+=1; event('recovery_failed',failures=failures,automaticReset=False)
                    if failures>=3: raise RuntimeError('连续三次失败，停止守护，保留原件') from None
                finally:
                    credential.clear()
                    if probe: probe.close()
            # 停止标记最多一秒检查一次；不会创建桌面调度/定时任务。
            for _ in range(15):
                if (state/'stop.request').exists(): break
                time.sleep(1)
        event('stopped',flashWritten=False)
    finally: lock.close()
if __name__=='__main__': main()
