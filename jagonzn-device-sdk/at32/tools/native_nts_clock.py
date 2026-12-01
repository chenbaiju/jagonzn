"""有界NTS区间交集：采用真实认证误差区间，不取平均、不降低100ms预算。

信任冻结客户端及两家明确允许的授时机构；NTS认证不证明服务器自身诚实。
以共享OS单调时钟交接，100ppm漂移、120秒保留、至少两家来源；矛盾区间锁定拒签。
"""
import hashlib,json,math,subprocess,threading,time
from pathlib import Path

SOURCES=('time.cloudflare.com','nts.meta.com')
SCHEDULE=(('time.cloudflare.com',0),('nts.meta.com',0),('time.cloudflare.com',1),('nts.meta.com',0))

class IntervalClock:
 def __init__(self,*,monotonic=time.perf_counter):
  self.monotonic=monotonic;self.samples=[];self.reason='not-sampled';self.faulted=False
  self.lock=threading.RLock();self.last_proof=None
 def _interval(self,now):
  self.samples=[s for s in self.samples if 0<=now-s['anchor_mono_seconds']<=120][-8:]
  if not self.samples:raise ValueError('no-fresh-nts-sample')
  lo=max(s['utc_ms']-s['anchor_mono_seconds']*1000-s['bound_ms']-(now-s['anchor_mono_seconds'])*.1 for s in self.samples)
  hi=min(s['utc_ms']-s['anchor_mono_seconds']*1000+s['bound_ms']+(now-s['anchor_mono_seconds'])*.1 for s in self.samples)
  if lo>hi:
   self.faulted=True;raise ValueError('inconsistent-authenticated-intervals')
  return lo,hi
 def add(self,sample):
  with self.lock:
   if self.faulted:raise ValueError('clock-conflict-latched')
   now=self.monotonic()
   if not isinstance(sample,dict):raise ValueError('invalid-time-sample')
   if sample.get('verified') is not True or sample.get('source') not in SOURCES:raise ValueError('unverified-source')
   for name in ('utc_ms','anchor_mono_seconds','bound_ms'):
    if type(sample.get(name)) not in (int,float) or not math.isfinite(sample[name]):raise ValueError('invalid-time-number')
   if not 1704067200000<=sample['utc_ms']<=4102444799999 or not 0<sample['bound_ms']<=2000 or not 0<=now-sample['anchor_mono_seconds']<=3:raise ValueError('invalid-sample-bound-or-age')
   self.samples.append(dict(sample));self._interval(now)
 def _qualified(self,now):
  if self.faulted:raise ValueError('clock-conflict-latched')
  lo,hi=self._interval(now)
  if len({s['source'] for s in self.samples})<2:raise ValueError('missing-independent-source')
  # 返回整数毫秒向下取整的误差亦计入预算，不能只计算网络区间宽度。
  bound=(hi-lo)/2+1.001
  if bound>=100:raise ValueError('clock-error-budget')
  self.last_proof={'bound_ms':bound,'sampleCount':len(self.samples),'sources':sorted({s['source'] for s in self.samples}),'maximumAgeSeconds':max(now-s['anchor_mono_seconds'] for s in self.samples),'healthy':True}
  return lo,hi
 def __call__(self):
  with self.lock:
   try:
    self._qualified(self.monotonic())
    self.reason='ok';return True
   except ValueError as error:self.reason=str(error);self.last_proof=None;return False
 def now(self):
  with self.lock:
   at=self.monotonic()
   try:lo,hi=self._qualified(at)
   except ValueError as error:
    self.reason=str(error);self.last_proof=None;raise RuntimeError('No healthy NTS interval clock: '+self.reason) from error
   return int(at*1000+(lo+hi)/2)

class NativeNtsClock(IntervalClock):
 def __init__(self,probe,sha256,**kwargs):
  super().__init__(**kwargs);self.probe=Path(probe);self.sha256=sha256
  self.stop=threading.Event();self.ready=threading.Event();self.thread=None;self.last_query=None
 def query(self,host,index):
  if (host,index) not in SCHEDULE:raise ValueError('unreviewed NTS source or address')
  if len(self.sha256)!=64 or hashlib.sha256(self.probe.read_bytes()).hexdigest()!=self.sha256:
   with self.lock:self.faulted=True;self.last_proof=None;self.reason='NTS probe hash mismatch'
   raise ValueError('NTS probe hash mismatch')
  result=subprocess.run([str(self.probe.resolve()),'-server',host,'-address-index',str(index)],capture_output=True,timeout=3)
  if result.returncode or len(result.stdout)>4096:raise ValueError('authenticated-nts-query-failed')
  sample=json.loads(result.stdout)
  if not isinstance(sample,dict):raise ValueError('invalid NTS probe response')
  if sample.get('source')!=host:raise ValueError('NTS source mismatch')
  self.add(sample);self.last_query={'source':host,'success':True}
  if self():self.ready.set()
 def _worker(self):
  index=0
  # 首次按公开服务iburst语义最多8个请求，容忍偶发丢包；随后每家每64秒查询一次。
  while not self.stop.is_set():
   host,address=SCHEDULE[index%len(SCHEDULE)]
   try:self.query(host,address)
   except (ValueError,OSError,TypeError,subprocess.SubprocessError) as error:
    self.last_query={'source':host,'success':False,'reason':type(error).__name__}
   index+=1
   if self.faulted:return
   if self.stop.wait(1 if index<8 else 32):return
 def start(self):
  if self.thread is not None:raise ValueError('NTS sampler already started')
  self.thread=threading.Thread(target=self._worker,name='authenticated-nts-clock',daemon=True);self.thread.start()
 def close(self):
  self.stop.set()
  if self.thread:self.thread.join(timeout=4)
