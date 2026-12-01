"""从历史DPAPI快照生成非执行的布局4审查目标；绝不连接或操作设备。"""
import argparse
import hashlib
import hmac
import ipaddress
import json
import secrets
import struct
import subprocess
from pathlib import Path
from cryptography.hazmat.primitives import serialization
from layout4_target_review import _open_config, candidate, compose
from local_ram_recovery import decrypt
from private_output import restrict_directory
from slib_install_plan import installation_segments, profile, protect


def prepare(args):
    out=args.output.resolve()
    sdk=Path(__file__).resolve().parents[1]
    if out.exists() or out.is_symlink() or subprocess.run(
            ['git','-C',str(sdk),'check-ignore','-q','--',str(out)]).returncode:
        raise ValueError('输出必须是新的Git忽略目录')
    source_sealed=decrypt(args.source_dpapi)
    try: source=bytes.fromhex(source_sealed['targetHex'])
    finally: source_sealed.clear()
    if hashlib.sha256(source).hexdigest()!=args.source_sha256:
        raise ValueError('历史快照摘要不匹配')
    boot,app=candidate(args.boot,args.app)
    spec=json.loads(args.public_config.read_text(encoding='utf-8'))
    old=source[0x1d000:0x1d120]
    if len(old)!=288: raise ValueError('缺少旧材料')
    reference=old[104:169].split(b'\0',1)[0].decode('ascii')
    token=old[169:233].decode('ascii')
    offset=struct.unpack_from('<i',old,250)[0]
    identity=old[8:40]
    new=profile(identity,reference,token,secrets.token_bytes(32),secrets.token_bytes(32),secrets.token_bytes(16),offset)
    sealed_signer=decrypt(args.time_signer)
    try:
        key=serialization.load_pem_private_key(sealed_signer['pem'].encode('ascii'),password=None)
    finally: sealed_signer.clear()
    point=key.public_key().public_bytes(serialization.Encoding.X962,serialization.PublicFormat.UncompressedPoint)
    del key
    expected=bytes.fromhex(json.loads(args.factory_plan.read_text(encoding='utf-8'))['timePublicKey'])
    if point!=expected: raise ValueError('授时签名公钥与历史工厂计划不匹配')
    segments=installation_segments(new,spec,point,secrets.token_bytes(12))
    domain=hmac.new(token.encode('ascii'),b'Jagonzn/JG-M01/command/v1'+spec['project'].encode('ascii')+
                    b'\0'+spec['device'].encode('ascii')+b'\0'+b'source-identity/v1','sha256').digest()
    target,report=compose(source,source,boot,app,segments,domain,
                          allow_endpoint_change=args.allow_endpoint_change,
                          clear_command_journal=args.clear_command_journal)
    if report['configChange']:
        old_plain=_open_config(source[0x17000:0x17800],old)
        new_plain=_open_config(target[0x17000:0x17800],new)
        report['endpointChange']={
            'allowed':True,'fields':report['configChange'],
            'oldIp':str(ipaddress.IPv4Address(old_plain[374:378])),
            'newIp':str(ipaddress.IPv4Address(new_plain[374:378]))}
    password=0
    while password in (0,0xffffffff): password=secrets.randbits(32)
    report['inputEvidence']='单份封存的历史安装目标，不是独立双读回或当前板端记录'
    report['sealedTarget']='target.dpapi'
    report['newSlibPasswordPrepared']=True
    report['currentBoardWriteAuthorizedByArtifact']=False
    out.mkdir(parents=True);restrict_directory(out)
    payload=json.dumps({'targetHex':target.hex(),'targetSha256':report['targetSha256'],'newSlibPassword':password,
                        'sourceSha256':report['sourceSha256']},separators=(',',':')).encode()
    (out/'target.dpapi').write_bytes(protect(payload))
    checked=decrypt(out/'target.dpapi')
    try:
        if hashlib.sha256(bytes.fromhex(checked['targetHex'])).hexdigest()!=report['targetSha256']:
            raise ValueError('DPAPI目标回读摘要不一致')
    finally: checked.clear()
    (out/'review.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print('历史快照审查目标已封存；不代表实时记录、恢复资格或可执行刷写')


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('source-dpapi','boot','app','public-config','time-signer','factory-plan','output'):
        p.add_argument('--'+name,type=Path,required=True)
    p.add_argument('--source-sha256',required=True)
    p.add_argument('--allow-endpoint-change',action='store_true',
                   help='仅允许已审查的Broker IPv4变化；其他配置字段仍必须一致')
    p.add_argument('--clear-command-journal',action='store_true',
                   help='仅清空0x1F800..0x20000命令日志页；保留来源队列、记录和身份/凭据')
    try: prepare(p.parse_args())
    except (ValueError,OSError,KeyError,TypeError,struct.error,subprocess.SubprocessError) as error:
        p.exit(2,str(error)+'\n')
