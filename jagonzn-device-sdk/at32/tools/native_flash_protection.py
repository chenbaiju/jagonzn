"""已授权AT32F415安装的窄J-Link适配；没有自动连接、解除保护或批量擦除入口。"""
import struct
from at32_flash_protection import (FLASH,STS,CTRL,UOB,EPPS,SLIB0,SLIB1,MISC,PWD,RANGE,
                                  SLIB_UNLOCK,CRM,OPTIONS,DHCSR,DEBUG)
from native_probe import word

READ_REGISTERS={STS,CTRL,UOB,EPPS,SLIB0,SLIB1,MISC,CRM,DHCSR,DEBUG,
                0x1ffff7e8,0x1ffff7ec,0x1ffff7f0}
WRITE_REGISTERS={FLASH+4,FLASH+8,STS,CTRL,PWD,RANGE,SLIB_UNLOCK,CRM}

class NativeProtectionIO:
    def __init__(self,probe):self.probe=probe
    def read32(self,address):
        if address not in READ_REGISTERS:raise ValueError('未登记的保护读取地址')
        return word(self.probe.exchange([f'mem32 0x{address:08X} 1']),address)
    def write32(self,address,value):
        if address not in WRITE_REGISTERS or type(value)is not int or not 0<=value<=0xffffffff:
            raise ValueError('未登记的保护写入地址/值')
        if address==CTRL and value&0x10007:raise ValueError('禁止主Flash编程/擦除及高级保护操作')
        self.probe.exchange([f'w4 0x{address:08X} 0x{value:08X}'])
    def write16(self,address,value):
        if not OPTIONS<=address<OPTIONS+16 or address&1 or type(value)is not int or not 0<=value<=255:
            raise ValueError('只允许已登记选项字段的低字节编程')
        if address==OPTIONS and value!=0:raise ValueError('只允许启用低级保护，禁止解除或高级保护')
        self.probe.exchange([f'w2 0x{address:08X} 0x{value:04X}'])
    def read_memory(self,address,size):
        if (address,size)==(0x08000000,131072):return self.probe.read(address,size)
        if (address,size)==(OPTIONS,16):
            return b''.join(struct.pack('<I',word(self.probe.exchange([f'mem32 0x{a:08X} 1']),a))
                            for a in range(OPTIONS,OPTIONS+16,4))
        raise ValueError('未登记的保护读回范围')
    def reset_halt(self):
        self.probe.exchange(['r'])
        if not self.read32(DHCSR)&(1<<17):raise RuntimeError('复位后CPU未暂停，停止保护流程')
        self.probe.write32(DEBUG,self.read32(DEBUG)|0x300)
    def check_dcode_profile(self):
        if not self.read32(DHCSR)&(1<<17):raise ValueError('CPU读取证明要求暂停起步')
        # Thumb: ldr r0,[pc,#12]; ldmia r0!,{r1,r2}; ldr r0,[pc,#12];
        # stmia r0!,{r1,r2}; bkpt; b .; nop; nop; ROM地址; RAM结果地址。
        # 只取TLSV版本/长度8字节公开头，不从CPU寄存器导出密钥或令牌。
        code=struct.pack('<8H2I',0x4803,0xc806,0x4803,0xc006,0xbe00,0xe7fe,0xbf00,0xbf00,
                         0x0801d000,0x20007040)
        self.probe.write_ram(0x20007000,code)
        self.probe.write_ram(0x20007040,bytes(8))
        self.probe.exchange(['SetPC 0x20007000','Step 4'])
        result=self.probe.read(0x20007040,8)
        if not self.read32(DHCSR)&(1<<17):raise RuntimeError('CPU数据读取探测未保持暂停')
        # 不让探测程序替代实际启动入口；复位并保持暂停供下一阶段验证。
        self.reset_halt()
        return result==b'TLSV\x02\x00\x20\x01'
