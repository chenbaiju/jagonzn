"""布局4安装事件的离线判定；不连接设备，不允许据日志单独证明硬件状态。"""
import re

STAGES = ('prepared', 'erase-requested', 'unprotected', 'writing',
          'image-verified', 'protection-requested', 'power-cycle-required', 'protected', 'activation-requested')


def assess(events, target_sha):
    """未知或未记账的中断按可能启动处理；状态回执不替代硬件读回。"""
    if not isinstance(target_sha, str) or not re.fullmatch('[0-9a-f]{64}', target_sha):
        raise ValueError('目标摘要无效')
    if not isinstance(events, list) or not events:
        raise ValueError('缺少安装事件')
    transitions = {
        'prepared': {'erase-requested'},
        'erase-requested': {'unprotected'},
        'unprotected': {'writing'},
        'writing': {'image-verified'},
        'image-verified': {'protection-requested'},
        'protection-requested': {'power-cycle-required'},
        'power-cycle-required': {'protected'},
        'protected': {'activation-requested'},
        'activation-requested': set(),
    }
    stage = None
    for event in events:
        if not isinstance(event, dict) or set(event) != {'stage', 'targetSha256'}:
            raise ValueError('事件格式无效')
        current = event['stage']
        if event['targetSha256'] != target_sha or current not in STAGES:
            raise ValueError('事件目标或阶段不匹配')
        if (stage is None and current != 'prepared') or (stage is not None and current not in transitions[stage]):
            raise ValueError('安装阶段顺序无效')
        stage = current
    return {
        'stage': stage,
        'targetSha256': target_sha,
        'eraseIntentRecorded': stage != 'prepared',
        'protectionIntentRecorded': stage in ('protection-requested', 'power-cycle-required', 'protected', 'activation-requested'),
        'activationIntentRecorded': stage == 'activation-requested',
        'eraseMayHaveOccurred': True,
        'protectionMayHaveChanged': True,
        'activationMayHaveOccurred': True,
        # 重启/断电可能未记入日志，因此任何持久日志都不能单独授权复用随机材料。
        'sameSessionAndNoActivationProven': False,
        'executable': False,
    }
