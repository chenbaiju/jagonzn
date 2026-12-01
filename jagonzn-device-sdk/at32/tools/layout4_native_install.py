"""Windows台架布局4安装入口；明确执行参数后才连接探针。"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
from layout4_install_execute import execute
from layout4_install_journal import assess
from layout4_native_io import Layout4NativeIO
from layout4_target_review import candidate
from local_ram_recovery import decrypt
from native_package import metadata
from native_probe import Commander
from at32_flash_protection import UOB, EPPS, SLIB0, SLIB1, SLIB_RANGE
from private_output import restrict_directory


def sha(data): return hashlib.sha256(data).hexdigest()


def load_inputs(review_dir, old_secret_path, previous_read_path, boot_dir, app_dir, expected_sha):
    review = json.loads((review_dir / 'review.json').read_text(encoding='utf-8'))
    previous = json.loads(previous_read_path.read_text(encoding='utf-8'))
    sealed = decrypt(review_dir / 'target.dpapi')
    old = decrypt(old_secret_path)
    try:
        target = bytes.fromhex(sealed['targetHex'])
        boot, app = candidate(boot_dir, app_dir)
        padded_boot = boot.ljust(8192, b'\xff')
        if (len(target) != 0x20000 or sha(target) != expected_sha or
                sealed['targetSha256'] != expected_sha or review['targetSha256'] != expected_sha or
                review['sourceSha256'] != sealed['sourceSha256'] or
                old['targetFlashSha256'] != review['sourceSha256'] or
                target[:8192] != padded_boot or target[0x2000:0x2000 + len(app)] != app or
                target[0x1e800:0x1ec00] != metadata(app, b'', padded_boot, 4) or
                previous['probeSerial'] != 4025066983 or previous['flashSizeRegister'] != 128):
            raise ValueError('审查目标、历史设备或实际候选绑定不一致')
        old_password, new_password = old['sLibPassword'], sealed['newSlibPassword']
        if any(type(x) is not int or not 0 < x < 0xffffffff for x in (old_password, new_password)) or old_password == new_password:
            raise ValueError('保护密码无效')
        return target, previous['deviceUidSha256'], old_password, new_password, sha(app)
    finally:
        sealed.clear(); old.clear()


class DurableJournal:
    def __init__(self, path, target_sha):
        self.path, self.target_sha, self.events = path, target_sha, []
        self.file = path.open('x', encoding='utf-8', newline='\n')

    def record(self, stage):
        event = {'stage': stage, 'targetSha256': self.target_sha}
        assess(self.events + [event], self.target_sha)
        self.file.write(json.dumps(event, separators=(',', ':')) + '\n')
        self.file.flush()
        os.fsync(self.file.fileno())
        self.events.append(event)
        print('安装阶段：' + stage, flush=True)

    def close(self): self.file.close()


def check_endpoints(host='192.168.1.99'):
    for port in (18883, 18884):
        with socket.create_connection((host, port), timeout=2): pass


def require_unprotected_slib_state(gate, uid_sha):
    state = gate.state()
    if (state != {'halted': True, 'watchdogsFrozen': True, 'protected': False,
                  'slibEnabled': True, 'uidSha256': uid_sha} or
            gate.read32(UOB) != 0x03fffffc or gate.read32(EPPS) != 0xffffffff or
            gate.read32(SLIB0) != 8 or gate.read32(SLIB1) != SLIB_RANGE or
            gate.read_memory(0x1ffff800, 16) != b'\xa5\x5a' + b'\xff' * 14):
        raise ValueError('恢复前实板状态不匹配；禁止连接AT32专用加载器')
    return state


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('review-dir', 'old-secret', 'previous-read', 'boot-dir', 'app-dir', 'output', 'jlink'):
        parser.add_argument('--' + arg, type=Path, required=True)
    parser.add_argument('--expected-sha', required=True)
    parser.add_argument('--execute', action='store_true')
    parser.add_argument('--lock-idle', action='store_true')
    args = parser.parse_args()
    if not args.execute or not args.lock_idle:
        raise ValueError('需要本次明确执行与锁空闲')
    target, uid_sha, old_pwd, new_pwd, app_sha = load_inputs(args.review_dir, args.old_secret,
        args.previous_read, args.boot_dir, args.app_dir, args.expected_sha)
    check_endpoints()
    out = args.output.resolve(); sdk = Path(__file__).resolve().parents[1]
    if out.exists() or out.is_symlink() or subprocess.run(['git', '-C', str(sdk), 'check-ignore', '-q', '--', str(out)]).returncode:
        raise ValueError('必须使用新的Git忽略目录')
    out.mkdir(parents=True); restrict_directory(out)
    # 显式注明这是历史测量；不声明本次VDD由万用表确认。
    approval = {'explicitUserAuthorization': True, 'candidateAppSha256': app_sha,
                'measuredBoardVdd': 3.364, 'measuredJ2Vtref': 3.746}
    journal = DurableJournal(out / 'events.jsonl', args.expected_sha)
    probe = None
    try:
        # AT32设备专用InitTarget会自动解除FAP并擦除：先使用通用内核检查，
        # 如FAP仍启用则禁止选择专用加载器。此入口只恢复已解除FAP的同一板。
        generic = Commander(args.jlink, 4025066983, out, flash_loader=False, reference_approval=approval)
        try:
            gate = Layout4NativeIO(generic)
            state = require_unprotected_slib_state(gate, uid_sha)
        finally:
            generic.close()
        probe = Commander(args.jlink, 4025066983, out, flash_loader=True, reference_approval=approval)
        io = Layout4NativeIO(probe)
        if io.state() != state:
            raise ValueError('切换加载器后设备状态改变；停止')
        result = execute(io, target, args.expected_sha, uid_sha, old_pwd, new_pwd, journal.record)
        result.update({'probeSerial': probe.serial, 'vtref': probe.voltage,
                       'boardVddMeasurementIsHistorical': True})
        (out / 'receipt.json').write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
        print('整片读回与sLib核验完成；低级读保护等待完整断电后核验。', flush=True)
    finally:
        journal.close()
        if probe is not None: probe.close()


if __name__ == '__main__':
    try: main()
    except Exception as error:
        print('安装停止：' + type(error).__name__ + ': ' + str(error), file=sys.stderr)
        raise SystemExit(1)
