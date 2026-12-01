"""测试板显式受保护重建：通用内核先解除，加载器只接入已确认全空白的设备。"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
from at32_flash_protection import DEBUG
from layout4_install_execute import rebuild_and_protect
from layout4_native_install import DurableJournal, check_endpoints
from layout4_native_io import Layout4NativeIO
from layout4_rebuild import RebuildSession
from layout4_target_review import candidate, _open_config, config_diff
from layout4_unprotect import UnprotectSession
from local_ram_recovery import decrypt
from native_package import metadata
from native_probe import Commander
from private_output import restrict_directory


def sha(data): return hashlib.sha256(data).hexdigest()


def validate_materials(old, target, old_sha, new_sha, old_password, new_password,
                       allow_endpoint_change=False, endpoint=None,
                       command_journal_cleared=False, source_journal_sha=None, target_journal_sha=None):
    if len(old)!=0x20000 or len(target)!=0x20000 or sha(old)!=old_sha or sha(target)!=new_sha:
        raise ValueError('安装目标摘要不匹配')
    previous=old[0x1d000:0x1d120];current=target[0x1d000:0x1d120]
    if previous[8:40]!=current[8:40] or previous[104:234]!=current[104:234]:
        raise ValueError('设备身份或凭据域改变')
    for start,end in ((40,72),(72,104),(234,250)):
        if previous[start:end]==current[start:end]: raise ValueError('禁止复用已运行的随机材料')
    old_config=_open_config(old[0x17000:0x17800],previous)
    new_config=_open_config(target[0x17000:0x17800],current)
    change=config_diff(old_config,new_config)
    if change:
        if not (allow_endpoint_change and change=={'ip'} and endpoint and
                endpoint.get('fields')==['ip'] and endpoint.get('oldIp') and endpoint.get('newIp')):
            raise ValueError('本次维护不允许改变设备配置')
        import ipaddress
        if (str(ipaddress.IPv4Address(old_config[374:378]))!=endpoint['oldIp'] or
                str(ipaddress.IPv4Address(new_config[374:378]))!=endpoint['newIp']):
            raise ValueError('端点变更与审查回执不一致')
    if any(type(x) is not int or not 0<x<0xffffffff for x in (old_password,new_password)) or old_password==new_password:
        raise ValueError('保护密码无效或复用')
    if target[0x18800:0x19800]!=b'\xff'*4096:
        raise ValueError('新随机材料的初始计数不为空')
    if command_journal_cleared:
        if source_journal_sha is None or target_journal_sha is None:
            raise ValueError('命令日志清空缺少审查摘要')
        # 已安装目标若本身已是清空日志（第二次及以后重建），不再要求与历史源摘要相同。
        if old[0x1f800:0x20000]!=b'\xff'*0x800 and hashlib.sha256(old[0x1f800:0x20000]).hexdigest()!=source_journal_sha:
            raise ValueError('命令日志清空源摘要不匹配')
        if hashlib.sha256(target[0x1f800:0x20000]).hexdigest()!=target_journal_sha:
            raise ValueError('命令日志清空目标摘要不匹配')
        if target[0x1f800:0x20000]!=b'\xff'*0x800:
            raise ValueError('目标命令日志页未清空')
        if target[0x1f000:0x1f800]!=old[0x1f000:0x1f800]:
            raise ValueError('来源队列页在清日志时改变')


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('installed-target','review-dir','boot','app','previous-read','output','jlink'):
        parser.add_argument('--'+name,type=Path,required=True)
    parser.add_argument('--installed-sha',required=True);parser.add_argument('--target-sha',required=True)
    parser.add_argument('--execute',action='store_true');parser.add_argument('--lock-idle',action='store_true')
    args=parser.parse_args()
    if not args.execute or not args.lock_idle:raise ValueError('缺少本次执行及锁空闲确认')
    previous=decrypt(args.installed_target);fresh=decrypt(args.review_dir/'target.dpapi')
    review=json.loads((args.review_dir/'review.json').read_text(encoding='utf-8'))
    endpoint=review.get('endpointChange')
    try:
        old=bytes.fromhex(previous['targetHex']);target=bytes.fromhex(fresh['targetHex'])
        old_password=previous['newSlibPassword'];new_password=fresh['newSlibPassword']
        validate_materials(old,target,args.installed_sha,args.target_sha,old_password,new_password,
                           allow_endpoint_change=isinstance(endpoint,dict) and endpoint.get('allowed') is True,
                           endpoint=endpoint if isinstance(endpoint,dict) else None,
                           command_journal_cleared=review.get('commandJournalCleared') is True,
                           source_journal_sha=review.get('sourceCommandJournalSha256'),
                           target_journal_sha=review.get('targetCommandJournalSha256'))
    finally:previous.clear();fresh.clear()
    boot,app=candidate(args.boot,args.app);padded=boot.ljust(8192,b'\xff')
    if (review['targetSha256']!=args.target_sha or target[:8192]!=padded or
        target[8192:8192+len(app)]!=app or target[0x1e800:0x1ec00]!=metadata(app,b'',padded,4)):
        raise ValueError('新构建与实际目标不一致')
    before=json.loads(args.previous_read.read_text(encoding='utf-8'));uid=before['deviceUidSha256']
    if before['probeSerial']!=4025066983 or before['flashSizeRegister']!=128:raise ValueError('原设备回执不匹配')
    RebuildSession(None,target,args.target_sha,uid)
    check_endpoints((endpoint or {}).get('newIp','192.168.1.99') if isinstance(endpoint,dict) else '192.168.1.99')
    out=args.output.resolve();sdk=Path(__file__).resolve().parents[1]
    if out.exists() or out.is_symlink() or subprocess.run(['git','-C',str(sdk),'check-ignore','-q','--',str(out)]).returncode:
        raise ValueError('执行回执必须使用新的Git忽略目录')
    out.mkdir(parents=True);restrict_directory(out)
    journal=DurableJournal(out/'events.jsonl',args.target_sha)
    approval={'explicitUserAuthorization':True,'candidateAppSha256':sha(app),'measuredBoardVdd':3.364,'measuredJ2Vtref':3.746}
    probe=None;receipt={'passed':False,'targetSha256':args.target_sha,'installedBaseTargetSha256':args.installed_sha,
                         'currentProtectedDataExported':False,'postSnapshotTestDataLossAllowedByUser':True}
    try:
        probe=Commander(args.jlink,4025066983,out,flash_loader=False,reference_approval=approval)
        io=Layout4NativeIO(probe)
        probe.write32(DEBUG,io.read32(DEBUG)|0x300);probe.halt();probe.exchange(['RSetType 0'])
        unlock=UnprotectSession(io,uid,old_password);unlock.verify_before_erase()
        receipt['initialUob']=unlock.initial_uob
        journal.record('prepared');journal.record('erase-requested')
        unlock.disable_slib()
        if unlock.stage=='slib-disabled':
            unlock.disable_low_fap();receipt['explicitLowFapRemovalExecuted']=True
        else:receipt['explicitLowFapRemovalExecuted']=False
        if unlock.stage!='unprotected' or io.read_flash(0,0x20000)!=b'\xff'*0x20000:
            raise RuntimeError('未核定整片解除及擦除态，禁止选择加载器')
        journal.record('unprotected');probe.close();probe=None
        probe=Commander(args.jlink,4025066983,out,flash_loader=True,reference_approval=approval)
        io=Layout4NativeIO(probe)
        probe.write32(DEBUG,io.read32(DEBUG)|0x300);probe.halt()
        receipt.update(rebuild_and_protect(io,target,args.target_sha,uid,new_password,journal.record))
        receipt['passed']=True
    except Exception as error:
        receipt['errorClass']=type(error).__name__;receipt['error']=str(error)
        raise
    finally:
        journal.close()
        try:
            if probe is not None:probe.close()
        finally:
            (out/'receipt.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print('重建完成，等待断开SWD后完整断电；随后只从认证网络日志核验。')


if __name__=='__main__':main()
