import sys,unittest,struct
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from native_flash_protection import *

class Probe:
    def __init__(self):self.commands=[];self.ram=[]
    def exchange(self,commands):
        self.commands.extend(commands)
        if commands[0].startswith('mem32'):
            address=int(commands[0].split()[1],16)
            return f'{address:08X} = '+('00020000' if address==DHCSR else '00000300')+'\n'
        return ''
    def write_ram(self,a,data):self.ram.append((a,data))
    def read(self,a,n):return b'TLSV\x02\x00\x20\x01' if (a,n)==(0x20007040,8) else bytes(n)
    def write32(self,a,v):self.commands.append(f'write32 {a:X} {v:X}')

class Cases(unittest.TestCase):
    def test_no_escape_to_slib_disable_or_mass_erase(self):
        p=Probe();io=NativeProtectionIO(p)
        for address,value in ((FLASH+0x7c,1),(CTRL,4),(CTRL,0x10000),(CTRL,1),(CRM-4,0)):
            with self.assertRaises(ValueError):io.write32(address,value)
        for address,value in ((OPTIONS,0xa5),(OPTIONS,0xcc),(OPTIONS+1,0),(OPTIONS+16,0),(0x08000000,0)):
            with self.assertRaises(ValueError):io.write16(address,value)
        self.assertEqual(p.commands,[])
    def test_only_public_header_cpu_probe_and_reset_entry(self):
        p=Probe();io=NativeProtectionIO(p);self.assertTrue(io.check_dcode_profile())
        self.assertEqual(p.ram[0][0],0x20007000)
        self.assertEqual(struct.unpack('<8H2I',p.ram[0][1])[-2:],(0x0801d000,0x20007040))
        self.assertIn('Step 4',p.commands);self.assertIn('r',p.commands)
        self.assertNotIn('g',p.commands)
    def test_reject_unbounded_reads(self):
        io=NativeProtectionIO(Probe())
        with self.assertRaises(ValueError):io.read_memory(OPTIONS,1024)
        with self.assertRaises(ValueError):io.read32(0x0801d008)

if __name__=='__main__':unittest.main()
