import datetime,sys,unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from chrony_clock import ChronyClock,assess
from signed_time_server import TimeSigner
from cryptography.hazmat.primitives.asymmetric import ec

TRACK='''Reference ID : C23ACF50 (194.58.207.80)
Stratum : 2
Ref time (UTC) : Fri Oct 23 08:36:57 2026
System time : 0.010000000 seconds fast of NTP time
Last offset : -0.001 seconds
Skew : 1.0 ppm
Root delay : 0.020 seconds
Root dispersion : 0.001 seconds
Leap status : Normal
'''
PEER='''Remote address : 194.58.207.80 (C23ACF50)
Authenticated : Yes
Mode : Server
Leap status : Normal
Total good RX : 4
'''
AUTH='194.58.207.80 NTS 1 15 256 3 0 0 8 100\n'
NOW=datetime.datetime(2026,10,23,8,36,58,tzinfo=datetime.timezone.utc).timestamp()
class Cases(unittest.TestCase):
 def test_virtual_clock_corrects_without_changing_system_clock(self):
  utc,bound=assess(TRACK,PEER,AUTH,NOW,.002)
  self.assertAlmostEqual(utc,NOW*1000-10);self.assertLess(bound,100)
 def test_no_unauthenticated_plain_ntp_or_bad_source_fallback(self):
  for t,p,a in [(TRACK,PEER.replace('Yes','No'),AUTH),(TRACK,PEER,AUTH.replace('NTS','SK')),(TRACK.replace('Normal','Not synchronised'),PEER,AUTH),(TRACK,PEER.replace('C23ACF50','00000000'),AUTH),(TRACK,PEER,AUTH.replace(' 0 8 100',' 1 8 100'))]:
   with self.assertRaises(ValueError):assess(t,p,a,NOW,.002)
 def test_error_bound_age_and_nonfinite_rejection(self):
  for t,wall,elapsed in [(TRACK.replace('0.020','0.225'),NOW,.002),(TRACK,NOW+121,.002),(TRACK,float('nan'),.002),(TRACK,NOW,float('inf')),(TRACK,NOW,-1),(TRACK+'Root delay : 0\n',NOW,.002)]:
   with self.assertRaises(ValueError):assess(t,PEER,AUTH,wall,elapsed)
 def test_live_adapter_handoff_expiry_and_fail_closed_signer(self):
  responses={'tracking':TRACK,'ntpdata 194.58.207.80':PEER,'authdata':AUTH}
  ticks=iter([1,1.002,1.01,4]);walls=iter([NOW,NOW+.002])
  clock=ChronyClock('unused','','unused',runner=responses.__getitem__,monotonic=lambda:next(ticks),wall=lambda:next(walls))
  self.assertTrue(clock());self.assertAlmostEqual(clock.now(),int((NOW+.002-.01+.008)*1000),delta=1)
  with self.assertRaises(RuntimeError):clock.now()
  clock=ChronyClock('unused','','unused',runner=lambda command:responses[command].replace('Yes','No'))
  signer=TimeSigner(ec.generate_private_key(ec.SECP256R1()),clock.now,clock)
  with self.assertRaises(RuntimeError):signer.respond(b'TLTQ\x01\x00P\x00'+bytes(8)+b'i'*32+b'n'*32)
 def test_source_change_and_wall_step_rejected(self):
  for wall_end,changed in [(NOW+1,False),(NOW+.002,True)]:
   calls=iter([TRACK,PEER,AUTH,TRACK.replace('08:36:57','08:36:58') if changed else TRACK]);ticks=iter([1,1.002]);walls=iter([NOW,wall_end])
   clock=ChronyClock('unused','','unused',runner=lambda _:next(calls),monotonic=lambda:next(ticks),wall=lambda:next(walls))
   self.assertFalse(clock())
   with self.assertRaises(RuntimeError):clock.now()
if __name__=='__main__':unittest.main()
