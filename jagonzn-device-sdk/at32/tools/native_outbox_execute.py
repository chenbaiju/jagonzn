"""显式执行已批准的v3/v4→v5单页迁移；默认不执行，不复位，不修改通用分区写权限。"""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import zlib

from native_outbox_migration import document_sha, plan
from native_pc_upgrade import sha
from native_probe import Commander, DEBUG_CONTROL
from private_output import restrict_directory


class OutboxMigrationCommander(Commander):
    """专用全页加载入口；非活动页选择及旧来源保持由执行器独立重算。"""
    def write_outbox_page(self, address, data, approved_page_sha):
        if (not self.flash_loader or address not in (0x0801F000, 0x0801F400) or len(data) != 1024
                or sha(data) != approved_page_sha or struct.unpack_from('<I', data, 36)[0] != 5
                or struct.unpack_from('<I', data, 1016)[0] != zlib.crc32(data[:1016])
                or struct.unpack_from('<I', data, 1020)[0] != 0x43514C54):
            raise ValueError('来源迁移写入必须是批准的完整v5来源页')
        # J-Link整页加载不声称正文/提交字的逐字节写序；旧有效页始终不写。
        self._load(address, data)


def validate(directory, package_dir, approved_desired_sha, approved_plan_sha):
    directory, package_dir = Path(directory), Path(package_dir)
    report = json.loads((directory/'migration-plan.json').read_text(encoding='utf-8'))
    if document_sha(report) != approved_plan_sha:
        raise ValueError('批准的迁移计划摘要不匹配')
    source = (directory/'source-restore-128k.bin').read_bytes()
    desired = (directory/'desired-readback-128k.bin').read_bytes()
    engine_sha = sha((directory/'outbox_migrate_host').read_bytes())
    package = (package_dir/'native-review-128k.bin').read_bytes()
    review = json.loads((package_dir/'package-review.json').read_text(encoding='utf-8'))
    rebuilt, checked = plan(source, source, desired, package, review, report['identity'],
                            report['probeSerial'], engine_sha)
    if checked != report or sha(rebuilt) != approved_desired_sha:
        raise ValueError('批准目标/候选/来源原件/单页范围或引擎不一致')
    return source, rebuilt, report


def execute(probe, directory, package_dir, output, approved_desired_sha, approved_plan_sha, *, lock_idle=False):
    if lock_idle is not True:
        raise ValueError('需要明确锁具及平台命令空闲')
    source, desired, report = validate(directory, package_dir, approved_desired_sha, approved_plan_sha)
    if probe.serial != report['probeSerial']:
        raise ValueError('探针身份不匹配')
    output = Path(output)
    result = dict(passed=False, flashExecuted=False, resetExecuted=False, automaticRetry=False,
                  approvedPlanSha256=approved_plan_sha, approvedDesiredSha256=approved_desired_sha,
                  writes=[], sourceCountPreserved=report['sourceCount'], cpuHalted=False)
    try:
        debug = probe.read32(DEBUG_CONTROL)
        probe.write32(DEBUG_CONTROL, debug | 0x100); probe.halt()
        result['cpuHalted'] = True
        first = probe.read(0x08000000, 131072); second = probe.read(0x08000000, 131072)
        (output/'fresh-before-1.bin').write_bytes(first); (output/'fresh-before-2.bin').write_bytes(second)
        if first != second or first != source:
            raise ValueError('新鲜双备份与计划不匹配；零Flash写入，重新审查')
        row = report['writes'][0]; offset = row['address'] - 0x08000000
        result['flashExecuted'] = True
        probe.write_outbox_page(row['address'], desired[offset:offset+1024], row['sha256'])
        if probe.read(row['address'], 1024) != desired[offset:offset+1024]:
            raise ValueError('来源页读回不一致，保持暂停，不自动重试')
        result['writes'].append(row)
        actual = probe.read(0x08000000, 131072); (output/'actual-after-128k.bin').write_bytes(actual)
        if actual != desired:
            raise ValueError('迁移后整片不一致，保持暂停')
        if probe.running():
            probe.halt()
            result['cpuHalted'] = not probe.running()
            raise ValueError('加载后CPU未保持暂停，停止后续切换')
        result.update(passed=True, actualFlashSha256=sha(actual), debugBefore=debug,
                      watchdogFreezeRetained=True, requiresExplicitResetAndModelProvision=True)
        return result
    finally:
        (output/'execution-receipt.json').write_text(json.dumps(result, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('plan', 'package', 'output', 'jlink'):
        parser.add_argument('--'+name, type=Path, required=True)
    parser.add_argument('--approved-desired-sha', required=True)
    parser.add_argument('--approved-plan-sha', required=True)
    parser.add_argument('--execute', action='store_true'); parser.add_argument('--lock-idle', action='store_true')
    args = parser.parse_args()
    if not args.execute or not args.lock_idle:
        raise ValueError('需要对应计划/目标摘要的明确执行批准及空闲确认')
    _, _, report = validate(args.plan, args.package, args.approved_desired_sha, args.approved_plan_sha)
    output = args.output.resolve()
    if output.exists() or output.is_symlink() or subprocess.run(['git','check-ignore','-q','--',str(output)]).returncode:
        raise ValueError('新鲜恢复证据必须放新的Git忽略目录')
    output.mkdir(parents=True); restrict_directory(output)
    probe = OutboxMigrationCommander(args.jlink, report['probeSerial'], output, flash_loader=True)
    try:
        execute(probe, args.plan, args.package, output, args.approved_desired_sha, args.approved_plan_sha, lock_idle=True)
    finally:
        probe.close()
    print('单页迁移及整片核验完成；CPU保持暂停，须显式复位并按新模型置备')


if __name__ == '__main__':
    main()
