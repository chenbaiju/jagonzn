import hashlib,json,math,random,subprocess,sys,tempfile,unittest
from pathlib import Path
from unittest.mock import patch
from types import SimpleNamespace
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from native_nts_clock import IntervalClock,NativeNtsClock

BASE=1792740000000
def sample(source,at,offset,bound):return {'verified':True,'source':source,'anchor_mono_seconds':at,'utc_ms':BASE+at*1000+offset,'bound_ms':bound}

class Cases(unittest.TestCase):
 def test_intersection_of_authenticated_bounds_not_average(self):
  now=[1];clock=IntervalClock(monotonic=lambda:now[0])
  clock.add(sample('time.cloudflare.com',1,-60,130));self.assertFalse(clock())
  clock.add(sample('nts.meta.com',1,50,110))
  self.assertTrue(clock());self.assertAlmostEqual(clock.last_proof['bound_ms'],66.001,places=3)
  self.assertLessEqual(abs(clock.now()-(BASE+1000)),clock.last_proof['bound_ms'])
 def test_single_authority_cannot_qualify_by_repetition(self):
  clock=IntervalClock(monotonic=lambda:1)
  for _ in range(4):clock.add(sample('time.cloudflare.com',1,0,10))
  self.assertFalse(clock());self.assertEqual(clock.reason,'missing-independent-source')
 def test_conflicting_authenticated_intervals_latch_refusal(self):
  clock=IntervalClock(monotonic=lambda:1);clock.add(sample('time.cloudflare.com',1,0,10))
  with self.assertRaises(ValueError):clock.add(sample('nts.meta.com',1,50,10))
  self.assertFalse(clock())
  with self.assertRaises(ValueError):clock.add(sample('nts.meta.com',1,0,10))
  with self.assertRaises(RuntimeError):clock.now()
 def test_finite_bound_freshness_and_invalid_source(self):
  for field,value in [('verified',False),('source','unreviewed'),('utc_ms',float('nan')),('bound_ms',float('inf')),('bound_ms',0),('anchor_mono_seconds',5),('anchor_mono_seconds',-3)]:
   clock=IntervalClock(monotonic=lambda:1);s=sample('time.cloudflare.com',1,0,10);s[field]=value
   with self.assertRaises(ValueError):clock.add(s)
 def test_expiry_drift_and_final_integer_millisecond_budget(self):
  now=[1];clock=IntervalClock(monotonic=lambda:now[0])
  clock.add(sample('time.cloudflare.com',1,0,98));clock.add(sample('nts.meta.com',1,0,98));self.assertTrue(clock())
  now[0]=12;self.assertFalse(clock());self.assertEqual(clock.reason,'clock-error-budget')
  now[0]=122;self.assertFalse(clock())
  with self.assertRaises(RuntimeError):clock.now()
 def test_randomized_true_time_remains_in_qualified_interval(self):
  rng=random.Random(20261023)
  for _ in range(200):
   now=[1];clock=IntervalClock(monotonic=lambda:now[0])
   for source in ['time.cloudflare.com','nts.meta.com']*2:
    bound=rng.uniform(5,190);offset=rng.uniform(-bound,bound)
    clock.add(sample(source,1,offset,bound))
   now[0]=rng.uniform(1,100)
   if clock():self.assertLessEqual(abs(clock.now()-(BASE+now[0]*1000)),clock.last_proof['bound_ms'])
 def test_probe_hash_is_checked_before_process_launch(self):
  clock=NativeNtsClock('does-not-exist','invalid')
  with patch('native_nts_clock.subprocess.run') as process:
   with self.assertRaises(ValueError):clock.query('nts.meta.com',0)
   process.assert_not_called()
 def test_periodic_refresh_replaces_expired_samples(self):
  now=[1];clock=IntervalClock(monotonic=lambda:now[0])
  for source in ('time.cloudflare.com','nts.meta.com'):clock.add(sample(source,1,0,30))
  self.assertTrue(clock());first=clock.now()
  for at,source in [(60,'time.cloudflare.com'),(64,'nts.meta.com')]:
   now[0]=at;clock.add(sample(source,at,0,30))
  now[0]=122;self.assertTrue(clock());self.assertEqual(len(clock.samples),2);self.assertGreater(clock.now(),first)
  now[0]=185;self.assertFalse(clock())
 def test_invalid_probe_json_source_and_timeout_never_added(self):
  with tempfile.TemporaryDirectory() as folder:
   binary=Path(folder)/'synthetic-probe';binary.write_bytes(b'synthetic')
   clock=NativeNtsClock(binary,hashlib.sha256(binary.read_bytes()).hexdigest(),monotonic=lambda:1)
   for data in [b'[]',b'null',b'{',json.dumps(sample('nts.meta.com',1,0,10)).encode(),json.dumps({**sample('time.cloudflare.com',1,0,10),'verified':False}).encode()]:
    with patch('native_nts_clock.subprocess.run',return_value=SimpleNamespace(returncode=0,stdout=data)):
     with self.assertRaises(ValueError):clock.query('time.cloudflare.com',0)
    self.assertEqual(clock.samples,[])
   with patch('native_nts_clock.subprocess.run',side_effect=subprocess.TimeoutExpired('synthetic',3)):
    with self.assertRaises(subprocess.TimeoutExpired):clock.query('time.cloudflare.com',0)
   self.assertFalse(clock())
 def test_integrity_failure_invalidates_previously_healthy_clock(self):
  clock=NativeNtsClock('unused','invalid',monotonic=lambda:1)
  for source in ('time.cloudflare.com','nts.meta.com'):clock.add(sample(source,1,0,10))
  self.assertTrue(clock())
  with self.assertRaises(ValueError):clock.query('time.cloudflare.com',0)
  self.assertFalse(clock())
 def test_failed_queries_do_not_crash_sampler_or_busy_loop(self):
  clock=NativeNtsClock('unused','invalid');delays=[]
  class Stop:
   def is_set(self):return False
   def wait(self,delay):delays.append(delay);return len(delays)>=9
  clock.stop=Stop()
  with patch.object(clock,'query',side_effect=subprocess.TimeoutExpired('synthetic',3)) as query:clock._worker()
  self.assertEqual(query.call_count,9);self.assertEqual(delays,[1]*7+[32,32]);self.assertFalse(clock.last_query['success'])
 def test_no_arbitrary_source_or_address_execution(self):
  clock=NativeNtsClock('unused','invalid')
  with patch('native_nts_clock.subprocess.run') as run:
   for source,index in [('unreviewed',0),('time.cloudflare.com',2),('nts.meta.com',1)]:
    with self.assertRaises(ValueError):clock.query(source,index)
   run.assert_not_called()
if __name__=='__main__':unittest.main()
