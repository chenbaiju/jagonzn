"""显式为已安装的新候选置备RAM；密钥仅从当前Windows用户DPAPI读取。"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import time

def main():
    private=Path(__file__).resolve().parent
    public=next(a/'jagonzn-device-sdk/at32/tools' for a in private.parents if (a/'jagonzn-device-sdk/at32/src/jagonzn_client.c').is_file())
    sys.path.insert(0,str(public))
    from native_probe import Commander
    from native_runtime import profile,provision,verify_runtime,reset_waiting
    from private_output import restrict_directory
    from local_ram_recovery import decrypt
    parser=argparse.ArgumentParser(description=__doc__)
    for key in ('application','boot','identity','credential','anchor','qualifications','output','jlink'):
        parser.add_argument('--'+key,type=Path,required=True)
    parser.add_argument('--approved-app-sha',required=True); parser.add_argument('--probe-serial',type=int,required=True)
    parser.add_argument('--broker-ip',required=True); parser.add_argument('--port',type=int,required=True)
    parser.add_argument('--host-clock-uncertainty-ms',type=int,required=True)
    parser.add_argument('--reset',action='store_true',help='显式复位已核候选进入等待配置；不自动复位活动设备')
    parser.add_argument('--provision',action='store_true'); args=parser.parse_args()
    if not args.provision: raise ValueError('需要明确本轮RAM置备授权')
    candidate=profile(args.application.resolve(),args.boot.resolve(),args.approved_app_sha)
    output=args.output.resolve()
    if output.exists() or subprocess.run(['git','check-ignore','-q','--',str(output)]).returncode:
        raise ValueError('置备证据必须放新的Git忽略目录')
    output.mkdir(parents=True); restrict_directory(output)
    identity=json.loads(args.identity.read_text(encoding='utf-8')); anchor=json.loads(args.anchor.read_text(encoding='utf-8'))
    qualifications=json.loads(args.qualifications.read_text(encoding='utf-8'))
    credential=decrypt(args.credential); probe=None
    try:
        probe=Commander(args.jlink,args.probe_serial,output)
        if args.reset:
            verify_runtime(probe,candidate)
            symbol=json.loads((args.application/'build-receipt.json').read_text(encoding='utf-8'))['debugSymbols']['tl_retained_trace']
            if symbol['bytes']!=64: raise ValueError('候选启动标记尺寸错误')
            reset=reset_waiting(probe,candidate,symbol['address'])
            (output/'reset-receipt.json').write_text(json.dumps(reset,indent=2)+'\n',encoding='utf-8')
        receipt=provision(probe,candidate,identity,credential,anchor,qualifications,args.broker_ip,args.port,args.host_clock_uncertainty_ms)
        (output/'provision-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    finally:
        credential.clear()
        if probe: probe.close()
    print('新候选RAM置备及毫秒时间界限通过；未写Flash，未派发锁动作')
if __name__=='__main__': main()
