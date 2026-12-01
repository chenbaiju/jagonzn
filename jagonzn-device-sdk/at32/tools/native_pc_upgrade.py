"""准备PC/J-Link辅助升级或同镜像恢复计划；不连接探针、不执行Flash写入。"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import zlib
from firmware_codec import decode
from private_output import restrict_directory
from outbox_migration_review import active_outbox, declared_formats

def sha(data): return hashlib.sha256(data).hexdigest()
APP_END=0x1F000
META=0x1E800

def read_metadata(image):
    rows=[]
    for index in range(2):
        page=image[META+index*1024:META+(index+1)*1024]
        if len(page)!=1024: raise ValueError('主Flash长度无效')
        magic,format_id,abi,generation,state,app_size,compressed_size=struct.unpack_from('<7I',page)
        crc,commit=struct.unpack_from('<2I',page,1016)
        geometry=(format_id==2 and state in (1,2,3,4) and 8<=app_size<=65536 and 0<compressed_size<=51200) or \
                 (format_id==3 and state==2 and 8<=app_size<=81920 and compressed_size==0)
        if (magic==0x32554C54 and geometry and abi==1 and generation and
            commit==0x43554C54 and crc==zlib.crc32(page[:1016])):
            rows.append(dict(page=index,generation=generation,state=state,appBytes=app_size,compressedBytes=compressed_size,
                             appSha256=page[28:60].hex(),compressedSha256=page[60:92].hex(),bootSha256=page[92:124].hex()))
            if format_id==3: rows[-1]['layoutVersion']=3
    if not rows: raise ValueError('没有有效v2元数据；禁止猜测布局')
    if len(rows)==2:
        delta=(rows[1]['generation']-rows[0]['generation'])&0xFFFFFFFF
        if delta in (0,0x80000000): raise ValueError('元数据代际歧义')
        return rows[1] if delta<0x80000000 else rows[0]
    return rows[0]

def validate_package(image,review):
    if len(image)!=0x20000 or review.get('layoutVersion') not in (2,3) or sha(image)!=review.get('packageSha256'):
        raise ValueError('候选审查包不一致')
    row=read_metadata(image)
    if row['state']!=2 or row['bootSha256']!=sha(image[:8192]): raise ValueError('候选Boot/状态不一致')
    app=image[8192:8192+row['appBytes']]; cache=image[0x12000:0x12000+row['compressedBytes']]
    if row['appSha256']!=sha(app) or row['compressedSha256']!=sha(cache) or (row.get('layoutVersion',2)==2 and decode(cache,len(app))!=app):
        raise ValueError('候选应用/缓存完整性错误')
    if row.get('layoutVersion',2)!=review.get('layoutVersion',2): raise ValueError('审查与元数据布局不匹配')
    declared_formats(review,row['appSha256'])
    return row

def plan(image,review,target_a,target_b,*,mode,probe_serial,previous_plan=None):
    candidate=validate_package(image,review)
    if len(target_a)!=0x20000 or target_a!=target_b: raise ValueError('目标128KB双读回不一致')
    if type(probe_serial) is not int or not -2147483648<=probe_serial<=4294967295 or not probe_serial&0xFFFFFFFF:
        raise ValueError('探针序号无效')
    source=None
    if mode=='migration':
        if sha(target_a)!=review.get('originalBackupSha256'): raise ValueError('原布局目标已改变；必须重新绑定审查包和恢复备份')
        if target_a[APP_END:]!=b'\xff'*4096: raise ValueError('原尾部不是空白；禁止隐式清理未解释数据')
    elif mode=='update':
        source=read_metadata(target_a)
        if (source['state']!=2 or source['bootSha256']!=sha(target_a[:8192]) or
            source['appSha256']!=sha(target_a[8192:8192+source['appBytes']])):
            raise ValueError('目标不是完整已安装应用；须走显式同镜像恢复')
    elif mode=='recover':
        if (not previous_plan or previous_plan.get('contractVersion')!='jagonzn-jg-m01-pc-upgrade-plan/v1' or
            previous_plan.get('candidatePackageSha256')!=sha(image) or previous_plan.get('probeSerial')!=(probe_serial&0xFFFFFFFF)):
            raise ValueError('恢复必须绑定原安装计划、同一候选和探针；不能改镜像重试')
        try: source=read_metadata(target_a)
        except ValueError: source=None
    else: raise ValueError('操作只能是migration/update/recover')
    # 保留业务页不等于旧应用能读取它；更新与同候选恢复均须核格式能力。
    outbox_format=None
    if target_a[APP_END:APP_END+2048]!=b'\xff'*2048:
        _,outbox=active_outbox(target_a)
        outbox_format=outbox['format']
        if outbox_format not in declared_formats(review,candidate['appSha256']):
            raise ValueError('候选不支持当前来源格式；禁止降级覆盖或清空来源')
    desired=bytearray(image)
    # 永不将候选的空队列覆盖现有来源/命令日志，J-Link写入范围也完全避开这四页。
    desired[APP_END:]=target_a[APP_END:]
    preserve_reliability=(source is not None and source.get('layoutVersion')==3) or (
        mode=='recover' and (previous_plan.get('preservedReliabilityStorage') is True or
            (previous_plan.get('sourceMetadata') or {}).get('layoutVersion')==3))
    if preserve_reliability:
        if candidate.get('layoutVersion')!=3: raise ValueError('不能降级覆盖可靠性存储分区')
        desired[0x16000:META]=target_a[0x16000:META]
    elif candidate.get('layoutVersion')==3 and outbox_format is not None:
        selected,_=active_outbox(target_a)
        empty=bytearray(target_a[APP_END+selected*1024:APP_END+(selected+1)*1024])
        struct.pack_into('<I',empty,8,0);empty[80:944]=b'\xff'*(944-80)
        for bank_start in (0x16000,0x16800):
            for index in range(2):
                struct.pack_into('<I',empty,4,index+1)
                struct.pack_into('<I',empty,1016,zlib.crc32(empty[:1016]))
                desired[bank_start+index*1024:bank_start+(index+1)*1024]=empty

    generation=(source['generation']+1)&0xFFFFFFFF if source else 1
    if not generation: generation=1
    selected=(source['page']^1) if source else 0
    if source: desired[META:APP_END]=target_a[META:APP_END]
    page=bytearray(image[META:META+1024]); struct.pack_into('<I',page,12,generation)
    struct.pack_into('<I',page,1016,zlib.crc32(page[:1016]))
    desired[META+selected*1024:META+(selected+1)*1024]=page
    writes=[]
    if target_a[:8192]!=desired[:8192]: writes.append(dict(name='boot',address=0x08000000,bytes=8192,sha256=sha(desired[:8192])))
    if preserve_reliability:
        writes.append(dict(name='application-pc3',address=0x08002000,bytes=0x14000,sha256=sha(desired[8192:0x16000])))
        writes.append(dict(name='metadata-pc3',address=0x0801E800,bytes=2048,sha256=sha(desired[META:APP_END])))
    else:
        writes.append(dict(name='application-cache-metadata',address=0x08002000,bytes=APP_END-8192,sha256=sha(desired[8192:APP_END])))
    result=dict(contractVersion='jagonzn-jg-m01-pc-upgrade-plan/v1',mode=mode,probeSerial=probe_serial&0xFFFFFFFF,
                candidatePackageSha256=sha(image),sourceFlashSha256=sha(target_a),desiredFlashSha256=sha(desired),
                preservedBusinessPagesSha256=sha(target_a[APP_END:]),appSha256=candidate['appSha256'],
                bootSha256=candidate['bootSha256'],writes=writes,sourceMetadata=source,
                installedMetadata=dict(page=selected,generation=generation),flashExecuted=False,hardwareQualified=False,
                executableWriteScriptProduced=False,fullFeatureImplemented=review.get('fullFeatureImplemented') is True,
                reviewApproved=False,requiresFreshBackups=True,
                preservedOutboxFormat=outbox_format,
                preservedReliabilityStorage=bool(preserve_reliability),
                requiredBeforeExecution=['full feature review','current probe/board/VTref proof','fresh matching backups',
                    'lock idle and command activity stopped','qualified AT32 Flash loader','post-write full readback',
                    'same Boot ABI and app/cache hashes','new RAM provision with fresh UTC/entropy'],
                interruptedWrite='stop; no automatic retry or reset; explicit same-candidate recovery with this plan',
                restore='retain fresh complete source image; export any later business pages before historical rollback')
    return bytes(desired),result

def prepare(args):
    package=args.package.resolve(); output=args.output.resolve()
    if output.exists() or output.is_symlink(): raise ValueError('输出必须是新目录')
    sdk=Path(__file__).resolve().parents[1]
    if subprocess.run(['git','-C',str(sdk),'check-ignore','-q','--',str(output)]).returncode:
        raise ValueError('包含目标恢复原件的计划必须放Git忽略目录')
    image=(package/'native-review-128k.bin').read_bytes(); review=json.loads((package/'package-review.json').read_text(encoding='utf-8'))
    target=args.target_a.read_bytes(); previous=json.loads(args.previous_plan.read_text(encoding='utf-8')) if args.previous_plan else None
    desired,report=plan(image,review,target,args.target_b.read_bytes(),mode=args.mode,probe_serial=args.probe_serial,previous_plan=previous)
    output.mkdir(parents=True)
    restrict_directory(output)
    for name,data in (('source-restore-128k.bin',target),('desired-readback-128k.bin',desired),
                      ('boot-region.bin',desired[:8192]),('application-cache-metadata.bin',desired[8192:APP_END]),
                      ('preserved-business-pages.bin',target[APP_END:])):
        (output/name).write_bytes(data)
        if (output/name).read_bytes()!=data: raise ValueError('计划制品写后读回失败')
    report['plannerSha256']=sha(Path(__file__).read_bytes())
    (output/'pc-upgrade-plan.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print('PC辅助计划已准备：分离Boot与应用/缓存/元数据，业务四页保留；未生成执行脚本或连接探针')

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('package','target-a','target-b','output'): parser.add_argument('--'+name,type=Path,required=True)
    parser.add_argument('--mode',choices=('migration','update','recover'),required=True)
    parser.add_argument('--probe-serial',type=int,required=True); parser.add_argument('--previous-plan',type=Path)
    try: prepare(parser.parse_args())
    except (ValueError,OSError,KeyError,TypeError,struct.error) as error: parser.exit(2,str(error)+'\n')
