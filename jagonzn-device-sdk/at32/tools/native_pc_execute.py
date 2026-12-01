"""执行已审查的PC辅助计划；命令行必须明确指定批准的完整目标摘要和锁空闲。"""
import argparse
import json
from pathlib import Path
import struct
import subprocess
from native_pc_upgrade import sha,read_metadata,APP_END
from native_probe import Commander,DEBUG_CONTROL
from private_output import restrict_directory

def validate_plan(directory,approved_sha):
    report=json.loads((directory/'pc-upgrade-plan.json').read_text(encoding='utf-8'))
    desired=(directory/'desired-readback-128k.bin').read_bytes()
    source=(directory/'source-restore-128k.bin').read_bytes()
    if (report.get('contractVersion')!='jagonzn-jg-m01-pc-upgrade-plan/v1' or len(desired)!=131072 or len(source)!=131072 or
        sha(desired)!=approved_sha or report.get('desiredFlashSha256')!=approved_sha or
        sha(source)!=report.get('sourceFlashSha256') or desired[APP_END:]!=source[APP_END:]):
        raise ValueError('批准摘要/计划/恢复原件不一致')
    row=read_metadata(desired)
    if (row['state']!=2 or row['appSha256']!=sha(desired[8192:8192+row['appBytes']]) or
        row['bootSha256']!=sha(desired[:8192]) or row['compressedSha256']!=sha(desired[0x12000:0x12000+row['compressedBytes']])):
        raise ValueError('计划的完整元数据不一致')
    from firmware_codec import decode
    if row.get('layoutVersion',2)==2 and decode(desired[0x12000:0x12000+row['compressedBytes']],row['appBytes'])!=desired[8192:8192+row['appBytes']]:
        raise ValueError('升级缓存和应用不一致')
    expected=[]
    if source[:8192]!=desired[:8192]: expected.append(dict(name='boot',address=0x08000000,bytes=8192,sha256=sha(desired[:8192])))
    try: source_metadata=read_metadata(source)
    except ValueError: source_metadata={}
    if source_metadata.get('layoutVersion')==3 or report.get('preservedReliabilityStorage') is True:
        if row.get('layoutVersion')!=3 or desired[0x16000:0x1E800]!=source[0x16000:0x1E800]:
            raise ValueError('不得覆盖可靠性存储分区')
        expected.append(dict(name='application-pc3',address=0x08002000,bytes=0x14000,sha256=sha(desired[8192:0x16000])))
        expected.append(dict(name='metadata-pc3',address=0x0801E800,bytes=2048,sha256=sha(desired[0x1E800:APP_END])))
    else:
        expected.append(dict(name='application-cache-metadata',address=0x08002000,bytes=APP_END-8192,sha256=sha(desired[8192:APP_END])))
    if report.get('writes')!=expected: raise ValueError('写入清单超出批准范围')
    return source,desired,report

def execute(probe,directory,output,approved_sha):
    source,desired,plan=validate_plan(directory,approved_sha)
    if probe.serial!=plan['probeSerial']: raise ValueError('探针与审查计划不一致')
    report=dict(passed=False,flashExecuted=False,hardwareQualified=False,approvedDesiredSha256=approved_sha,
                sourceFlashSha256=sha(source),probeSerial=probe.serial,writes=[])
    debug=None
    try:
        # 仅暂停期间冻结IWDG；原值在成功复位前恢复。错误后保持暂停，避免损坏应用启动。
        debug=probe.read32(DEBUG_CONTROL); probe.write32(DEBUG_CONTROL,debug|0x100); probe.halt()
        first=probe.read(0x08000000,131072); (output/'fresh-before-1.bin').write_bytes(first)
        second=probe.read(0x08000000,131072); (output/'fresh-before-2.bin').write_bytes(second)
        if first!=second or first!=source: raise ValueError('新鲜双备份不匹配计划；零Flash写入，重新审查')
        # 应用/缓存/元数据先写，Boot最后写；统一整片读回通过后才允许复位。
        ordered=sorted(plan['writes'],key=lambda row:row['address']==0x08000000)
        for row in ordered:
            offset=row['address']-0x08000000; data=desired[offset:offset+row['bytes']]
            report['flashExecuted']=True
            probe.write_flash(row['address'],data)
            if probe.read(row['address'],len(data))!=data: raise ValueError('分区写后读回失败')
            report['writes'].append(row)
        actual=probe.read(0x08000000,131072); (output/'actual-after-128k.bin').write_bytes(actual)
        if actual!=desired: raise ValueError('整片读回不一致；停止，不自动重试/复位')
        # Flash加载器可能改变暂停状态；再次暂停，并保留暂停期间的看门狗冻结。
        probe.write32(DEBUG_CONTROL,debug|0x100); probe.halt()
        if probe.running(): raise ValueError('写后CPU未保持暂停；停止，不复位')
        report.update(passed=True,actualFlashSha256=sha(actual),businessPagesPreserved=True,resetExecuted=False,
                      cpuHalted=True,watchdogFreezeRetained=True)
        return report
    finally:
        (output/'execution-receipt.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--plan',type=Path,required=True); parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--jlink',type=Path,required=True); parser.add_argument('--approved-desired-sha',required=True)
    parser.add_argument('--execute',action='store_true'); parser.add_argument('--lock-idle',action='store_true')
    args=parser.parse_args()
    if not args.execute or not args.lock_idle: raise ValueError('需要明确执行批准与锁/命令空闲确认')
    _,_,plan=validate_plan(args.plan.resolve(),args.approved_desired_sha)
    output=args.output.resolve(); sdk=Path(__file__).resolve().parents[1]
    if output.exists() or subprocess.run(['git','-C',str(sdk),'check-ignore','-q','--',str(output)]).returncode:
        raise ValueError('新鲜恢复证据必须使用新的Git忽略目录')
    output.mkdir(parents=True); restrict_directory(output)
    probe=Commander(args.jlink,plan['probeSerial'],output,flash_loader=True)
    try: execute(probe,args.plan.resolve(),output,args.approved_desired_sha)
    finally: probe.close()
    print('分区/整片读回完成，CPU保持暂停；按统一测试方案显式复位并置备，不自动执行锁动作')
if __name__=='__main__': main()
