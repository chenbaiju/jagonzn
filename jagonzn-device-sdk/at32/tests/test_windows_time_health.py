import sys,unittest,subprocess
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from windows_time_health import assess,WindowsTimeHealth
from signed_time_server import TimeSigner
from cryptography.hazmat.primitives.asymmetric import ec
GOOD="""Leap Indicator: 0(no warning)
Stratum: 2 (secondary)
Root Delay: 0.002s
Root Dispersion: 0.001s
Phase Offset: -0.001s
State Machine: 2 (Sync)
Last Sync Error: 0 (Success)
Time since Last Good Sync Time: 1.0s
Source: authorized.example
"""
class Cases(unittest.TestCase):
 def test_live_status_bound(self):
  result=assess(GOOD,{'authorized.example'},.001)
  self.assertTrue(result.healthy);self.assertAlmostEqual(result.bound_ms,4.1)
 def test_stale_and_large_error_refused(self):
  self.assertEqual(assess(GOOD.replace('1.0s','1000.0s'),{'authorized.example'},.001).reason,'stale-sync')
  self.assertEqual(assess(GOOD.replace('0.001s','3.8s'),{'authorized.example'},.001).reason,'clock-error-budget')
 def test_bad_sync_source_duplicate_missing(self):
  for text in [GOOD.replace('0(no warning)','3(no warning)'),GOOD.replace('2 (Sync)','0 (Sync)'),GOOD.replace('0 (Success)','5 (Failure)'),GOOD.replace('0.002s','-0.002s'),GOOD+'Source: authorized.example\n',GOOD.replace('Root Delay: 0.002s\n','')]:
   self.assertFalse(assess(text,{'authorized.example'},.001).healthy)
  self.assertFalse(assess(GOOD,{'other.example'},.001).healthy)
  self.assertFalse(assess(GOOD,set(),.001).healthy)
 def test_chinese_status(self):
  from windows_time_health import LABELS
  text=GOOD
  for labels in LABELS.values():text=text.replace(labels[0]+':',labels[-1]+':')
  self.assertTrue(assess(text,{'authorized.example'},.001).healthy)
 def test_query_failure_is_not_cached_success(self):
  ticks=iter([0,.001,1,1.001]);calls=[GOOD,OSError('unavailable')]
  def runner():
   value=calls.pop(0)
   if isinstance(value,Exception):raise value
   return value
  health=WindowsTimeHealth({'authorized.example'},runner=runner,monotonic=lambda:next(ticks))
  self.assertTrue(health());self.assertFalse(health());self.assertEqual(health.last.reason,'query-failed')
 def test_unhealthy_clock_never_signs(self):
  health=WindowsTimeHealth({'authorized.example'},runner=lambda:GOOD.replace('0.001s','3.8s'))
  signer=TimeSigner(ec.generate_private_key(ec.SECP256R1()),lambda:1792650000000,health)
  with self.assertRaises(RuntimeError):signer.respond(b'TLTQ\x01\x00P\x00'+bytes(8)+b'i'*32+b'n'*32)
if __name__=='__main__':unittest.main()
