"""从本机可信chronyd获取NTS认证虚拟时钟；不调整系统时间，不接受普通NTP回退。

须在chronyd所在Linux环境运行，使用私有Unix套接字和审查过的chronyc摘要。
chronyd应以-x启动，只配置nts来源；安装/启动由操作者管理，本模块不启动服务。
"""
import datetime,hashlib,math,os,re,subprocess,time
from pathlib import Path

def fields(text):
 result={}
 for line in text.splitlines():
  if ':' not in line:continue
  key,value=line.split(':',1);key=key.strip()
  if key in result:raise ValueError('duplicate-chrony-field')
  result[key]=value.strip()
 return result

def number(value):
 match=re.match(r'^([+-]?[0-9]+(?:\.[0-9]+)?)(?:\s|$)',value)
 if not match:raise ValueError('invalid-chrony-number')
 value=float(match[1])
 if not math.isfinite(value):raise ValueError('nonfinite-chrony-number')
 return value

def assess(tracking,ntpdata,authdata,wall,elapsed):
 t=fields(tracking);p=fields(ntpdata)
 reference=re.fullmatch(r'([0-9A-F]{8}) \(([0-9.]+)\)',t['Reference ID'])
 if not reference or p['Remote address']!=f'{reference[2]} ({reference[1]})':raise ValueError('source-changed-or-unsupported')
 ip=reference[2]
 if not re.search(r'^'+re.escape(ip)+r'\s+NTS\s+\d+\s+(?:15|30)\s+\d+\s+\d+\s+\d+\s+0\s+[1-9]\d*\s+\d+\s*$',authdata,re.M):raise ValueError('no-established-nts')
 if p['Authenticated']!='Yes' or p['Mode']!='Server' or p['Leap status']!='Normal' or t['Leap status']!='Normal' or not 1<=number(t['Stratum'])<=15 or number(p['Total good RX'])<1:raise ValueError('not-authenticated-and-synchronized')
 offset=re.fullmatch(r'([0-9]+\.[0-9]+) seconds (fast|slow) of NTP time',t['System time'])
 if not offset:raise ValueError('invalid-clock-offset')
 correction=float(offset[1])*(-1 if offset[2]=='fast' else 1)
 reference_time=datetime.datetime.strptime(t['Ref time (UTC)'],'%a %b %d %H:%M:%S %Y').replace(tzinfo=datetime.timezone.utc).timestamp()
 age=wall+correction-reference_time
 delay=number(t['Root delay']);dispersion=number(t['Root dispersion']);skew=number(t['Skew'])
 if not all(math.isfinite(x) for x in (wall,elapsed,age,correction)) or not 0<=age<=120 or min(delay,dispersion,skew,elapsed)<0:raise ValueError('stale-or-invalid-clock')
 bound=(delay/2+dispersion+abs(number(t['Last offset']))+elapsed+age*max(skew,100)/1e6)*1000
 if bound>=100:raise ValueError('clock-error-budget')
 utc=(wall+correction)*1000
 if not 1704067200000<=utc<=4102444799999:raise ValueError('clock-range')
 return utc,bound

class ChronyClock:
 def __init__(self,client,sha256,socket,*,runner=None,monotonic=time.monotonic,wall=time.time):
  self.client=Path(client);self.sha256=sha256;self.socket=socket;self.runner=runner or self._run
  self.monotonic=monotonic;self.wall=wall;self.anchor=None;self.reason='not-sampled'
 def _run(self,command):
  if os.name=='nt' or len(self.sha256)!=64 or hashlib.sha256(self.client.read_bytes()).hexdigest()!=self.sha256:raise ValueError('chronyc-platform-or-hash')
  result=subprocess.run([str(self.client.resolve()),'-n','-h',self.socket,*command.split()],env={**os.environ,'LC_ALL':'C'},capture_output=True,timeout=.15)
  if result.returncode or len(result.stdout)>16384:raise ValueError('chronyc-query')
  return result.stdout.decode('ascii')
 def __call__(self):
  self.anchor=None;start=self.monotonic();wall_start=self.wall()
  try:
   before=self.runner('tracking');ref=fields(before)['Reference ID']
   match=re.fullmatch(r'[0-9A-F]{8} \(([0-9.]+)\)',ref)
   if not match:raise ValueError('unsupported-source')
   peer=self.runner('ntpdata '+match[1]);auth=self.runner('authdata');after=self.runner('tracking')
   if fields(after)['Reference ID']!=ref or fields(after)['Ref time (UTC)']!=fields(before)['Ref time (UTC)']:raise ValueError('clock-sample-changed')
   end=self.monotonic();wall_end=self.wall();elapsed=end-start
   if abs((wall_end-wall_start)-elapsed)>.005:raise ValueError('wall-clock-step')
   utc,bound=assess(after,peer,auth,wall_end,elapsed)
   self.anchor=(utc,end,bound);self.reason='ok';return True
  except (KeyError,ValueError,OSError,UnicodeError,subprocess.SubprocessError) as error:
   self.reason=str(error);return False
 def now(self):
  if self.anchor is None:raise RuntimeError('No healthy NTS clock')
  utc,at,bound=self.anchor;age=self.monotonic()-at
  if not math.isfinite(age) or not 0<=age<=2 or bound+age*.1>=100:raise RuntimeError('NTS clock expired')
  return int(utc+age*1000)
