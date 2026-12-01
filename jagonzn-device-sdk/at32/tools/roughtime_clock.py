"""固定公钥官方Roughtime客户端的有界UTC适配；不修改主机时钟，无不安全回退。"""
import hashlib,json,math,subprocess,time
from pathlib import Path

class RoughtimeClock:
 def __init__(self,client,sha256,*,runner=None,monotonic=time.monotonic):
  self.client=Path(client);self.sha256=sha256;self.runner=runner or self._query;self.monotonic=monotonic
  self.anchor=None;self.reason='not-sampled'
 def _query(self):
  if len(self.sha256)!=64 or hashlib.sha256(self.client.read_bytes()).hexdigest()!=self.sha256:
   raise ValueError('Roughtime client hash mismatch')
  r=subprocess.run([str(self.client.resolve())],capture_output=True,timeout=1)
  if r.returncode or len(r.stdout)>4096:raise ValueError('Roughtime query failed')
  return json.loads(r.stdout)
 def __call__(self):
  self.anchor=None;start=self.monotonic()
  try:
   result=self.runner();end=self.monotonic();elapsed=end-start
   midpoint=result['midpoint_ms'];radius=result['radius_ms']
   if result.get('verified') is not True or type(midpoint) is not int or not 1704067200000<=midpoint<=4102444799999:
    raise ValueError('unverified-or-invalid-time')
   if type(radius) not in (int,float) or not math.isfinite(radius) or radius<0 or not math.isfinite(elapsed) or elapsed<0:
    raise ValueError('invalid-radius-or-duration')
   bound=radius+elapsed*1000
   if bound>=100:raise ValueError('clock-error-budget')
   self.anchor=(midpoint+elapsed*500,end,bound);self.reason='ok';return True
  except (KeyError,OSError,ValueError,TypeError,subprocess.SubprocessError) as error:
   self.reason=str(error);return False
 def now(self):
  if self.anchor is None:raise RuntimeError('No authenticated time sample')
  utc,at,bound=self.anchor;age=self.monotonic()-at
  if not math.isfinite(age) or age<0 or age>2 or bound+age*.1>=100:raise RuntimeError('Authenticated time expired')
  return int(utc+age*1000)
