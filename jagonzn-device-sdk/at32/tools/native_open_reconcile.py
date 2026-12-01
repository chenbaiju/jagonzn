"""PC人工对账离线计划及严格执行器；不把旧OPEN改为成功，不自动恢复运行。"""
import json
import struct
import uuid
import zlib
from pathlib import Path
from native_pc_upgrade import sha,read_metadata
from native_probe import DEBUG_CONTROL

def active(image,start,magic,commit):
    rows=[]
    for index in range(2):
        p=image[start+index*1024:start+(index+1)*1024]
        if len(p)==1024 and struct.unpack_from('<I',p)[0]==magic and struct.unpack_from('<I',p,4)[0] and struct.unpack_from('<I',p,1016)[0]==zlib.crc32(p[:1016]) and struct.unpack_from('<I',p,1020)[0]==commit:
            rows.append((index,p))
    if not rows:raise ValueError('没有有效业务页')
    if len(rows)==2:
        delta=(struct.unpack_from('<I',rows[1][1],4)[0]-struct.unpack_from('<I',rows[0][1],4)[0])&0xffffffff
        if delta in (0,0x80000000):raise ValueError('业务页代际歧义')
        return rows[1] if delta<0x80000000 else rows[0]
    return rows[0]

def updated(page):
    p=bytearray(page);gen=(struct.unpack_from('<I',p,4)[0]+1)&0xffffffff
    struct.pack_into('<I',p,4,gen or 1);return p

def prepare(source_a,source_b,engine_result,evidence,probe_serial):
    if len(source_a)!=131072 or source_a!=source_b or len(engine_result)!=131072:raise ValueError('对账双备份不一致')
    row=read_metadata(source_a)
    if (row['state']!=2 or row['appSha256']!=evidence['candidateAppSha256'] or row['appSha256']!=sha(source_a[8192:8192+row['appBytes']]) or row['bootSha256']!=evidence['candidateBootSha256'] or row['bootSha256']!=sha(source_a[:8192])):raise ValueError('对账必须绑定已支持新状态的完整候选')
    command=evidence['command'];human=evidence['human'];count=evidence['observedCount'];before=evidence['countBefore']
    if (command['deviceId']!=evidence['deviceId'] or command['commandKey']!='openLock' or command['status']!='TIMED_OUT' or command.get('failureCode')!='RESPONSE_TIMEOUT' or not all(human.get(k) is True for k in ('unlockObserved','relockObserved')) or type(count) is not int or type(before) is not int or not 0<=before<0xffffffff or count!=before+1 or evidence['uartCount']!=count or evidence['shadowCount']!=count):raise ValueError('需要精确旧命令、人工开回锁及双来源计数证明')
    identity=uuid.UUID(command['id']);raw=identity.bytes
    if identity.version!=7 or not 1704067200<=evidence['controllerUtc']<=4102444799:raise ValueError('命令身份或锁控时间无效')
    ji,j=active(source_a,0x1f800,0x314a4c54,0x434a4c54);qi,q=active(source_a,0x1f000,0x31514c54,0x43514c54)
    n=struct.unpack_from('<I',j,8)[0];qn=struct.unpack_from('<I',q,8)[0]
    if n>15 or qn>9 or struct.unpack_from('<I',j,12)[0]!=3 or struct.unpack_from('<I',q,36)[0]!=3:raise ValueError('业务页格式不匹配')
    indexes=[i for i in range(n) if j[16+i*64:32+i*64]==raw]
    if len(indexes)!=1:raise ValueError('未找到唯一命令')
    index=indexes[0]
    if struct.unpack_from('<I',j,64+index*64)[0]!=2 or struct.unpack_from('<I',j,72+index*64)[0]!=0:raise ValueError('只允许指定UNKNOWN OPEN人工对账')
    known,old=struct.unpack_from('<II',q,12)
    if known!=1 or old not in (before,count) or evidence['controllerUtc']<struct.unpack_from('<I',q,32)[0]:raise ValueError('计数基线或锁控时间冲突')
    desired=bytearray(source_a);writes=[]
    if old!=count:
        p=updated(q);struct.pack_into('<I',p,16,count);struct.pack_into('<I',p,1016,zlib.crc32(p[:1016]))
        offset=0x1f000+(qi^1)*1024;desired[offset:offset+1024]=p;writes.append(dict(address=0x08000000+offset,bytes=1024,sha256=sha(p)))
    p=updated(j);struct.pack_into('<II',p,64+index*64,5,count);struct.pack_into('<I',p,1016,zlib.crc32(p[:1016]))
    offset=0x1f800+(ji^1)*1024;desired[offset:offset+1024]=p;writes.append(dict(address=0x08000000+offset,bytes=1024,sha256=sha(p)))
    if bytes(desired)!=engine_result:raise ValueError('PC计划与实际C存储规则不一致')
    if type(probe_serial) is not int or not 1<=probe_serial<=0xffffffff:raise ValueError('探针身份无效')
    report=dict(contractVersion='jagonzn-jg-m01-open-reconciliation/v1',sourceFlashSha256=sha(source_a),desiredFlashSha256=sha(desired),probeSerial=probe_serial,commandId=command['id'],deviceId=evidence['deviceId'],observedCount=count,sourceCount=qn,writes=writes,evidence=evidence,reviewApproved=False,flashExecuted=False,requiresFreshBackups=True,requiresIdleAndHumanApproval=True,oldCommandBecomesSuccess=False,oldEventSynthesized=False)
    return bytes(desired),report

def execute(probe,directory,output,approved_sha,*,lock_idle=False):
    if lock_idle is not True:raise ValueError('需要明确锁具及命令空闲确认')
    directory=Path(directory);output=Path(output)
    report=json.loads((directory/'reconciliation-plan.json').read_text(encoding='utf-8'))
    source=(directory/'source-restore-128k.bin').read_bytes();desired=(directory/'desired-readback-128k.bin').read_bytes()
    rebuilt,expected=prepare(source,source,desired,report['evidence'],report['probeSerial'])
    if report!=expected or approved_sha!=sha(rebuilt) or probe.serial!=report['probeSerial']:raise ValueError('人工批准摘要、计划或探针不匹配')
    result=dict(passed=False,flashExecuted=False,writes=[],resetExecuted=False,automaticRetry=False)
    try:
        debug=probe.read32(DEBUG_CONTROL);probe.write32(DEBUG_CONTROL,debug|0x100);probe.halt()
        a=probe.read(0x08000000,131072);b=probe.read(0x08000000,131072)
        (output/'fresh-before-1.bin').write_bytes(a);(output/'fresh-before-2.bin').write_bytes(b)
        if a!=source or a!=b:raise ValueError('维护前双备份变化，停止而不写入')
        for row in report['writes']:
            offset=row['address']-0x08000000;data=desired[offset:offset+1024]
            result['flashExecuted']=True;probe.write_flash(row['address'],data)
            if probe.read(row['address'],1024)!=data:raise ValueError('维护页读回失败，保持暂停，不自动重试')
            result['writes'].append(row)
        actual=probe.read(0x08000000,131072);(output/'actual-after-128k.bin').write_bytes(actual)
        if actual!=desired:raise ValueError('维护后整片不一致')
        result.update(passed=True,actualFlashSha256=sha(actual),debugBefore=debug,watchdogFreezeRetained=True,sourceCountPreserved=report['sourceCount'])
        return result
    finally:(output/'execution-receipt.json').write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
