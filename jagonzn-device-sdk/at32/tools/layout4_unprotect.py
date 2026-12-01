"""AT32F415 解除保护状态机；调用方负责设备绑定、供电和可恢复安装。

这是控制器逻辑，不包含硬件连接入口。调用前必须具备真实硬件适配器与中断方案。
"""
import hashlib
import struct
import time
from at32_flash_protection import FLASH, STS, CTRL, UOB, EPPS, SLIB0, SLIB1, MISC, CRM, OPTIONS, DHCSR, DEBUG, ERRORS, SLIB_RANGE


class UnprotectSession:
    def __init__(self, io, expected_uid_sha, password, *, clock=time.monotonic, sleep=time.sleep):
        if (not isinstance(expected_uid_sha, str) or len(expected_uid_sha) != 64 or
                any(c not in '0123456789abcdef' for c in expected_uid_sha)):
            raise ValueError('缺少有效的历史芯片身份摘要')
        if type(password) is not int or not 0 < password < 0xffffffff:
            raise ValueError('sLib口令无效')
        self.io, self.uid_sha, self.password = io, expected_uid_sha, password
        self.clock, self.sleep = clock, sleep
        self.stage = 'new'
        self.audit = []
        self.initial_uob = None

    def _halted(self):
        if not self.io.read32(DHCSR) & (1 << 17) or self.io.read32(DEBUG) & 0x300 != 0x300:
            raise RuntimeError('CPU未暂停或看门狗未冻结')

    def _wait(self, address, predicate, message):
        deadline = self.clock() + 3
        while True:
            value = self.io.read32(address)
            if address == STS and value & ERRORS:
                raise RuntimeError('Flash控制器报告错误')
            if predicate(value):
                return value
            if self.clock() >= deadline:
                raise TimeoutError(message)
            self.sleep(.01)

    def _idle(self):
        return self._wait(STS, lambda value: not value & 1, 'Flash忙超时')

    def _prepare(self):
        self._halted()
        self._idle()
        ctrl = self.io.read32(CTRL)
        if ctrl & 0x10077:
            raise ValueError('Flash控制器存在未完成操作')
        self.io.write32(CRM, self.io.read32(CRM) | 1)
        self._wait(CRM, lambda value: bool(value & 2), 'HICK未就绪')
        self.io.write32(STS, 0x34)
        if ctrl & 0x80:
            self.io.write32(FLASH + 4, 0x45670123)
            self.io.write32(FLASH + 4, 0xcdef89ab)
        if self.io.read32(CTRL) & 0x80:
            raise RuntimeError('Flash控制器未解锁')

    def verify_before_erase(self):
        if self.stage != 'new':
            raise ValueError('禁止重复开始解除会话')
        self._halted()
        uob = self.io.read32(UOB)
        if (uob not in (0x03fffffe, 0x03fffffc) or self.io.read32(EPPS) != 0xffffffff or
                self.io.read32(SLIB0) != 8 or self.io.read32(SLIB1) != SLIB_RANGE):
            raise ValueError('保护状态与既定测试板不一致')
        if uob == 0x03fffffc:
            # FAP已解除时，擦除sLib之前必须先直接核对UID及默认选项。
            self._verify_uid_options()
        self.initial_uob = uob
        self.stage = 'verified'
        self.audit.append('protection-state-verified')

    def disable_slib(self):
        if self.stage != 'verified':
            raise ValueError('未核对保护状态或禁止重试')
        self.stage = 'slib-requested'
        self._prepare()
        self.io.write32(FLASH + 0x7c, self.password)
        self._idle()
        status = self.io.read32(MISC)
        if status & 3 != 2:
            raise RuntimeError('sLib密码未确认或控制器报告错误')
        self.io.reset_halt()
        self._halted()
        if self.io.read32(SLIB0) != 0 or self.io.read32(SLIB1) != 0:
            raise RuntimeError('复位后sLib仍启用或状态异常')
        if self.io.read32(UOB) != self.initial_uob:
            raise RuntimeError('读保护状态意外变化')
        self.stage = 'unprotected' if self.initial_uob == 0x03fffffc else 'slib-disabled'
        if self.stage == 'unprotected':
            self._verify_uid_options()
        self.audit.append('slib-disabled-after-reset')

    def disable_low_fap(self):
        if self.stage != 'slib-disabled':
            raise ValueError('sLib未关闭或禁止重试')
        self.stage = 'fap-requested'
        self._prepare()
        self.io.write32(FLASH + 8, 0x45670123)
        self.io.write32(FLASH + 8, 0xcdef89ab)
        self._wait(CTRL, lambda value: bool(value & 0x200), '用户选项区未解锁')
        base = self.io.read32(CTRL) & ~0x70
        self.io.write32(CTRL, base | 0x20)
        self.io.write32(CTRL, base | 0x60)
        self._idle()
        self.io.write32(CTRL, base)
        self.io.write32(STS, 0x34)
        self.io.write32(CTRL, base | 0x10)
        self.io.write16(OPTIONS, 0xa5)
        self._idle()
        self.io.write32(CTRL, base)
        self.io.reset_halt()
        self._halted()
        if self.io.read32(UOB) & 0x04000003 or self.io.read32(SLIB0) or self.io.read32(SLIB1):
            raise RuntimeError('复位后保护尚未关闭')
        self._verify_uid_options()
        self.stage = 'unprotected'
        self.audit.append('fap-disabled-reset-uid-and-options-verified')

    def _verify_uid_options(self):
        uid = b''.join(struct.pack('<I', self.io.read32(a)) for a in (0x1ffff7e8, 0x1ffff7ec, 0x1ffff7f0))
        if hashlib.sha256(uid).hexdigest() != self.uid_sha:
            raise RuntimeError('擦除后UID与历史设备不一致，停止重建')
        if self.io.read_memory(OPTIONS, 16) != b'\xa5\x5a' + b'\xff' * 14:
            raise RuntimeError('解除保护后的用户选项不符合默认快照')
