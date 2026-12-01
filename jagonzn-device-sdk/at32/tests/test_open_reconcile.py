"""PC对账使用实际C页引擎，验证反例、逐页边界与中断后的未知保护。"""
import copy,json,struct,subprocess,tempfile,unittest,uuid,zlib
from pathlib import Path
import test_native_package as fixtures
from test_native_tools import Target
from test_host import linux_path
from native_pc_upgrade import sha
from native_open_reconcile import prepare,execute,active

SDK=Path(__file__).resolve().parents[1]
IDENTITY='01a13f6b-03be-70f7-9691-674de52f02e0'
COUNT_UTC=1792065342
def page(magic,commit):
    p=bytearray(b'\xff'*1024);struct.pack_into('<4I',p,0,magic,1,1,3);struct.pack_into('<I',p,1020,commit);return p
def finish(p):struct.pack_into('<I',p,1016,zlib.crc32(p[:1016]));return p
def business():
    j=page(0x314a4c54,0x434a4c54);j[16:32]=uuid.UUID(IDENTITY).bytes;j[32:64]=b'D'*32
    struct.pack_into('<3I',j,64,2,0,0);struct.pack_into('<Q',j,984,0)
    q=page(0x31514c54,0x43514c54);struct.pack_into('<7I',q,12,1,3,0,1,0,COUNT_UTC,3)
    q[40:73]=b'1.0.0\0'+b'\xff'*27;struct.pack_into('<I',q,76,0)
    e=bytearray(96)
    for i in range(4):e[i*16:(i+1)*16]=uuid.UUID('01a13f6b-03be-70f7-9691-'+format(i+1,'012x')).bytes
    raw=bytearray(16);struct.pack_into('<II',raw,0,1,3);crc=0
    for x in raw[:15]:
        crc^=x
        for _ in range(8):crc=(crc>>1)^ (0x8c if crc&1 else 0)
    raw[15]=crc;e[64:80]=raw;struct.pack_into('<4I',e,80,0,8,0,0);q[80:176]=e
    return bytes(finish(q))+b'\xff'*1024+bytes(finish(j))+b'\xff'*1024

class Cases(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory();cls.engine=Path(cls.temp.name)/'engine'
        units=('mqtt','format','lock_uplink','lock_uart','lock_control','lock_outbox','lock_journal')
        args=['wsl','--exec','gcc','-std=c99','-Wall','-Wextra','-Werror','-O1','-DTL_FIXED_FORMAT','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie','-I'+linux_path(SDK/'src')]+[linux_path(SDK/'src'/('jagonzn_'+n+'.c')) for n in units]+[linux_path(SDK/'tools/open_reconcile_host.c'),'-o',linux_path(cls.engine)]
        r=subprocess.run(args,capture_output=True)
        if r.returncode:raise AssertionError((r.stdout+r.stderr).decode('utf8',errors='replace'))
    @classmethod
    def tearDownClass(cls):cls.temp.cleanup()
    def setUp(self):
        self.fixture=fixtures.Cases();self.fixture.setUp();self.addCleanup(self.fixture.tearDown)
        image,_,_=self.fixture.run_package();self.source=image[:0x1f000]+business()
        self.evidence=dict(deviceId='test-device',candidateAppSha256=sha(self.fixture.a),candidateBootSha256=sha(image[:8192]),command=dict(id=IDENTITY,deviceId='test-device',commandKey='openLock',status='TIMED_OUT',failureCode='RESPONSE_TIMEOUT'),human=dict(unlockObserved=True,relockObserved=True),countBefore=3,observedCount=4,uartCount=4,shadowCount=4,controllerUtc=COUNT_UTC+2)
        self.serial=4025066983;self.run_index=0
    def engine_result(self,source=None):
        source=self.source if source is None else source;self.run_index+=1
        a=self.fixture.root/('source'+str(self.run_index)+'.bin');b=self.fixture.root/('result'+str(self.run_index)+'.bin');a.write_bytes(source)
        r=subprocess.run(['wsl','--exec',linux_path(self.engine),linux_path(a),linux_path(b),IDENTITY,'4',str(COUNT_UTC+2)],capture_output=True)
        self.assertEqual(r.returncode,0,(r.stdout+r.stderr).decode('utf8',errors='replace'));return b.read_bytes()
    def plan(self):
        desired,r=prepare(self.source,self.source,self.engine_result(),self.evidence,self.serial)
        d=self.fixture.root/'plan';d.mkdir();o=self.fixture.root/'execution';o.mkdir()
        (d/'source-restore-128k.bin').write_bytes(self.source);(d/'desired-readback-128k.bin').write_bytes(desired);(d/'reconciliation-plan.json').write_text(json.dumps(r))
        return desired,r,d,o
    def test_actual_c_pages_and_two_inactive_pages_only(self):
        desired,r,_,_=self.plan();self.assertEqual([x['address'] for x in r['writes']],[0x0801f400,0x0801fc00]);self.assertEqual(desired[:0x1f000],self.source[:0x1f000])
        self.assertEqual(desired[0x1f000:0x1f400],self.source[0x1f000:0x1f400]);self.assertEqual(desired[0x1f800:0x1fc00],self.source[0x1f800:0x1fc00])
        _,q=active(desired,0x1f000,0x31514c54,0x43514c54);_,j=active(desired,0x1f800,0x314a4c54,0x434a4c54)
        self.assertEqual(q[80:176],self.source[0x1f050:0x1f0b0]);self.assertEqual(struct.unpack_from('<II',j,64),(5,4));self.assertFalse(r['oldCommandBecomesSuccess'])
    def test_incomplete_or_wrong_identity_evidence_refused(self):
        engine=self.engine_result()
        for field,value in [('shadowCount',5),('uartCount',5),('countBefore',4),('observedCount',True),('deviceId','other'),('candidateAppSha256','0'*64),('controllerUtc',COUNT_UTC-1)]:
            bad=copy.deepcopy(self.evidence);bad[field]=value
            with self.subTest(field=field),self.assertRaises(ValueError):prepare(self.source,self.source,engine,bad,self.serial)
        bad=copy.deepcopy(self.evidence);bad['human']['relockObserved']=False
        with self.assertRaises(ValueError):prepare(self.source,self.source,engine,bad,self.serial)
    def test_mismatched_backup_and_tampered_engine_output_refused(self):
        desired=self.engine_result()
        with self.assertRaises(ValueError):prepare(self.source,b'X'+self.source[1:],desired,self.evidence,self.serial)
        wrong=bytearray(desired);wrong[0x1f450]^=1
        with self.assertRaises(ValueError):prepare(self.source,self.source,bytes(wrong),self.evidence,self.serial)
    def test_v3_maintenance_contract_does_not_expand_with_common_parser(self):
        for version in (4,5):
            with self.subTest(version=version):
                modified=bytearray(self.source)
                q=bytearray(modified[0x1f000:0x1f400])
                struct.pack_into('<I',q,36,version)
                struct.pack_into('<3I',q,976,0,0,0)
                if version==5:struct.pack_into('<3H',q,988,0,9,0)
                modified[0x1f000:0x1f400]=finish(q)
                changed=bytes(modified)
                with self.assertRaisesRegex(ValueError,'业务页格式不匹配'):
                    prepare(changed,changed,changed,self.evidence,self.serial)
                src=self.fixture.root/f'unsupported-{version}.bin'
                dest=self.fixture.root/f'unsupported-result-{version}.bin'
                src.write_bytes(changed)
                result=subprocess.run(['wsl','--exec',linux_path(self.engine),linux_path(src),linux_path(dest),IDENTITY,'4',str(COUNT_UTC+2)],capture_output=True)
                self.assertEqual(result.returncode,4)
                self.assertFalse(dest.exists())
    def test_executor_exact_readback_halted_no_reset_and_explicit_idle(self):
        desired,r,d,o=self.plan();p=Target(self.source)
        with self.assertRaises(ValueError):execute(p,d,o,sha(desired))
        self.assertFalse(p.calls)
        result=execute(p,d,o,sha(desired),lock_idle=True)
        self.assertTrue(result['passed']);self.assertTrue(p.halted);self.assertEqual(bytes(p.flash),desired);self.assertFalse(result['resetExecuted'])
    def test_target_changed_before_write_refuses_without_flash_calls(self):
        desired,r,d,o=self.plan();p=Target(self.source);p.flash[0x2000]^=1
        with self.assertRaises(ValueError):execute(p,d,o,sha(desired),lock_idle=True)
        self.assertFalse(any(x[0]=='flash' for x in p.calls))
    def test_interrupted_counter_page_keeps_unknown_then_explicit_new_plan(self):
        desired,r,d,o=self.plan();p=Target(self.source);p.fail_write=True
        with self.assertRaises(OSError):execute(p,d,o,sha(desired),lock_idle=True)
        self.assertEqual(len([x for x in p.calls if x[0]=='flash']),1);self.assertTrue(p.halted)
        partial=bytes(p.flash);_,j=active(partial,0x1f800,0x314a4c54,0x434a4c54);self.assertEqual(struct.unpack_from('<I',j,64)[0],2)
        final,new=prepare(partial,partial,self.engine_result(partial),self.evidence,self.serial)
        self.assertEqual(final,desired);self.assertEqual(len(new['writes']),1);self.assertNotEqual(new['sourceFlashSha256'],r['sourceFlashSha256'])
if __name__=='__main__':unittest.main()
