"""布局4专用窄硬件适配器；仅已有会话可使用，不负责授权或连接。"""
import hashlib
import struct
from at32_flash_protection import FLASH, CTRL, UOB, SLIB0, SLIB1, DHCSR, DEBUG, OPTIONS
from native_flash_protection import NativeProtectionIO


class Layout4NativeIO(NativeProtectionIO):
    def write32(self, address, value):
        if address == FLASH + 0x7c:
            if type(value) is not int or not 0 < value < 0xffffffff:
                raise ValueError('sLib口令无效')
            # 原始返回值可能包含口令，不记录或输出。
            self.probe.exchange([f'w4 0x{address:08X} 0x{value:08X}'])
            return
        super().write32(address, value)

    def write16(self, address, value):
        if address != OPTIONS or value != 0xa5:
            raise ValueError('解除入口只允许FAP低字节A5')
        self.probe.exchange([f'w2 0x{address:08X} 0x{value:04X}'])

    def state(self):
        uid = b''.join(struct.pack('<I', self.read32(a)) for a in (0x1ffff7e8, 0x1ffff7ec, 0x1ffff7f0))
        uob = self.read32(UOB)
        slib0, slib1 = self.read32(SLIB0), self.read32(SLIB1)
        return {'halted': bool(self.read32(DHCSR) & (1 << 17)),
                'watchdogsFrozen': self.read32(DEBUG) & 0x300 == 0x300,
                # 对未知或非零保护状态一律拒绝。
                'protected': bool(uob & 0x04000003),
                'slibEnabled': bool(slib0 or slib1),
                'uidSha256': hashlib.sha256(uid).hexdigest()}

    def read_flash(self, offset, count):
        if type(offset) is not int or type(count) is not int or offset < 0 or count <= 0 or offset + count > 0x20000:
            raise ValueError('Flash读回越界')
        return self.probe.read(0x08000000 + offset, count)

    def write_page(self, offset, data):
        if not self.probe.flash_loader or type(offset) is not int or offset % 1024 or not 0 <= offset < 0x20000 or len(data) != 1024:
            raise ValueError('只允许经过授权的完整Flash页')
        # 同一会话内不使用已有接口的尾部保护绕行；此专用入口唯一允许整片恢复。
        self.probe._load(0x08000000 + offset, data)
