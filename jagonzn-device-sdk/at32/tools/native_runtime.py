"""新候选的PC辅助RAM置备与业务确认；不使用07/09固定RAM地址。"""
import hashlib
import json
import os
from pathlib import Path
import struct
import time
from native_pc_upgrade import read_metadata
from runtime_config import config_blob,features_blob

CONFIG_READY=0x544C4331
FEATURE_READY=0x544C4631
CONFIRM_READY=0x544C4331

def profile(directory,boot_directory,approved_app_sha):
    receipt=json.loads((directory/'build-receipt.json').read_text(encoding='utf-8'))
    boot_receipt=json.loads((boot_directory/'build-receipt.json').read_text(encoding='utf-8'))
    app=(directory/'test-mqtt.bin').read_bytes(); boot=(boot_directory/'boot.bin').read_bytes()
    digest=lambda b:hashlib.sha256(b).hexdigest()
    if (receipt.get('layoutVersion')!=boot_receipt.get('layoutVersion') or receipt.get('layoutVersion') not in (2,3) or receipt.get('binarySha256')!=approved_app_sha or digest(app)!=approved_app_sha or
        not 8<=len(app)<=(81920 if receipt.get('layoutVersion')==3 else 65536) or not 8<=len(boot)<=8192 or digest(boot)!=boot_receipt.get('binarySha256') or
        receipt.get('bootBinarySha256')!=digest(boot) or receipt.get('bootAbiSha256')!=boot_receipt.get('bootAbiSha256')):
        raise ValueError('候选/Boot/共享ABI不一致')
    expected={'tl_ram_config':700,'tl_ram_features':104,'tl_ram_confirmation':36,'tl_board_phase':4}
    addresses={}
    for key,size in expected.items():
        row=receipt['debugSymbols'][key]; address=row['address']
        if row['bytes']!=size or address&3 or not 0x20000000<=address or address+size>0x20007FC0:
            raise ValueError('候选符号与RAM边界不一致')
        if any(address<hi and address+size>lo for lo,hi in addresses.values()): raise ValueError('RAM符号重叠')
        addresses[key]=(address,address+size)
    return dict(app=app,boot=boot+b'\xff'*(8192-len(boot)),addresses={k:v[0] for k,v in addresses.items()},
                appSha256=approved_app_sha,layoutVersion=receipt['layoutVersion'])

def verify_runtime(probe,candidate):
    image=probe.read(0x08000000,131072); row=read_metadata(image)
    if (row['state']!=2 or image[:8192]!=candidate['boot'] or row['appBytes']!=len(candidate['app']) or
        image[8192:8192+row['appBytes']]!=candidate['app'] or row['appSha256']!=candidate['appSha256'] or
        row['bootSha256']!=hashlib.sha256(candidate['boot']).hexdigest()):
        raise ValueError('实物不是指定已安装候选；禁止沿用旧地址')

def reset_waiting(probe,candidate,marker_address,*,timeout=10,monotonic=None,sleep=None):
    """显式复位后等新启动计数，旧RAM的phase=1不能证明新应用已完成清零。"""
    if marker_address!=0x20007FC0: raise ValueError('启动标记不是已登记保留区')
    monotonic=monotonic or time.monotonic; sleep=sleep or time.sleep
    # 本板显式复位不保证保留旧启动计数。使用应用main会清零的未占用保留字，
    # 同时核Magic/phase，避免仅凭旧phase=1或计数必须递增的假设继续写配置。
    cookie_address=marker_address+48; cookie=0x544C4252
    probe.write32(cookie_address,cookie)
    if probe.read32(cookie_address)!=cookie: raise ValueError('复位启动标记写后读回失败')
    probe.reset_run(); deadline=monotonic()+timeout
    while True:
        magic,count=struct.unpack('<II',probe.read(marker_address,8))
        if magic==0x4D303152 and probe.read32(cookie_address)==0 and probe.read32(candidate['addresses']['tl_board_phase'])==1 and probe.running():
            return dict(freshBootObserved=True,bootCount=count,startupCookieCleared=True,explicitReset=True)
        if monotonic()>=deadline: raise ValueError('显式复位后未出现新启动/等待配置标记；停止，不自动重试')
        sleep(.05)

def provision(probe,candidate,identity,credential,anchor,qualifications,broker_ip,port,
              host_uncertainty_ms,*,utc_ms=None,monotonic=None,entropy=None):
    utc_ms=utc_ms or (lambda:time.time_ns()//1000000); monotonic=monotonic or time.monotonic
    entropy=entropy or os.urandom
    if (identity['deviceId']!=credential['deviceId'] or identity['credentialId']!=credential['id'] or
        type(host_uncertainty_ms) is not int or not 0<=host_uncertainty_ms<qualifications['clock_uncertainty_ms']):
        raise ValueError('设备/凭据或宿主时间置信界限无效')
    if qualifications.get('owned_pages',4)!=(8 if candidate.get('layoutVersion',2)==3 else 4):
        raise ValueError('运行资格与候选独占页布局不匹配')
    features=features_blob(**qualifications)
    verify_runtime(probe,candidate); addresses=candidate['addresses']
    if not probe.running(): raise ValueError('CPU暂停；须明确受控复位，不自动恢复运行')
    config=addresses['tl_ram_config']; feature=addresses['tl_ram_features']; phase=addresses['tl_board_phase']
    if probe.read32(phase)!=1 or probe.read32(config)!=0 or probe.read32(feature)!=0:
        raise ValueError('仅允许等待置备的未就绪候选；配置变更需显式受控复位')
    kwargs=dict(project_key=identity['projectKey'],device_key=identity['deviceKey'],client_id=identity['clientId'],
                token=credential['plainSecret'],hostname=anchor['hostname'],broker_ip=broker_ip,port=port,
                ca_dn=bytes.fromhex(anchor['dn']),ca_point=bytes.fromhex(anchor['point']),entropy=entropy(32))
    blob=bytearray(config_blob(**kwargs,utc_ms=utc_ms())); ready_attempted=False
    try:
        probe.write_ram(feature,features); probe.write_ram(config,blob)
        if probe.read(feature,104)!=features or probe.read(config,700)!=blob or probe.read32(phase)!=1:
            raise ValueError('RAM未就绪字段读回不一致')
        # 大块写入/首次连接完成后才取时间；同一持久会话写最后时间和ready。
        started=monotonic(); stamped=utc_ms(); seconds,millis=divmod(stamped,1000)
        struct.pack_into('<I',blob,8,seconds); struct.pack_into('<H',blob,698,millis)
        probe.write_ram(config+8,blob[8:12]); probe.write_ram(config+698,blob[698:700])
        if probe.read(config,700)!=blob: raise ValueError('最后时间读回不一致')
        budget=qualifications['clock_uncertainty_ms']-host_uncertainty_ms
        if (monotonic()-started)*1000>=budget: raise ValueError('时间写入延迟超过允许偏差；ready保持0')
        ready_attempted=True; probe.write32(feature,FEATURE_READY); probe.write32(config,CONFIG_READY)
        # CPU可能立即消费ready；超过时间界限或写后核验失败时停止，不自动重试。
        if probe.read32(config)!=CONFIG_READY or probe.read32(feature)!=FEATURE_READY or not probe.running() or (monotonic()-started)*1000>=budget:
            raise ValueError('就绪写入/延迟界限未通过；人工复核后恢复')
        return dict(passed=True,flashWritten=False,appSha256=candidate['appSha256'],freshUtc=True,freshEntropy=True,
                    maximumClockErrorMs=host_uncertainty_ms+(monotonic()-started)*1000,automaticRetry=False)
    except BaseException:
        if ready_attempted: probe.halt()
        raise
    finally:
        blob[:]=b'\0'*len(blob); kwargs.clear()

def confirm_source(probe,candidate,generation,source_id,sequence,*,timeout=3):
    raw=bytes.fromhex(source_id.replace('-',''))
    if len(raw)!=16 or type(sequence) is not int or not 1<=sequence<=0xFFFFFFFF or not 0<=generation<=0xFFFFFFFF:
        raise ValueError('来源确认字段无效')
    address=candidate['addresses']['tl_ram_confirmation']
    if not probe.running(): raise ValueError('CPU暂停，不能提交来源确认')
    old=probe.read(address,36); ready,_,_=struct.unpack_from('<III',old)
    completed=struct.unpack_from('<I',old,32)[0]
    if ready or sequence<=completed: raise ValueError('确认邮箱忙或序号复用')
    blob=struct.pack('<III16siI',0,sequence,generation,raw,0,completed)
    probe.write_ram(address,blob)
    if probe.read(address,36)!=blob: raise ValueError('确认字段写后读回失败')
    probe.write32(address,CONFIRM_READY); end=time.monotonic()+timeout
    while time.monotonic()<end:
        result=probe.read(address,36)
        if struct.unpack_from('<I',result,32)[0]==sequence:
            code=struct.unpack_from('<i',result,28)[0]
            if code: raise ValueError(f'来源未释放，固件返回{code}；不自动重试')
            return dict(sourceRecordId=source_id,sequence=sequence,released=True)
        time.sleep(0.05)
    raise ValueError('来源确认超时；禁止猜测结果或自动重发')
