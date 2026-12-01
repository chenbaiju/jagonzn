"""实际C迁移引擎、单页计划与同候选恢复边界；无探针。"""
import copy
import json
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path
import test_native_package as fixtures
from test_outbox_migration_review import page,seal
from native_pc_upgrade import sha,plan as upgrade_plan
from native_outbox_migration import plan,recover,SDK
from outbox_migration_review import active_outbox,declared_formats
from test_host import linux_path


class Cases(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory()
        cls.engine=Path(cls.temp.name)/'engine'
        units=('mqtt','format','lock_uplink','lock_uart','lock_control','lock_outbox')
        result=subprocess.run(['wsl','--exec','gcc','-std=c99','-Wall','-Wextra','-Werror','-O1',
            '-DTL_FIXED_FORMAT','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie',
            '-I'+linux_path(SDK/'src'),*[linux_path(SDK/'src'/('jagonzn_'+u+'.c')) for u in units],
            linux_path(SDK/'tools/outbox_migrate_host.c'),'-o',linux_path(cls.engine)],capture_output=True)
        if result.returncode:raise AssertionError((result.stdout+result.stderr).decode('utf-8',errors='replace'))

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def setUp(self):
        self.fixture=fixtures.Cases();self.fixture.setUp();self.addCleanup(self.fixture.tearDown)
        self.fixture.ar.update(outboxReadFormats=[3,4,5],
            outboxSchemaSourceSha256=sha((SDK/'src/jagonzn_lock_outbox.c').read_bytes()))
        self.fixture.save()
        self.package,_,self.review=self.fixture.run_package()
        self.source=self.package[:0x1F000]+bytes(page())+b'\xff'*3072
        self.identity=dict(projectId='01a13db3-48f3-7706-84a1-113f4cba3d7b',
            deviceId='01a13db4-2698-7de0-b1cf-bdf692098c9d',sourceIdentityDigest=bytes(range(32)).hex(),
            sourceModelVersion='1.0.0',targetModelVersion='1.3.0')
        self.serial=4025066983
        self.index=0
        self.engine_sha=sha(self.engine.read_bytes())

    def engine_result(self,source=None):
        source=self.source if source is None else source
        _,active=active_outbox(source)
        self.index+=1
        src=self.fixture.root/f'source-{self.index}.bin';dest=self.fixture.root/f'result-{self.index}.bin'
        src.write_bytes(source)
        result=subprocess.run(['wsl','--exec',linux_path(self.engine),linux_path(src),linux_path(dest),
            self.identity['targetModelVersion'],str(active['generation'])],capture_output=True)
        self.assertEqual(result.returncode,0,(result.stdout+result.stderr).decode('utf-8',errors='replace'))
        return dest.read_bytes()

    def prepare(self,source=None):
        source=self.source if source is None else source
        return plan(source,source,self.engine_result(source),self.package,self.review,self.identity,self.serial,self.engine_sha)

    def test_actual_c_engine_one_inactive_page_and_all_original_entries(self):
        desired,report=self.prepare()
        self.assertEqual(report['writes'],[dict(address=0x0801F400,bytes=1024,sha256=sha(desired[0x1F400:0x1F800]))])
        self.assertEqual(desired[:0x1F400],self.source[:0x1F400])
        self.assertEqual(desired[0x1F800:],self.source[0x1F800:])
        _,after=active_outbox(desired)
        self.assertEqual(after['sources'],active_outbox(self.source)[1]['sources'])
        self.assertFalse(after['sources'][0]['trustedUtc'])
        for key in ('reviewApproved','flashExecuted','flashAuthorized','sourceConfirmationAuthorized','executableWriteScriptProduced'):
            self.assertFalse(report[key])

    def test_v4_signature_preserved_and_generation_wrap(self):
        p=page(4,generation=0xFFFFFFFF)
        source=self.package[:0x1F000]+bytes(p)+b'\xff'*3072
        desired,report=self.prepare(source)
        _,after=active_outbox(desired)
        self.assertEqual(after['tamperSignature'],p[976:988].hex())
        self.assertEqual(report['desiredGeneration'],1)

    def test_missing_or_mismatched_capability_and_identity_refused(self):
        desired=self.engine_result()
        for key,value in [('sourceIdentityDigest','11'*32),('sourceModelVersion','1.2.0'),
                          ('deviceId','other'),('targetModelVersion','1.0.0')]:
            identity=dict(self.identity);identity[key]=value
            with self.subTest(key=key),self.assertRaises(ValueError):
                plan(self.source,self.source,desired,self.package,self.review,identity,self.serial,self.engine_sha)
        for key,value in [('applicationSha256','00'*32),('buildReceiptSha256','00'*32),
                          ('sourceSha256','00'*32),('readFormats',[3,4]),('readFormats',[5]),('readFormats',[True,5])]:
            review=copy.deepcopy(self.review);review['outboxCompatibility'][key]=value
            with self.subTest(capability=key),self.assertRaises(ValueError):
                plan(self.source,self.source,desired,self.package,review,self.identity,self.serial,self.engine_sha)
        old=copy.deepcopy(self.review);old.pop('outboxCompatibility')
        self.assertEqual(declared_formats(old,sha(self.fixture.a)),[3])
        with self.assertRaises(ValueError):
            plan(self.source,self.source,desired,self.package,old,self.identity,self.serial,self.engine_sha)

    def test_engine_cannot_change_another_page_or_source_body(self):
        desired=self.engine_result()
        for offset in (0,0x2000,0x1F050,0x1F450,0x1F800):
            bad=bytearray(desired);bad[offset]^=1
            with self.subTest(offset=offset),self.assertRaises(ValueError):
                plan(self.source,self.source,bytes(bad),self.package,self.review,self.identity,self.serial,self.engine_sha)
        with self.assertRaises(ValueError):
            plan(self.source,desired,desired,self.package,self.review,self.identity,self.serial,self.engine_sha)

    def test_same_candidate_recovery_every_byte_cut(self):
        desired,report=self.prepare()
        offset=0x1F400
        for cut in range(1025):
            current=bytearray(self.source)
            current[offset:offset+1024]=desired[offset:offset+cut]+b'\xff'*(1024-cut)
            result=recover(self.source,bytes(current),bytes(current),desired,report,self.package,self.review,self.identity,self.serial)
            self.assertFalse(result['flashExecuted'])
            self.assertEqual(result['desiredFlashSha256'],sha(desired))
            self.assertEqual(result['alreadyComplete'],cut==1024)
            self.assertEqual(result['writes'],[] if cut==1024 else report['writes'])

    def test_recovery_refuses_new_sources_candidate_probe_or_plan_changes(self):
        desired,report=self.prepare()
        current=bytearray(desired);current[0x1F050]^=1
        with self.assertRaisesRegex(ValueError,'后续业务'):
            recover(self.source,bytes(current),bytes(current),desired,report,self.package,self.review,self.identity,self.serial)
        with self.assertRaises(ValueError):
            recover(self.source,desired,desired,desired,report,self.package,self.review,self.identity,self.serial+1)
        wrong=copy.deepcopy(report);wrong['writes'][0]['address']+=1024
        with self.assertRaises(ValueError):
            recover(self.source,desired,desired,desired,wrong,self.package,self.review,self.identity,self.serial)
        current=bytearray(self.source);current[0x1F410]=0x23
        with self.assertRaises(ValueError):
            recover(self.source,bytes(current),bytes(current),desired,report,self.package,self.review,self.identity,self.serial)

    def test_v5_update_and_same_candidate_recovery_preserve_newest_sources(self):
        desired,_=self.prepare()
        updated,report=upgrade_plan(self.package,self.review,desired,desired,mode='update',probe_serial=self.serial)
        self.assertEqual(updated[0x1F000:],desired[0x1F000:])
        self.assertEqual(report['preservedOutboxFormat'],5)
        broken=bytearray(desired);broken[0x2008]^=1
        restored,recovery=upgrade_plan(self.package,self.review,bytes(broken),bytes(broken),mode='recover',
            probe_serial=self.serial,previous_plan=report)
        self.assertEqual(restored[0x1F000:],desired[0x1F000:])
        self.assertEqual(recovery['preservedOutboxFormat'],5)


if __name__=='__main__':
    unittest.main()
