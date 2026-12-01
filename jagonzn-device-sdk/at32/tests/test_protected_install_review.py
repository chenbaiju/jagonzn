import copy,sys,unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from protected_install_review import compose,REGIONS,sha
from slib_install_plan import profile
from native_package import metadata

class Cases(unittest.TestCase):
 def setUp(self):
  self.source=bytearray(b'\xff'*131072);self.source[:8]=b'old-boot';old=b'old-app-content';self.new=b'new-autonomous-app'
  self.source[8192:8192+len(old)]=old;boot=bytes(self.source[:8192]);self.source[0x1e800:0x1ec00]=metadata(old,b'',boot,3)
  self.source[0x16000]=11;self.source[0x1f000]=22;self.source=bytes(self.source)
  self.base=bytearray(self.source);self.base[8192:0x16000]=self.new.ljust(81920,b'\xff');self.base[0x1e800:0x1ec00]=metadata(self.new,b'',boot,3);self.base=bytes(self.base)
  material=profile(b'i'*32,'slot:test','a'*64,b'k'*32,b's'*32,b'n'*16)
  self.segments={name:b'\xff'*size for name,(start,size) in REGIONS.items()};self.segments['slib_data']=material+b'\xff'*(1024-288);self.segments['configuration']=b'C'*1024+b'\xff'*1024
  self.factory={'profileSha256':sha(material),'configurationIdentity':(b'i'*32).hex(),'applicationSha256':sha(self.new),'applicationBytes':len(self.new),'slibPages':dict(instructionStart=115,dataStart=116,end=116),'segmentsSha256':{k:sha(v) for k,v in self.segments.items()}}
  self.proof={'doubleBackupMatched':True,'sha256':sha(self.source),'probeSerial':4025066983,'cpuHalted':False,'registers':dict(UOB=0,SLIB_CDR0=0,SLIB_CDR1=0),'flashSizeRegister':128,'deviceUidSha256':'a'*64,'optionBytes':16,'optionBytesSha256':'b'*64}
 def run_plan(self,**overrides):
  values=dict(source=self.source,second=self.source,base_desired=self.base,segments=self.segments,factory=self.factory,read_proof=self.proof);values.update(overrides);return compose(**values)
 def test_exact_preservation_and_no_execution(self):
  target,report=self.run_plan()
  self.assertEqual(target[:8192],self.source[:8192]);self.assertEqual(target[0x16000:0x17000],self.source[0x16000:0x17000]);self.assertEqual(target[0x1f000:],self.source[0x1f000:])
  self.assertFalse(report['flashExecuted']);self.assertFalse(report['protectionChanged']);self.assertTrue(report['requiresExplicitInstallationAndProtectionAuthorization'])
  self.assertNotIn(0x08018800,[x['address'] for x in report['writes']])
 def test_mismatched_backup_or_snapshot_rejected(self):
  with self.assertRaises(ValueError):self.run_plan(second=bytes(131072))
  for field,value in [('sha256','0'*64),('probeSerial',1),('cpuHalted',True),('optionBytes',0),('flashSizeRegister',256)]:
   with self.assertRaises(ValueError):self.run_plan(read_proof={**self.proof,field:value})
 def test_protected_or_incomplete_registers_rejected(self):
  for regs in [dict(UOB=2,SLIB_CDR0=0,SLIB_CDR1=0),dict(UOB=0,SLIB_CDR0=8,SLIB_CDR1=0),{}]:
   with self.assertRaises(ValueError):self.run_plan(read_proof={**self.proof,'registers':regs})
 def test_nonempty_reserved_page_never_erased(self):
  source=bytearray(self.source);source[0x18000]=0;source=bytes(source)
  with self.assertRaises(ValueError):self.run_plan(source=source,second=source,read_proof={**self.proof,'sha256':sha(source)})
 def test_changes_outside_reviewed_regions_rejected(self):
  for at in [10,0x16010,0x19c00,0x1f020]:
   changed=bytearray(self.base);changed[at]^=1
   with self.assertRaises(ValueError):self.run_plan(base_desired=bytes(changed))
 def test_changed_factory_material_or_firmware_rejected(self):
  segments=dict(self.segments);segments['slib_data']=bytes(1024)
  with self.assertRaises(ValueError):self.run_plan(segments=segments)
  with self.assertRaises(ValueError):self.run_plan(factory={**self.factory,'applicationSha256':'0'*64})
 def test_counter_and_instruction_page_cannot_be_preconsumed(self):
  for name in ['monotonic_candidate','slib_instruction']:
   segments=dict(self.segments);segments[name]=bytes(len(segments[name]));factory=copy.deepcopy(self.factory);factory['segmentsSha256'][name]=sha(segments[name])
   with self.assertRaises(ValueError):self.run_plan(segments=segments,factory=factory)
if __name__=='__main__':unittest.main()
