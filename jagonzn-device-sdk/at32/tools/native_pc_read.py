"""PC/J-Link只读备份及候选发现；身份/配置读取不使用旧UDP明文接口。"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
from native_probe import Commander
from native_runtime import profile,verify_runtime
from private_output import restrict_directory

def read_info(probe,candidate,receipt):
    verify_runtime(probe,candidate)
    result=dict(appSha256=candidate['appSha256'],probeSerial=probe.serial,flashWritten=False,
                discovery='local-PC-probe',networkDiscoveryImplemented=False)
    for name,size in [('tl_board_phase',4),('tl_board_error',4),('tl_millis',4),('tl_board_ip',4)]:
        row=receipt['debugSymbols'][name]; address=row['address']
        if row['bytes']!=size or address&3 or not 0x20000000<=address or address+size>0x20007FC0:
            raise ValueError('发现符号超出候选RAM范围')
        data=probe.read(address,size)
        result[name]='.'.join(str(v) for v in data) if name=='tl_board_ip' else int.from_bytes(data,'little')
    config=candidate['addresses']['tl_ram_config']; ready=probe.read32(config)
    result['ramReady']=ready==0x544C4331
    if result['ramReady']:
        for name,offset in [('projectKey',85),('deviceKey',150),('clientId',215)]:
            data=probe.read(config+offset,65)
            if b'\0' not in data: raise ValueError('设备身份未终止')
            result[name]=data.split(b'\0',1)[0].decode('ascii')
    return result

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for key in ('output','jlink'): parser.add_argument('--'+key,type=Path,required=True)
    parser.add_argument('--probe-serial',type=int,required=True)
    for key in ('application','boot'): parser.add_argument('--'+key,type=Path)
    parser.add_argument('--approved-app-sha'); args=parser.parse_args()
    if any([args.application,args.boot,args.approved_app_sha]) and not all([args.application,args.boot,args.approved_app_sha]):
        raise ValueError('发现模式必须同时提供应用/Boot及已审查摘要')
    output=args.output.resolve(); sdk=Path(__file__).resolve().parents[1]
    if output.exists() or subprocess.run(['git','-C',str(sdk),'check-ignore','-q','--',str(output)]).returncode:
        raise ValueError('备份必须使用新的Git忽略目录')
    output.mkdir(parents=True); restrict_directory(output)
    probe=Commander(args.jlink,args.probe_serial,output)
    try:
        images=[]
        for number in (1,2):
            data=probe.read(0x08000000,131072); images.append(data)
            (output/f'main-flash-before-{number}.bin').write_bytes(data)
        if images[0]!=images[1]: raise ValueError('双备份不一致；保留原件，不进行写入')
        result=dict(passed=True,flashWritten=False,probeSerial=probe.serial,vtref=probe.voltage,
                    flashSha256=hashlib.sha256(images[0]).hexdigest(),doubleBackupMatched=True)
        if args.application:
            candidate=profile(args.application.resolve(),args.boot.resolve(),args.approved_app_sha)
            receipt=json.loads((args.application/'build-receipt.json').read_text(encoding='utf-8'))
            result['candidate']=read_info(probe,candidate,receipt)
        (output/'read-receipt.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    finally: probe.close()
    print('只读双备份/显式候选发现完成；未复位、未写Flash、未输出设备密钥')
if __name__=='__main__': main()
