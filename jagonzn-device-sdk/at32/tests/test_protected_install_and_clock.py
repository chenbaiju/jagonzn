import sys,unittest,math
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from slib_install_plan import profile,plan,long_config_wire,validate_application
from roughtime_clock import RoughtimeClock
class Cases(unittest.TestCase):
 def test_factory_material_rejects_experimental_or_unbound_application(self):
  import hashlib
  image=b'synthetic application';base=dict(layoutVersion=3,notFlashable=False,linkExit=0,axfHexBinIdentical=True,realBoardProviderSupplied=True,binarySha256=hashlib.sha256(image).hexdigest())
  validate_application(base,image)
  for changes in (dict(layoutVersion=4,notFlashable=True),dict(layoutVersion=4,notFlashable=False),dict(notFlashable=True),dict(binarySha256='0'*64)):
   with self.assertRaises(ValueError):validate_application({**base,**changes},image)
 def test_install_plan_never_executes_and_preserves_regions(self):
  identity=b'i'*32;p=profile(identity,'slot:factory','a'*64,b'k'*32,b's'*32,b'n'*16);r=plan(identity,p)
  self.assertEqual(len(p),288);self.assertFalse(r['executable']);self.assertTrue(r['requiresExplicitProtectionAuthorization'])
  regions=r['regions']
  for left,right in zip(regions,regions[1:]):self.assertLessEqual(left['endExclusive'],right['start'])
  self.assertLessEqual(regions[-1]['endExclusive'],0x0801e800)
 def test_factory_rejects_missing_entropy_or_bad_slot(self):
  for reference,key in [('wrong',b'k'*32),('slot:factory',bytes(32)),('slot:factory',b'\xff'*32)]:
   with self.assertRaises(ValueError):profile(b'i'*32,reference,'a'*64,key,b's'*32,b'n'*16)
 def test_signed_time_uses_monotonic_not_local_wall_clock(self):
  ticks=iter([1,1.02,1.05]);clock=RoughtimeClock('unused','',runner=lambda:{'verified':True,'midpoint_ms':1792650000000,'radius_ms':1},monotonic=lambda:next(ticks))
  self.assertTrue(clock());self.assertEqual(clock.now(),1792650000040)
 def test_no_reply_bad_signature_or_error_budget_rejected(self):
  for result in [{'verified':False,'midpoint_ms':1792650000000,'radius_ms':1},{'verified':True,'midpoint_ms':1792650000000,'radius_ms':100}, {'verified':True,'midpoint_ms':1792650000000,'radius_ms':float('nan')}]:
   clock=RoughtimeClock('unused','',runner=lambda:result);self.assertFalse(clock())
   with self.assertRaises(RuntimeError):clock.now()
 def test_sample_expiry(self):
  ticks=iter([1,1.01,4]);clock=RoughtimeClock('unused','',runner=lambda:{'verified':True,'midpoint_ms':1792650000000,'radius_ms':1},monotonic=lambda:next(ticks))
  self.assertTrue(clock())
  with self.assertRaises(RuntimeError):clock.now()
 def test_nonfinite_monotonic_duration_rejected(self):
  ticks=iter([1,float('nan')]);clock=RoughtimeClock('unused','',runner=lambda:{'verified':True,'midpoint_ms':1792650000000,'radius_ms':1},monotonic=lambda:next(ticks))
  self.assertFalse(clock())
 def test_factory_configuration_matches_device_contract(self):
  from cryptography.hazmat.primitives.asymmetric import ec
  from cryptography.hazmat.primitives import serialization
  point=ec.generate_private_key(ec.SECP256R1()).public_key().public_bytes(serialization.Encoding.X962,serialization.PublicFormat.UncompressedPoint)
  spec=dict(hostname='mqtt.test',project='project_1',device='device_1',client_id='client_1',model='1.1.0',ip='192.168.1.99',port=18883,time_port=18884,ca_dn='30',ca_point=point.hex())
  self.assertEqual(len(long_config_wire(spec,'slot:factory',point)),768)
  for name,value in [('hostname','a..test'),('hostname','-bad.test'),('project','bad/topic'),('model','01.1.0'),('model','65536.1.0'),('ip','0.1.2.3'),('ip','240.1.2.3'),('ca_dn','00')]:
   with self.assertRaises(ValueError):long_config_wire({**spec,name:value},'slot:factory',point)
if __name__=='__main__':unittest.main()
