"""读取Windows Time实时状态并计算保守运行健康界限；不修改系统时间/服务。
来源可信性由运维白名单及系统时间同步配置保证；状态文本本身不是NTS认证证据。
"""
from dataclasses import dataclass
import ctypes
import math
import os
import re
import subprocess
import time

@dataclass(frozen=True)
class Health:
    healthy: bool
    reason: str
    source: str = ""
    bound_ms: float | None = None
    sync_age_seconds: float | None = None

LABELS = {
 'leap': ('Leap Indicator', 'Leap 指示符'),
 'stratum': ('Stratum', '层次'),
 'delay': ('Root Delay', '根延迟'),
 'dispersion': ('Root Dispersion', '根分散'),
 'offset': ('Phase Offset', '相位偏移'),
 'state': ('State Machine', '计算机状态'),
 'error': ('Last Sync Error', '上次同步错误'),
 'age': ('Time since Last Good Sync Time', '上次成功同步时间后的时间'),
 'source': ('Source', '源'),
}

def assess(text, trusted_sources, query_seconds, *, max_bound_ms=100, max_sync_age=120, drift_ppm=100):
    if not trusted_sources or not all(isinstance(x,str) and x for x in trusted_sources):
        return Health(False,'missing-trusted-source-policy')
    if not all(math.isfinite(x) and x>=0 for x in (query_seconds,max_bound_ms,max_sync_age,drift_ppm)):
        return Health(False,'invalid-policy')
    values={}
    for line in text.splitlines():
        if ':' not in line:continue
        label,value=line.split(':',1)
        for key,labels in LABELS.items():
            if label.strip() in labels:
                if key in values:return Health(False,'duplicate-status-field')
                values[key]=value.strip()
    if set(values)!=set(LABELS):return Health(False,'missing-status-field')
    def number(key,seconds=False):
        pattern=r'([+-]?(?:[0-9]+(?:\.[0-9]+)?|\.[0-9]+))'+(r's' if seconds else r'(?:\s|\(|$)')
        match=re.match(pattern,values[key])
        if not match:raise ValueError(key)
        return float(match[1])
    try:
        leap=number('leap');stratum=number('stratum');state=number('state');error=number('error')
        delay=number('delay',True);dispersion=number('dispersion',True);offset=number('offset',True);age=number('age',True)
    except ValueError:return Health(False,'invalid-status-number')
    source=values['source']
    if source not in trusted_sources:return Health(False,'untrusted-source',source)
    if leap!=0 or not 1<=stratum<=15 or not stratum.is_integer() or state!=2 or error!=0:
        return Health(False,'unsynchronized',source)
    if delay<0 or dispersion<0 or age<0:return Health(False,'negative-status-bound',source)
    bound=(delay/2+dispersion+abs(offset)+query_seconds+age*drift_ppm/1_000_000)*1000
    if not math.isfinite(bound):return Health(False,'nonfinite-status-bound',source)
    if age>max_sync_age:return Health(False,'stale-sync',source,bound,age)
    return Health(bound<=max_bound_ms,'ok' if bound<=max_bound_ms else 'clock-error-budget',source,bound,age)

class WindowsTimeHealth:
    def __init__(self,trusted_sources,*,runner=None,monotonic=time.monotonic):
        self.trusted_sources=frozenset(trusted_sources);self.runner=runner or self._run
        self.monotonic=monotonic;self.last=Health(False,'not-sampled')
    @staticmethod
    def _run():
        if os.name!='nt':raise OSError('Windows Time unavailable')
        encoding='cp'+str(ctypes.windll.kernel32.GetACP())
        result=subprocess.run(['w32tm.exe','/query','/status','/verbose'],capture_output=True,timeout=.5,creationflags=subprocess.CREATE_NO_WINDOW)
        if result.returncode:raise OSError('Windows Time query failed')
        return result.stdout.decode(encoding,errors='strict')
    def __call__(self):
        start=self.monotonic()
        try:
            text=self.runner();elapsed=self.monotonic()-start
            if elapsed<0:raise ValueError('monotonic clock regressed')
            self.last=assess(text,self.trusted_sources,elapsed)
        except (OSError,ValueError,UnicodeError,subprocess.SubprocessError):self.last=Health(False,'query-failed')
        return self.last.healthy
