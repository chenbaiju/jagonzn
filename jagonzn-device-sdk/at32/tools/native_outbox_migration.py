"""v5来源离线迁移/同计划恢复审查；没有探针或Flash执行入口。"""
import argparse
import json
import re
import struct
import subprocess
import uuid
import zlib
from pathlib import Path
from native_pc_upgrade import validate_package, sha
from outbox_migration_review import active_outbox, declared_formats, version_valid
from private_output import restrict_directory

SDK = Path(__file__).resolve().parents[1]


def document_sha(value):
    return sha(json.dumps(value, sort_keys=True, separators=(',', ':'), ensure_ascii=False).encode('utf-8'))


def plan(first, second, engine_result, package, package_review, identity, probe_serial, engine_sha):
    if len(first) != 131072 or first != second or len(engine_result) != 131072:
        raise ValueError('迁移必须绑定一致的128KB双备份及C引擎结果')
    if type(probe_serial) is not int or not 1 <= probe_serial <= 0xFFFFFFFF:
        raise ValueError('探针身份无效')
    if not isinstance(engine_sha, str) or re.fullmatch('[0-9a-f]{64}', engine_sha) is None:
        raise ValueError('缺少离线C引擎摘要')
    candidate = validate_package(package, package_review)
    current = validate_package(first, dict(package_review, packageSha256=sha(first)))
    if (current['appSha256'], current['bootSha256']) != (candidate['appSha256'], candidate['bootSha256']):
        raise ValueError('迁移只能在已安装的同一候选上规划')
    cap = package_review.get('outboxCompatibility')
    source_sha = sha((SDK/'src/jagonzn_lock_outbox.c').read_bytes())
    if 5 not in declared_formats(package_review, candidate['appSha256']) or cap.get('sourceSha256') != source_sha:
        raise ValueError('候选缺少与当前迁移引擎源码绑定的v5读取能力')
    selected, active = active_outbox(first)
    if active['format'] not in (3, 4) or not active['count']:
        raise ValueError('仅支持非空v3/v4首次模型迁移，v5槽推进未开放')
    if active['format'] not in declared_formats(package_review,candidate['appSha256']):
        raise ValueError('候选必须同时支持迁移前后两种来源格式')
    target = identity.get('targetModelVersion')
    if not version_valid(target) or target == active['modelVersion']:
        raise ValueError('需要明确不同的目标模型版本')
    for key in ('projectId', 'deviceId'):
        try:
            value = uuid.UUID(identity[key])
        except (KeyError, ValueError, TypeError, AttributeError) as error:
            raise ValueError('设备/项目身份无效') from error
        if value.version != 7 or str(value) != identity[key]:
            raise ValueError('设备/项目身份必须是规范UUIDv7')
    if (identity.get('sourceIdentityDigest') != active['identityDigest'] or
            active['identityDigest'] == '00'*32 or identity.get('sourceModelVersion') != active['modelVersion']):
        raise ValueError('来源设备密钥域或原模型不匹配')
    # 独立检查C引擎结果的全部字节；仅允许构造非活动来源页，不借用其他区域。
    old = first[0x1F000 + selected*1024:0x1F400 + selected*1024]
    page = bytearray(b'\xff'*1024)
    page[:40] = old[:40]
    struct.pack_into('<I', page, 4, (active['generation'] + 1) & 0xFFFFFFFF or 1)
    struct.pack_into('<I', page, 36, 5)
    page[40:73] = old[40:73]
    model = target.encode('ascii') + b'\0'
    page[40:40+len(model)] = model
    page[76:80+active['count']*96] = old[76:80+active['count']*96]
    page[944:976] = old[944:976]
    page[976:988] = old[976:988] if active['format'] == 4 else bytes(12)
    struct.pack_into('<3H', page, 988, *(int(v) for v in active['modelVersion'].split('.')))
    struct.pack_into('<II', page, 1016, zlib.crc32(page[:1016]), 0x43514C54)
    offset = 0x1F000 + (selected ^ 1)*1024
    desired = bytearray(first)
    desired[offset:offset+1024] = page
    if bytes(desired) != engine_result:
        raise ValueError('C引擎结果越过单页范围或未保留来源原件')
    _, after = active_outbox(engine_result)
    if after['sources'] != active['sources'] or after['legacyModelVersion'] != active['modelVersion']:
        raise ValueError('来源ID/时间/模型归属或原文摘要发生变化')
    evidence = {key: identity[key] for key in ('projectId','deviceId','sourceIdentityDigest','sourceModelVersion','targetModelVersion')}
    report = dict(contractVersion='jagonzn-jg-m01-outbox-migration-plan/v1',
                  sourceFlashSha256=sha(first), desiredFlashSha256=sha(desired), probeSerial=probe_serial,
                  candidatePackageSha256=sha(package), candidateReviewSha256=document_sha(package_review),
                  applicationSha256=candidate['appSha256'], bootSha256=candidate['bootSha256'],
                  engineSha256=engine_sha, engineSourceSha256=source_sha,
                  sourceGeneration=active['generation'], desiredGeneration=after['generation'],
                  sourceFormat=active['format'], desiredFormat=5, identity=evidence,
                  sources=active['sources'], sourceCount=active['count'],
                  writes=[dict(address=0x08000000+offset, bytes=1024, sha256=sha(page))],
                  reviewApproved=False, flashAuthorized=False, flashExecuted=False,
                  executableWriteScriptProduced=False, sourceConfirmationAuthorized=False,
                  requiresFreshBackups=True, requiresIdleAndHumanApproval=True,
                  platformModelBindingChanged=False,
                  rollback='deny v3/v4-only applications; preserve newest sources; no historical full-flash overwrite')
    return bytes(desired), report


def recover(original, current_a, current_b, desired, prior, package, package_review, identity, probe_serial):
    rebuilt, checked = plan(original, original, desired, package, package_review, identity, probe_serial, prior['engineSha256'])
    if checked != prior or current_a != current_b or len(current_a) != 131072:
        raise ValueError('恢复必须绑定原计划、同候选、探针及新鲜双备份')
    row = prior['writes'][0]
    offset = row['address'] - 0x08000000
    if current_a[:offset] != original[:offset] or current_a[offset+1024:] != original[offset+1024:]:
        raise ValueError('出现后续业务/候选变化，禁止历史计划覆盖')
    actual = current_a[offset:offset+1024]
    expected = rebuilt[offset:offset+1024]
    # 仅接受原页、整页已完成或按正文再提交字写入中断的前缀状态。
    if actual != original[offset:offset+1024] and not any(actual == expected[:n] + b'\xff'*(1024-n) for n in range(1025)):
        raise ValueError('不是此计划的可解释写入中断状态')
    return dict(contractVersion='jagonzn-jg-m01-outbox-migration-recovery/v1',
                originalPlanSha256=document_sha(prior), candidatePackageSha256=sha(package),
                freshSourceFlashSha256=sha(current_a), desiredFlashSha256=sha(rebuilt),
                probeSerial=probe_serial, alreadyComplete=current_a==rebuilt,
                writes=[] if current_a==rebuilt else prior['writes'],
                reviewApproved=False, flashAuthorized=False, flashExecuted=False,
                automaticRetry=False, resetExecuted=False)


def linux(path):
    from test_host import linux_path
    return linux_path(path)


def prepare(args):
    output=args.output.resolve()
    if output.exists() or output.is_symlink():
        raise ValueError('输出必须为新目录')
    if subprocess.run(['git','-C',str(SDK),'check-ignore','-q','--',str(output)]).returncode:
        raise ValueError('备份与计划必须位于Git忽略目录')
    first=args.backup_a.read_bytes();second=args.backup_b.read_bytes()
    if len(first)!=131072 or first!=second:
        raise ValueError('双备份不一致')
    package=args.package.read_bytes()
    package_review=json.loads(args.package_review.read_text(encoding='utf-8'))
    candidate=validate_package(package,package_review)
    if 5 not in declared_formats(package_review,candidate['appSha256']):
        raise ValueError('候选没有v5能力，不生成迁移制品')
    output.mkdir(parents=True);restrict_directory(output)
    units=('mqtt','format','lock_uplink','lock_uart','lock_control','lock_outbox')
    engine=output/'outbox_migrate_host'
    result=subprocess.run(['wsl','--exec','gcc','-std=c99','-Wall','-Wextra','-Werror','-O1','-DTL_FIXED_FORMAT',
        '-I'+linux(SDK/'src'),*[linux(SDK/'src'/('jagonzn_'+u+'.c')) for u in units],
        linux(SDK/'tools/outbox_migrate_host.c'),'-o',linux(engine)],capture_output=True)
    (output/'compile-engine.log').write_bytes(result.stdout+result.stderr)
    if result.returncode:raise ValueError('离线C引擎编译失败')
    source=output/'source-restore-128k.bin';source.write_bytes(first)
    preview=output/'c-engine-preview-128k.bin'
    identity=json.loads(args.identity.read_text(encoding='utf-8'))
    _,active=active_outbox(first)
    result=subprocess.run(['wsl','--exec',linux(engine),linux(source),linux(preview),identity['targetModelVersion'],str(active['generation'])],capture_output=True)
    (output/'engine.log').write_bytes(result.stdout+result.stderr)
    if result.returncode:raise ValueError('离线C迁移被拒绝')
    desired,report=plan(first,second,preview.read_bytes(),package,
        package_review,identity,args.probe_serial,sha(engine.read_bytes()))
    (output/'desired-readback-128k.bin').write_bytes(desired)
    (output/'migration-plan.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    print('单页迁移审查计划已生成；未授权、未连接探针、未烧录')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('backup-a','backup-b','package','package-review','identity','output'):
        parser.add_argument('--'+name,type=Path,required=True)
    parser.add_argument('--probe-serial',type=int,required=True)
    prepare(parser.parse_args())
