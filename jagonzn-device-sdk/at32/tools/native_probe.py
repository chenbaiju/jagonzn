"""JG-M01原生候选的显式PC操作；调用者授权后才创建会话，不自动烧录/重试。"""
import os
import math
from pathlib import Path
import re
import struct
import subprocess
import sys
import threading
import time

CPUID=0xE000ED00
DEBUG_CONTROL=0xE0042004
DHCSR=0xE000EDF0

def reference_exception(reported, approval):
    """仅核验显式测试板例外；默认电压上限不变，例外绑定实测值及候选摘要。"""
    if approval is None: return False
    if not isinstance(approval,dict) or approval.get('explicitUserAuthorization') is not True:
        raise ValueError('参考电压例外缺少明确授权')
    if re.fullmatch('[0-9a-f]{64}',approval.get('candidateAppSha256','')) is None:
        raise ValueError('参考电压例外必须绑定候选摘要')
    board=approval.get('measuredBoardVdd'); reference=approval.get('measuredJ2Vtref')
    if (any(type(v) not in (int,float) or not math.isfinite(v) for v in (reported,board,reference)) or
            not 2.8<=board<=3.6 or not 3.6<reference<=3.8 or not 2.8<=reported<=3.8 or
            abs(reported-reference)>.1):
        raise ValueError('参考电压例外超出本次实测范围')
    return True

def quoted(path):
    value=str(Path(path).resolve())
    if any(c in value for c in '\r\n"'): raise ValueError('探针文件路径无效')
    return '"'+value+'"'

def memory_range(address,size):
    if type(address) is not int or type(size) is not int or size<=0: raise ValueError('读回范围无效')
    if not any(lo<=address and address+size<=hi for lo,hi in
               ((0x08000000,0x08020000),(0x20000000,0x20008000),(CPUID,CPUID+4),(DEBUG_CONTROL,DEBUG_CONTROL+4))):
        raise ValueError('禁止读取未登记地址')

def word(output,address):
    match=re.search(r'(?:^|\n|>)\s*'+f'{address:08X}'+r'\s*=\s*([0-9A-Fa-f]{8})\b',output,re.I)
    if not match: raise ValueError('没有完整的目标内存回执')
    return int(match[1],16)

class Commander:
    """单个持久Commander会话；逐次CPUID读回作为屏障，不保存原始秘密输出。"""
    def __init__(self,executable,serial,workspace,*,flash_loader=False,reference_approval=None):
        if os.name!='nt': raise ValueError('实物Commander入口仅支持Windows')
        if type(serial) is not int or not -2147483648<=serial<=4294967295 or not serial&0xFFFFFFFF:
            raise ValueError('探针序号无效')
        if type(flash_loader) is not bool: raise ValueError('Flash加载器选择必须显式为布尔值')
        self.flash_loader=flash_loader
        self.serial=serial&0xFFFFFFFF; self.workspace=Path(workspace); self.cv=threading.Condition(); self.text=''
        self.dead=False; self.closed=False; self.counter=0
        self.process=subprocess.Popen([str(executable),'-AutoConnect','0','-NoGui','1','-ExitOnError','1'],
            stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,creationflags=subprocess.CREATE_NO_WINDOW)
        self.reader=threading.Thread(target=self._reader,daemon=True); self.reader.start()
        try:
            output=self.exchange(['exec DisableAutoUpdateFW',f'USB {self.serial}',
                'exec InhibitConnectRetries=1','exec ForceAttachTarget=1',
                'device AT32F415CBT7' if flash_loader else 'device Cortex-M4',
                'si SWD','speed 1000','connect','exec SetRestartOnClose=0',
                'exec SetSkipDebugDeInit=1','exec SetAllowStopMode=0'])
            serials=re.findall(r'S/N:\s*(-?\d+)',output)
            voltage=re.search(r'VTref=([0-9.]+)V',output)
            if not any((int(v)&0xFFFFFFFF)==self.serial for v in serials): raise ValueError('探针身份不一致')
            if not voltage: raise ValueError('目标电压未报告')
            self.reference_exception_used=not 2.8<=float(voltage[1])<=3.6 and reference_exception(float(voltage[1]),reference_approval)
            if not 2.8<=float(voltage[1])<=3.6 and not self.reference_exception_used: raise ValueError('目标电压无效')
            if (word(output,CPUID)>>4)&0xFFF!=0xC24: raise ValueError('目标不是登记的Cortex-M4')
            self.voltage=float(voltage[1])
        except BaseException:
            self.close(); raise
    def _reader(self):
        while True:
            try: value=self.process.stdout.read(1)
            except (OSError,ValueError): value=b''
            with self.cv:
                if not value: self.dead=True; self.cv.notify_all(); return
                self.text+=value.decode('latin1'); self.cv.notify_all()
    def exchange(self,commands,timeout=30):
        if self.closed or any('\n' in c or '\r' in c for c in commands): raise ValueError('Commander输入无效')
        with self.cv: start=len(self.text)
        # Windows Commander重定向stdout时不足一页的输出可能一直缓冲。
        # 官方只读帮助输出推动缓冲送出，屏障仍为本次CPUID读回；不退出会话。
        self.process.stdin.write(('\n'.join([*commands,f'mem32 0x{CPUID:08X} 1','?'])+'\n').encode('utf-8'))
        self.process.stdin.flush(); end=time.monotonic()+timeout
        with self.cv:
            while True:
                output=self.text[start:]
                # 帮助尾段可跨两次读取，不能把型号限制中的not supported当作失败。
                # 真正的不支持命令有明确命令前缀，或ERROR/Unknown command回执。
                if re.search(r'error:|could not|cannot connect|failed to|unknown command|device is secured|'
                    r'(?:^|[>\r\n])\s*(?:(?:this|the)\s+)?command(?: string)?[^\r\n]*not supported',output,re.I):
                    raise RuntimeError('Commander操作失败；停止，不自动重试')
                if re.search(f'{CPUID:08X}'+r'\s*=\s*[0-9A-Fa-f]{8}\b[^\r\n]*[\r\n]',output,re.I):
                    self.text=''; return output
                if self.dead or time.monotonic()>=end: raise RuntimeError('Commander会话中断或超时')
                self.cv.wait(min(0.1,max(0,end-time.monotonic())))
    def read(self,address,size):
        memory_range(address,size); self.counter+=1
        path=self.workspace/f'probe-read-{self.counter}.bin'
        try:
            self.exchange(['exec InvalidateCache',f'SaveBin {quoted(path)} 0x{address:08X} 0x{size:X}'])
            data=path.read_bytes()
            if len(data)!=size: raise ValueError('读回长度无效')
            return data
        finally: path.unlink(missing_ok=True)
    def read32(self,address): return struct.unpack('<I',self.read(address,4))[0]
    def write32(self,address,value):
        if address!=DEBUG_CONTROL and not 0x20000000<=address<=0x20007FFC: raise ValueError('单字写只允许RAM/看门狗调试暂停位')
        if address&3 or not 0<=value<=0xFFFFFFFF: raise ValueError('单字写入无效')
        self.exchange([f'w4 0x{address:08X} 0x{value:08X}'])
    def write_ram(self,address,data):
        if not data or not 0x20000000<=address or address+len(data)>0x20007FC0: raise ValueError('RAM写入越界')
        # 直接AHB写RAM；不走可能暂停目标的下载器，也不产生明文RAM文件/命令脚本。
        # 命令只经受控进程stdin发送；返回文本不记录、输出或保留在会话缓冲区。
        commands=[]; offset=0
        while offset<len(data):
            width=4 if not (address+offset)&3 and len(data)-offset>=4 else 2 if not (address+offset)&1 and len(data)-offset>=2 else 1
            value=int.from_bytes(data[offset:offset+width],'little')
            commands.append(f'w{width} 0x{address+offset:08X} 0x{value:0{width*2}X}'); offset+=width
        self.exchange(commands)
    def write_flash(self,address,data):
        if not self.flash_loader: raise ValueError('Flash写入需要显式选择已登记AT32加载器')
        if (not data or address%1024 or len(data)%1024 or address<0x08000000 or address+len(data)>0x0801F000):
            raise ValueError('Flash写入必须是登记的完整页且避开业务四页')
        self._load(address,data)
    def _load(self,address,data):
        self.counter+=1; path=self.workspace/f'probe-write-{self.counter}.bin'
        try:
            path.write_bytes(data)
            self.exchange([f'loadfile {quoted(path)} 0x{address:08X} noreset'],timeout=60)
        finally: path.unlink(missing_ok=True)
    def halt(self): self.exchange(['exec SetAllowStopMode=1','h'])
    def running(self):
        # 直接读取ARM状态，避免依赖Commander版本的自然语言及PC读取行为。
        status=word(self.exchange([f'mem32 0x{DHCSR:08X} 1']),DHCSR)
        if not status&1 or status&(1<<19):
            raise ValueError('调试未启用或CPU处于Lockup，无法确认正常运行')
        return not bool(status&(1<<17))
    def reset_run(self): self.exchange(['r','g'])
    def close(self):
        if self.closed: return
        self.closed=True
        primary_error=sys.exc_info()[0] is not None
        self.close_errors=[]
        try:
            if self.process.poll() is None:
                self.process.stdin.write(b'exit\n'); self.process.stdin.flush(); self.process.wait(timeout=3)
        except (OSError,ValueError,subprocess.SubprocessError):
            self.close_errors.append('graceful_exit_failed')
            try: self.process.kill()
            except OSError: self.close_errors.append('kill_failed')
            try: self.process.wait(timeout=3)
            except (OSError,subprocess.SubprocessError): self.close_errors.append('exit_wait_failed')
        finally:
            try: self.reader.join(timeout=1)
            except RuntimeError: self.close_errors.append('reader_join_failed')
            try: exited=self.process.poll() is not None
            except OSError: exited=False
            # 进程仍存活时不在管道close的隐式flush/read锁上无期限等待。
            # 已退出管道的清理异常只记类别，不能覆盖原操作失败或阻止另一管道清理。
            if exited:
                for name in ('stdin','stdout'):
                    try: getattr(self.process,name).close()
                    except (OSError,ValueError): self.close_errors.append(name+'_close_failed')
            else:
                self.close_errors.append('process_exit_unconfirmed')
        if not exited and not primary_error:
            raise RuntimeError('Commander进程未确认退出；停止后续操作')
