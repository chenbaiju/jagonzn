"""布局4擦除后、中断前首次启动的只读恢复规划；不连接或写入设备。"""
import hashlib
import re

PAGE=1024
FLASH=0x20000


def sha(data):
    return hashlib.sha256(data).hexdigest()


def review(target, observed, *, expected_target_sha, expected_uid_sha, observed_uid_sha,
           protected, slib_enabled, activation_may_have_occurred, same_session_proven):
    """仅规划首次启动前同目标恢复；传入状态是事实输入，不代表工具自行验证。"""
    if len(target)!=FLASH or len(observed)!=FLASH or sha(target)!=expected_target_sha:
        raise ValueError('完整目标摘要不匹配')
    if (not isinstance(expected_uid_sha,str) or re.fullmatch('[0-9a-f]{64}',expected_uid_sha) is None or
            expected_uid_sha!=observed_uid_sha):
        raise ValueError('目标MCU身份不匹配')
    if any(type(v) is not bool for v in (protected,slib_enabled,activation_may_have_occurred,same_session_proven)):
        raise ValueError('恢复状态必须明确为布尔事实')
    if protected or slib_enabled:
        raise ValueError('保护或安全库仍启用，禁止规划写入')
    if activation_may_have_occurred or not same_session_proven:
        raise ValueError('首次启动状态或同一执行会话无法证明，禁止复用随机根')
    # 仅接受擦除态、目标态或目标位的写入中间态；未知值不能被覆盖掩盖。
    for current,wanted in zip(observed,target):
        if current & wanted != wanted:
            raise ValueError('观测Flash含有与同目标编程不兼容的字节')
    # 先业务/应用/配置，再元数据，最后Boot；所有页面完成读回前禁止运行。
    offsets=list(range(0x2000,0x1e800,PAGE))+list(range(0x1f000,FLASH,PAGE))
    offsets+=list(range(0x1e800,0x1f000,PAGE))+list(range(0,0x2000,PAGE))
    pages=[]
    for offset in offsets:
        actual=observed[offset:offset+PAGE]; expected=target[offset:offset+PAGE]
        if actual!=expected:
            pages.append(dict(offset=offset,bytes=PAGE,sha256=sha(expected)))
    return dict(schema='TL-LAYOUT4-PREBOOT-RECOVERY-REVIEW/1', targetSha256=expected_target_sha,
                uidSha256=expected_uid_sha, pages=pages, observedSha256=sha(observed),
                executable=False,flashExecuted=False,hardwareStateIndependentlyVerified=False,
                recoveryQualified=False, mustKeepHalted=True,
                requires=['绑定真实UID与保护寄存器','证明同一执行会话及首次启动未发生',
                          '逐页写后及整片读回','重新设置保护后完整断电'],
                note='仅基于输入的离线规划；不授权实际写入')
