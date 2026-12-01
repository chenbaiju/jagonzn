import hashlib,struct,sys,unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from at32_flash_protection import *

class Fake:
    def __init__(self,options):
        self.options=bytearray(options);self.image=b'x'*131072;self.uid=b'u'*12
        self.regs={DHCSR:1<<17,DEBUG:0x300,CTRL:0x80,CRM:3,STS:0,UOB:0x03fffffc,EPPS:0xffffffff,SLIB0:0,SLIB1:0,MISC:0}
        self.events=[];self.unlock=[];self.dcode=True;self.busy=False;self.no_hick=False
    def read32(self,a):
        if a in (0x1ffff7e8,0x1ffff7ec,0x1ffff7f0):return struct.unpack_from('<I',self.uid,a-0x1ffff7e8)[0]
        if a==STS and self.busy:return 1
        if a==CRM and self.no_hick:return 1
        return self.regs[a]
    def read_memory(self,a,n):return bytes(self.options) if a==OPTIONS else self.image
    def write32(self,a,v):
        self.events.append((a,v))
        if a==FLASH+4:self.unlock.append(v);self.regs[CTRL]&=~0x80 if len(self.unlock)%2==0 else 0xffffffff
        elif a==FLASH+8:self.regs[CTRL]|=0x200
        elif a==STS:self.regs[STS]&=~v
        elif a==SLIB_UNLOCK:self.regs[MISC]=4
        elif a==CTRL:
            self.regs[CTRL]=v&~0x40
            if v&0x60==0x60:self.options[:]=b'\xff'*16;self.regs[STS]=0x20
        else:self.regs[a]=v
    def write16(self,a,v):
        self.events.append((a,v));self.options[a-OPTIONS:a-OPTIONS+2]=bytes((v,v^255));self.regs[STS]=0x20
    def check_dcode_profile(self):return self.dcode
    def reset_slib(self):self.regs[SLIB0]=8;self.regs[SLIB1]=SLIB_RANGE

class Cases(unittest.TestCase):
    def setup_session(self,options=b'\xa5\x5a'+b'\xff'*14):
        io=Fake(options);tick=[0]
        def sleep(x):tick[0]+=x
        session=ProtectionSession(io,options,{'explicitUserAuthorization':True,'targetFlashSha256':hashlib.sha256(io.image).hexdigest()},hashlib.sha256(io.uid).hexdigest(),clock=lambda:tick[0],sleep=sleep)
        return io,session
    def slib(self,io,s):s.verify_installed_target();s.enable_slib(0x12345678);io.reset_slib();s.verify_slib_after_reset()
    def test_order_options_preserved_and_only_low_fap(self):
        options=b'\xa5\x5a'+b'\xff'*14
        io,s=self.setup_session(options);self.slib(io,s)
        self.assertLess([a for a,v in io.events].index(PWD),[a for a,v in io.events].index(RANGE))
        s.enable_low_read_protection();self.assertEqual(bytes(io.options),b'\xff'*16)
        self.assertNotIn((OPTIONS,0xcc),io.events);self.assertNotIn(FLASH+0x7c,[a for a,v in io.events])
        io.regs[UOB]=0x03fffffe;s.verify_low_protection_effective();self.assertEqual(s.stage,'low-protection-active-awaiting-power-cycle')
    def test_erased_fields_stay_erased(self):
        io,s=self.setup_session();self.slib(io,s);s.enable_low_read_protection()
        self.assertEqual([a for a,v in io.events if OPTIONS<=a<OPTIONS+16],[])
    def test_nondefault_options_rejected_before_any_erase(self):
        with self.assertRaises(ValueError):self.setup_session(b'\xa5\x5a\x07\xf8'+b'\xff'*12)
    def test_protection_may_mask_options_and_requires_por(self):
        io,s=self.setup_session();self.slib(io,s)
        read=io.read_memory
        def memory(a,n):
            if a==OPTIONS and io.options==b'\xff'*16:raise AssertionError('protected options must not be read')
            return read(a,n)
        io.read_memory=memory;s.enable_low_read_protection()
        self.assertEqual(s.stage,'low-protection-awaiting-power-cycle')
    def test_bad_inverse_or_protected_original_rejected(self):
        for options in (b'\xa5\x5a'+bytes(14),b'\xcc\x33'+b'\xff'*14,bytes(15)):
            with self.assertRaises(ValueError):option_target(options)
    def test_no_writes_for_mismatched_image_or_uid_or_options(self):
        for kind in ('image','uid','options'):
            io,s=self.setup_session()
            if kind=='image':io.image=b'y'*131072
            elif kind=='uid':io.uid=b'v'*12
            else:io.options[2]=0
            with self.assertRaises(ValueError):s.verify_installed_target()
            self.assertEqual(io.events,[])
    def test_running_unfrozen_or_already_protected_rejected(self):
        for reg,value in ((DHCSR,0),(DEBUG,0),(UOB,2),(UOB,1),(SLIB0,8),(SLIB1,1)):
            io,s=self.setup_session();io.regs[reg]=value
            with self.assertRaises(ValueError):s.verify_installed_target()
            self.assertEqual(io.events,[])
    def test_busy_and_hick_timeouts_are_bounded(self):
        for condition in ('busy','hick'):
            io,s=self.setup_session();s.verify_installed_target()
            if condition=='busy':io.busy=True
            else:io.no_hick=True
            with self.assertRaises(TimeoutError):s.enable_slib(1)
            self.assertNotIn(PWD,[a for a,v in io.events])
    def test_controller_errors_stop_before_protection(self):
        io,s=self.setup_session();s.verify_installed_target();io.regs[STS]=4
        with self.assertRaises(RuntimeError):s.enable_slib(1)
        self.assertEqual(io.events,[])
    def test_wrong_slib_range_or_failed_cpu_read_blocks_fap(self):
        for kind in ('range','dcode'):
            io,s=self.setup_session();s.verify_installed_target();s.enable_slib(1);io.reset_slib()
            if kind=='range':io.regs[SLIB1]^=1
            else:io.dcode=False
            with self.assertRaises(RuntimeError):s.verify_slib_after_reset()
            with self.assertRaises(ValueError):s.enable_low_read_protection()
            self.assertNotIn(FLASH+8,[a for a,v in io.events])
    def test_cannot_repeat_protection_steps_or_change_options(self):
        io,s=self.setup_session();self.slib(io,s)
        with self.assertRaises(ValueError):s.enable_slib(1)
        io.options[2]=0
        with self.assertRaises(ValueError):s.enable_low_read_protection()
    def test_no_options_erase_when_fap_already_active(self):
        io,s=self.setup_session();self.slib(io,s);io.regs[UOB]=2
        with self.assertRaises(ValueError):s.enable_low_read_protection()
        self.assertNotIn(FLASH+8,[a for a,v in io.events])
    def test_high_level_or_bad_final_mode_never_reported_success(self):
        for mode in (0,3,0x4000002):
            io,s=self.setup_session();self.slib(io,s);s.enable_low_read_protection();io.regs[UOB]=mode
            with self.assertRaises(RuntimeError):s.verify_low_protection_effective()

if __name__=='__main__':unittest.main()
