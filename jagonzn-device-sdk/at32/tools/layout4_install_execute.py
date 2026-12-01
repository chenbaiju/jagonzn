"""布局4受控重建编排；此模块本身没有命令行或自动连接入口。"""
from at32_flash_protection import ProtectionSession
from layout4_unprotect import UnprotectSession
from layout4_rebuild import RebuildSession


def execute(io, target, target_sha, uid_sha, old_password, new_password, journal):
    """要求独立调用方核定板卡、授权、输入与电气条件；异常立即停止。"""
    if type(new_password) is not int or not 0 < new_password < 0xffffffff or new_password == old_password:
        raise ValueError('新sLib密码无效或与旧密码相同')
    unlock = UnprotectSession(io, uid_sha, old_password)
    RebuildSession(io, target, target_sha, uid_sha)  # 擦除前先校验完整目标。
    journal('prepared')
    unlock.verify_before_erase()
    journal('erase-requested')
    unlock.disable_slib()
    if unlock.stage == 'slib-disabled':
        unlock.disable_low_fap()
    if unlock.stage != 'unprotected':
        raise RuntimeError('保护解除流程未完成')
    journal('unprotected')
    return rebuild_and_protect(io,target,target_sha,uid_sha,new_password,journal)


def rebuild_and_protect(io,target,target_sha,uid_sha,new_password,journal):
    """仅用于同一受控安装中已核定解除的设备；重建器再次核全片空白及UID。"""
    if type(new_password) is not int or not 0 < new_password < 0xffffffff:
        raise ValueError('新sLib密码无效')
    rebuild = RebuildSession(io,target,target_sha,uid_sha)
    journal('writing')
    receipt = rebuild.write()
    journal('image-verified')
    # 解除后必须重新读取用户选项并核对成默认值，不能取历史文件代替当前值。
    original = io.read_memory(0x1ffff800, 16)
    protection = ProtectionSession(io, original,
        {'explicitUserAuthorization': True, 'targetFlashSha256': target_sha}, uid_sha)
    protection.verify_installed_target()
    journal('protection-requested')
    protection.enable_slib(new_password)
    io.reset_halt()
    protection.verify_slib_after_reset()
    protection.enable_low_read_protection()
    if protection.stage not in ('low-protection-active-awaiting-power-cycle', 'low-protection-awaiting-power-cycle'):
        raise RuntimeError('读保护配置状态未知')
    fap_active = protection.stage == 'low-protection-active-awaiting-power-cycle'
    # UOB在本板可延迟到完整断电后加载，不能用尚未生效的读数判定设置失败。
    journal('power-cycle-required')
    receipt.update({'slibEnabled': True, 'lowFapActiveBeforePowerCycle': fap_active,
                    'lowFapMustVerifyAfterPowerCycle': True, 'powerCycleRequired': True,
                    'activationRequested': False, 'hardwareQualified': False})
    return receipt
