"""布局4首次启动前整片重建状态机；仅由调用方提供硬件适配器。"""
import hashlib
from layout4_recovery_review import review


def sha(data):
    return hashlib.sha256(data).hexdigest()


class RebuildSession:
    def __init__(self, io, target, target_sha, uid_sha):
        if len(target) != 0x20000 or sha(target) != target_sha:
            raise ValueError('完整目标不匹配')
        self.io, self.target, self.target_sha, self.uid_sha = io, bytes(target), target_sha, uid_sha
        self.stage = 'new'
        self.written = []

    def write(self):
        if self.stage != 'new':
            raise ValueError('禁止重复执行整片重建')
        self.stage = 'checking'
        state = self.io.state()
        if state != {'halted': True, 'watchdogsFrozen': True, 'protected': False,
                     'slibEnabled': False, 'uidSha256': self.uid_sha}:
            raise ValueError('设备身份、暂停或保护状态不符合重建前置')
        before = self.io.read_flash(0, 0x20000)
        # 本流程只从整个擦除态开始；不能将中断后的旧目标当作新安装。
        if before != b'\xff' * 0x20000:
            raise ValueError('主Flash并非完全擦除态')
        plan = review(self.target, before, expected_target_sha=self.target_sha,
                      expected_uid_sha=self.uid_sha, observed_uid_sha=state['uidSha256'],
                      protected=False, slib_enabled=False, activation_may_have_occurred=False,
                      same_session_proven=True)
        self.stage = 'writing'
        for page in plan['pages']:
            offset = page['offset']
            wanted = self.target[offset:offset + 1024]
            # 写前就标记请求，异常时不能把该页报告为确定未写。
            self.written.append({'offset': offset, 'sha256': page['sha256'], 'verified': False})
            self.io.write_page(offset, wanted)
            if self.io.state() != state:
                raise RuntimeError('写页后CPU或保护状态改变')
            if self.io.read_flash(offset, 1024) != wanted:
                raise RuntimeError('写页后读回不一致')
            self.written[-1]['verified'] = True
        if self.io.read_flash(0, 0x20000) != self.target:
            raise RuntimeError('整片读回不一致')
        if self.io.state() != state:
            raise RuntimeError('整片核验后CPU或保护状态改变')
        self.stage = 'image-verified'
        return {'targetSha256': self.target_sha, 'verifiedPageCount': len(self.written),
                'fullReadbackMatches': True, 'cpuHalted': True, 'activationRequested': False}
