"""构造不可执行的布局4历史快照审查目标；真实目标必须由调用方封存。

本模块没有探针、擦除或写入入口；不证明输入反映当前实板，也不授予安装资格。
"""
import hashlib
import json
import struct
import zlib
from pathlib import Path
from layout4_migration_review import review
from native_package import metadata
from outbox_migration_review import active_outbox
from slib_install_plan import seed_envelope, store_page
from cryptography.hazmat.primitives.ciphers.aead import AESGCM


def _sha(value):
    return hashlib.sha256(value).hexdigest()


def candidate(boot_dir, app_dir):
    """仅接受同一ABI的实验构建，不能将此结果视为安装资格。"""
    b=Path(boot_dir); a=Path(app_dir)
    br=json.loads((b/'build-receipt.json').read_text(encoding='utf-8'))
    ar=json.loads((a/'build-receipt.json').read_text(encoding='utf-8'))
    boot=(b/'boot.bin').read_bytes(); app=(a/'test-mqtt.bin').read_bytes(); abi=(b/'shared.symdefs').read_bytes()
    for receipt,image in ((br,boot),(ar,app)):
        if (receipt.get('layoutVersion')!=4 or receipt.get('notFlashable') is not True or
                receipt.get('linkExit')!=0 or receipt.get('axfHexBinIdentical') is not True or
                receipt.get('applicationBytes')!=len(image) or receipt.get('binarySha256')!=_sha(image)):
            raise ValueError('实验构建回执或制品不一致')
    if (ar.get('autonomousStartupEnabled') is not True or ar.get('realBoardProviderSupplied') is not True or
            ar.get('bootBinarySha256')!=_sha(boot) or ar.get('bootAbiSha256')!=_sha(abi) or
            br.get('bootAbiSha256')!=_sha(abi)):
        raise ValueError('布局4启动供应或共享ABI未绑定')
    sources=ar.get('sourceInputs'); boot_sources=br.get('sourceSha256')
    if not isinstance(sources,list) or not sources or not isinstance(boot_sources,dict) or not boot_sources:
        raise ValueError('缺少完整源文件绑定')
    for row in sources:
        path=Path(row['path'])
        if not path.is_file() or _sha(path.read_bytes())!=row['sha256']:
            raise ValueError('应用构建源文件发生变化')
    for path,digest in boot_sources.items():
        p=Path(path)
        if not p.is_file() or _sha(p.read_bytes())!=digest:
            raise ValueError('Boot构建源文件发生变化')
    return boot,app


def _config_payload(bank, identity):
    valid=[]
    for i in (0,1024):
        p=bank[i:i+1024]
        if len(p)!=1024: raise ValueError('配置银行长度错误')
        magic,version,generation,size=struct.unpack_from('<4I',p)
        if (magic==0x31474643 and version==1 and 0<size<=960 and p[16:48]==identity and
                struct.unpack_from('<I',p,1020)[0]==0x54494d43 and
                struct.unpack_from('<I',p,1016)[0]==zlib.crc32(p[:1016]) and
                p[48+size:1016]==b'\xff'*(1016-48-size)):
            valid.append((generation,p[48:48+size]))
    if not valid: raise ValueError('配置没有有效身份页')
    if len(valid)==2:
        delta=(valid[1][0]-valid[0][0])&0xffffffff
        if delta in (0,0x80000000): raise ValueError('配置页代际歧义')
        return valid[1 if delta<0x80000000 else 0][1]
    return valid[0][1]


def _open_config(bank, profile):
    envelope=_config_payload(bank,profile[8:40])
    if (len(envelope)!=836 or envelope[:8]!=b'TLCE\x01\x00\x44\x03' or
            envelope[20:52]!=profile[8:40] or not any(envelope[8:20])):
        raise ValueError('配置封套格式错误')
    try:
        return AESGCM(profile[40:72]).decrypt(envelope[8:20],envelope[52:],envelope[:52])
    except Exception as error:
        raise ValueError('配置认证失败') from error


def _config_fields(wire):
    """解析已认证配置明文；仅用于比较，不改变字段含义。"""
    if len(wire)!=768: raise ValueError('配置明文长度错误')
    return {'prefix':wire[:8],'time_port':wire[8:10],'hostname':wire[16:80],
            'project':wire[81:146],'device':wire[146:211],'client_id':wire[211:276],
            'reference':wire[276:341],'model':wire[341:374],'ip':wire[374:378],
            'port':wire[378:380],'ca_dn_len':wire[380:382],'ca_dn':wire[382:638],
            'ca_point':wire[638:703],'time_public':wire[703:768]}

def config_diff(old,new):
    """返回配置字段差异；相同字节不解析，兼容既有合成测试。"""
    if old==new: return set()
    a,b=_config_fields(old),_config_fields(new)
    return {key for key in a if a[key]!=b[key]}

def compose(source, second, boot, app, segments, expected_source_identity,
            allow_endpoint_change=False, clear_command_journal=False):
    pages, records = review(source, second)
    if (len(expected_source_identity)!=32 or
            active_outbox(source)[1]['identityDigest']!=expected_source_identity.hex()):
        raise ValueError('原记录身份域不匹配')
    if not 8 <= len(boot) <= 8192 or not 8 <= len(app) <= 0x15000:
        raise ValueError('Boot或应用超出布局4容量')
    for image, low, high in ((boot,0x08000000,0x08002000),(app,0x08002000,0x08017000)):
        sp, reset = struct.unpack_from('<II',image)
        if not 0x20000000 < sp <= 0x20007fc0 or sp & 7 or not reset & 1 or not low <= reset & ~1 < min(high,low+len(image)):
            raise ValueError('Boot或应用向量越界')
    required = {'configuration':2048,'early_sources':2048,'seed_state_candidate':2048,
                'monotonic_candidate':4096,'slib_instruction':1024,'slib_data':1024}
    if set(segments)!=set(required) or any(len(segments[k])!=v for k,v in required.items()):
        raise ValueError('工厂分区集合或长度错误')
    old=source[0x1d000:0x1d120]; new=segments['slib_data'][:288]
    for profile in (old,new):
        if (profile[:8]!=b'TLSV\x02\x00\x20\x01' or
                struct.unpack_from('<I',profile,284)[0] != zlib.crc32(profile[:284])):
            raise ValueError('受保护材料格式或CRC错误')
    if old[8:40]!=new[8:40] or old[104:234]!=new[104:234]:
        raise ValueError('配置身份、凭据槽或设备令牌改变')
    if old[40:72]==new[40:72] or old[72:104]==new[72:104] or old[234:250]==new[234:250]:
        raise ValueError('重建必须使用全新的配置密钥、种子和工厂nonce')
    for field in (new[40:72],new[72:104],new[234:250]):
        if not any(field) or all(x==255 for x in field): raise ValueError('新密钥、种子或nonce无效')
    old_config=_open_config(source[0x17000:0x17800],old)
    new_config=_open_config(segments['configuration'],new)
    config_change=config_diff(old_config,new_config)
    if config_change and not (allow_endpoint_change and config_change=={'ip'}):
        raise ValueError('重封装配置内容与原始配置不一致')
    if segments['seed_state_candidate']!=store_page(new[8:40],seed_envelope(new))+b'\xff'*1024:
        raise ValueError('初始种子页未绑定新材料')
    if segments['monotonic_candidate']!=b'\xff'*4096 or segments['slib_instruction']!=b'\xff'*1024:
        raise ValueError('新计数和sLib指令页必须为空')
    if segments['slib_data'][288:]!=b'\xff'*(1024-288):
        raise ValueError('sLib材料尾部不为空')
    # 早期来源继续属于原设备/模型域；保存旧双页，不以空新页覆盖。
    domain=segments['early_sources'][16:48]
    valid_early=False
    for i in (0,1024):
        p=source[0x17800+i:0x17c00+i]
        if (len(p)==1024 and struct.unpack_from('<I',p,0)[0]==0x31474643 and
                struct.unpack_from('<I',p,1020)[0]==0x54494d43 and
                struct.unpack_from('<I',p,1016)[0]==zlib.crc32(p[:1016])):
            if p[16:48]!=domain: raise ValueError('早期来源身份域不一致')
            valid_early=True
    if not valid_early: raise ValueError('历史早期来源缺少有效页')
    target=bytearray(source); padded_boot=boot.ljust(8192,b'\xff')
    target[:8192]=padded_boot
    target[0x2000:0x17000]=app.ljust(0x15000,b'\xff')
    for index,page in enumerate(pages): target[0x19800+index*1024:0x19c00+index*1024]=page
    for name,start in (('configuration',0x17000),('seed_state_candidate',0x18000),
                       ('monotonic_candidate',0x18800),('slib_instruction',0x1cc00),('slib_data',0x1d000)):
        target[start:start+len(segments[name])]=segments[name]
    target[0x1e800:0x1f000]=metadata(app,b'',padded_boot,4)+b'\xff'*1024
    if target[0x17800:0x18000]!=source[0x17800:0x18000]:
        raise ValueError('原始早期来源改变')
    if target[0x1f000:0x1f800]!=source[0x1f000:0x1f800]:
        raise ValueError('原始来源队列页改变')
    if clear_command_journal:
        target[0x1f800:0x20000]=b'\xff'*0x800
        if target[0x1f800:0x20000]!=b'\xff'*0x800:
            raise ValueError('命令日志页清空失败')
    elif target[0x1f800:0x20000]!=source[0x1f800:0x20000]:
        raise ValueError('原始命令日志页改变')
    source_journal_sha=_sha(source[0x1f800:0x20000])
    target_journal_sha=_sha(target[0x1f800:0x20000])
    target=bytes(target)
    return target, dict(schema='TL-LAYOUT4-SNAPSHOT-TARGET-REVIEW/1',
        sourceSha256=_sha(source),targetSha256=_sha(target),bootSha256=_sha(padded_boot),
        applicationSha256=_sha(app),applicationBytes=len(app),records=records,
        oldEarlyPagesSha256=_sha(source[0x17800:0x18000]),
        oldBusinessPagesSha256=_sha(source[0x1f000:]),newKeySeedAndNonce=True,
        configChange=sorted(config_change),
        commandJournalCleared=bool(clear_command_journal),
        sourceCommandJournalSha256=source_journal_sha,
        targetCommandJournalSha256=target_journal_sha,
        sourceCurrentPhysicalStateVerified=False,executable=False,flashExecuted=False,
        recoveryQualified=False,note='历史快照审查目标，尚未证明实时来源、安装或中断恢复')
