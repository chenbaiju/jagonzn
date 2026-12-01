"""AT32F415台架保护执行器；调用方负责已授权安装、暂停CPU及写后整片核验。

依据厂商F415专用SDK 773f88703eddd7b49d72d36ae560b887f67ee9fb
flash_slib_enable：先PWD后RANGE。只设置sLib和低级FAP，不提供解除保护入口。
所有等待有期限；出错立即停止，不重试、解锁保护或擦除主Flash。
"""
import hashlib
import re
import struct
import time

FLASH=0x40022000
STS=FLASH+0x0c
CTRL=FLASH+0x10
UOB=FLASH+0x1c
EPPS=FLASH+0x20
SLIB0=FLASH+0x74
SLIB1=FLASH+0x78
MISC=FLASH+0x80
PWD=FLASH+0x160
RANGE=FLASH+0x164
SLIB_UNLOCK=FLASH+0x170
CRM=0x40021000
OPTIONS=0x1ffff800
DHCSR=0xe000edf0
DEBUG=0xe0042004
SLIB_RANGE=115|(116<<11)|(116<<22)
ERRORS=0x14

def option_target(original):
    if len(original)!=16 or original[:2]!=b'\xa5\x5a':
        raise ValueError('必须是未保护的原始16字节选项快照')
    for low,high in zip(original[::2],original[1::2]):
        if (low,high)!=(255,255) and low^high!=255:
            raise ValueError('原选项字节的反码错误')
    # 专用SDK flash_fap_enable(TRUE)只擦选项，保留FAP=0xFFFF即可启用低级保护。
    # 不再冗余写FAP：实板进入保护后AHB写入会被拒绝，读回也可能被屏蔽。
    return b'\xff\xff'+original[2:]

class ProtectionSession:
    def __init__(self,io,original_options,authorization,uid_sha256,*,clock=time.monotonic,sleep=time.sleep):
        if authorization.get('explicitUserAuthorization') is not True or not re.fullmatch('[0-9a-f]{64}',authorization.get('targetFlashSha256','')):
            raise ValueError('缺少绑定目标整片的安装及保护授权')
        if not re.fullmatch('[0-9a-f]{64}',uid_sha256):raise ValueError('缺少芯片UID绑定')
        self.io=io;self.original=bytes(original_options);self.target_options=option_target(self.original)
        if self.original[2:]!=b'\xff'*14:
            raise ValueError('当前台架AHB流程仅核定其余选项全FF；非默认选项须另核CPU内恢复流程，禁止先擦除')
        self.target_sha=authorization['targetFlashSha256'];self.uid_sha=uid_sha256
        self.clock=clock;self.sleep=sleep;self.stage='new';self.audit=[]

    def _halted(self):
        if not self.io.read32(DHCSR)&(1<<17):raise ValueError('保护操作要求CPU明确暂停')
        if self.io.read32(DEBUG)&0x300!=0x300:raise ValueError('暂停时必须冻结两个看门狗')

    def _wait(self,*,done=False):
        end=self.clock()+3
        while True:
            value=self.io.read32(STS)
            if value&ERRORS:raise RuntimeError('Flash控制器报告编程或保护错误')
            if not value&1:
                if done and not value&0x20:raise RuntimeError('Flash操作缺少完成标志')
                return
            if self.clock()>=end:raise TimeoutError('Flash忙超时，禁止继续写入')
            self.sleep(.01)

    def _poll(self,address,mask):
        end=self.clock()+3
        while self.io.read32(address)&mask!=mask:
            if self.clock()>=end:raise TimeoutError('控制器解锁或HICK就绪超时')
            self.sleep(.01)

    def _prepare(self):
        self._halted();self._wait()
        ctrl=self.io.read32(CTRL)
        if ctrl&0x10077:raise ValueError('控制器已有编程/擦除操作位，拒绝接管')
        self.io.write32(CRM,self.io.read32(CRM)|1);self._poll(CRM,2)
        self.io.write32(STS,0x34)
        if ctrl&0x80:
            self.io.write32(FLASH+4,0x45670123);self.io.write32(FLASH+4,0xcdef89ab)
        if self.io.read32(CTRL)&0x80:raise RuntimeError('Flash操作未解锁')

    def verify_installed_target(self):
        if self.stage!='new':raise ValueError('不能重复开始保护会话')
        self._halted()
        uid=b''.join(struct.pack('<I',self.io.read32(a)) for a in (0x1ffff7e8,0x1ffff7ec,0x1ffff7f0))
        if hashlib.sha256(uid).hexdigest()!=self.uid_sha:raise ValueError('芯片UID不匹配')
        if self.io.read32(UOB)&0x04000003 or self.io.read32(SLIB0) or self.io.read32(SLIB1):raise ValueError('目标已保护或选项错误，禁止重入/自动解除')
        if self.io.read_memory(OPTIONS,16)!=self.original:raise ValueError('原选项快照已改变')
        if hashlib.sha256(self.io.read_memory(0x08000000,131072)).hexdigest()!=self.target_sha:raise ValueError('保护前目标整片摘要不匹配')
        self.stage='image-verified';self.audit.append('target-uid-options-and-image-verified')

    def enable_slib(self,password):
        if self.stage!='image-verified':raise ValueError('必须先核验安装后的整片')
        if type(password)is not int or not 0<password<0xffffffff:raise ValueError('sLib口令无效')
        # 首次保护写入后不再允许重复执行；异常保留准确中间状态。
        self.stage='slib-writing';self._prepare()
        self.io.write32(SLIB_UNLOCK,0xa35f6d24);self._poll(MISC,4)
        self.io.write32(PWD,password);self._wait()
        self.io.write32(RANGE,SLIB_RANGE);self._wait()
        self.stage='slib-awaiting-reset';self.audit.append('slib-password-then-range-programmed')

    def verify_slib_after_reset(self):
        if self.stage!='slib-awaiting-reset':raise ValueError('sLib阶段不符')
        self._halted()
        if self.io.read32(SLIB0)!=8 or self.io.read32(SLIB1)!=SLIB_RANGE:raise RuntimeError('复位后的sLib范围/模式不匹配')
        # 由CPU的D-Code读取固定公开头，不能拿调试器直接读取充当证明。
        if self.io.check_dcode_profile() is not True:raise RuntimeError('sLib材料的CPU数据读取未通过')
        self.stage='slib-verified';self.audit.append('slib-range-and-cpu-data-access-verified')

    def enable_low_read_protection(self):
        if self.stage!='slib-verified':raise ValueError('未验证sLib，禁止开启读保护')
        self._halted()
        if self.io.read32(UOB)&0x04000003:raise ValueError('已存在读保护或选项错误；禁止擦除选项')
        if self.io.read_memory(OPTIONS,16)!=self.original:raise ValueError('选项快照变化，禁止覆盖')
        if self.io.read32(SLIB0)!=8 or self.io.read32(SLIB1)!=SLIB_RANGE:raise ValueError('sLib状态变化')
        self.stage='options-writing';self._prepare()
        self.io.write32(FLASH+8,0x45670123);self.io.write32(FLASH+8,0xcdef89ab);self._poll(CTRL,0x200)
        base=self.io.read32(CTRL)&~0x70
        self.io.write32(CTRL,base|0x20);self.io.write32(CTRL,base|0x60)
        self._wait(done=True);self.io.write32(CTRL,base);self.io.write32(STS,0x34)
        self.io.write32(CTRL,(base&~0x200)|0x80)
        self.stage='low-protection-awaiting-power-cycle'
        self.audit.append('vendor-default-options-erase-only-low-fap-requested')
        # RM 5.5.1：调试态设置FAP后必须POR；系统复位不能替代，不在这里自动reset。
        if self.io.read32(UOB)&2:self.verify_low_protection_effective()

    def verify_low_protection_effective(self):
        if self.stage not in ('low-protection-awaiting-power-cycle','low-protection-active-awaiting-power-cycle'):
            raise ValueError('读保护阶段不符')
        value=self.io.read32(UOB)
        if value&0x04000003!=2:raise RuntimeError('低级读保护未生效或出现高级保护/选项错误')
        if self.io.read32(SLIB0)!=8 or self.io.read32(SLIB1)!=SLIB_RANGE:raise RuntimeError('保护后的sLib状态不符')
        if value&0x03fffffc!=0x03fffffc or self.io.read32(EPPS)!=0xffffffff:
            raise RuntimeError('原有用户/写保护配置未按默认全FF保留')
        self.stage='low-protection-active-awaiting-power-cycle'
        self.audit.append('low-fap-slib-and-effective-original-options-verified-por-required')
