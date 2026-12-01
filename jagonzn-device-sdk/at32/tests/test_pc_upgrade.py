"""PC辅助迁移/更新/恢复范围检查；内存Flash，无探针。"""
import copy
import unittest
import test_native_package as fixtures
from native_pc_upgrade import plan,read_metadata,sha
from test_outbox_migration_review import page,seal
import struct
class Cases(unittest.TestCase):
    def setUp(self):
        self.fixture=fixtures.Cases(); self.fixture.setUp(); self.addCleanup(self.fixture.tearDown)
        self.image,_,self.review=self.fixture.run_package()
        self.source=bytearray(self.image); self.source[0x1F000:]=bytes(page())+b'\xff'*1024+b'Q'*2048
    def prepare(self,mode='update',source=None,previous=None):
        source=bytes(self.source) if source is None else source
        return plan(self.image,self.review,source,source,mode=mode,probe_serial=-269900313,previous_plan=previous)
    def test_migration_requires_bound_original_backup(self):
        desired,report=self.prepare('migration',self.fixture.backup)
        self.assertEqual(len(desired),131072); self.assertFalse(report['reviewApproved'])
        self.assertFalse(report['executableWriteScriptProduced']); self.assertEqual(report['probeSerial'],4025066983)
        with self.assertRaises(ValueError): self.prepare('migration',b'\1'+self.fixture.backup[1:])
    def test_update_preserves_all_business_pages_and_never_schedules_their_write(self):
        desired,report=self.prepare()
        self.assertEqual(desired[0x1F000:],bytes(self.source[0x1F000:]))
        self.assertEqual(len(report['writes']),1)
        self.assertEqual(report['writes'][0]['address'],0x08002000)
        self.assertEqual(report['writes'][0]['address']+report['writes'][0]['bytes'],0x0801F000)
        self.assertEqual(read_metadata(desired)['generation'],2)
    def test_double_read_disagreement_refused(self):
        with self.assertRaises(ValueError):
            plan(self.image,self.review,bytes(self.source),bytes(self.source[:-1])+b'x',mode='update',probe_serial=4025066983)
    def test_damaged_app_cannot_use_normal_update(self):
        self.source[20+8192]^=1
        with self.assertRaises(ValueError): self.prepare()
    def test_explicit_same_candidate_recovery_restores_app_without_touching_business_pages(self):
        _,prior=self.prepare(); self.source[20+8192]^=1
        desired,result=self.prepare('recover',previous=prior)
        self.assertEqual(desired[8192:8192+len(self.fixture.a)],self.fixture.a)
        self.assertEqual(desired[0x1F000:],bytes(self.source[0x1F000:]))
        self.assertEqual(result['mode'],'recover')
    def test_recovery_cannot_switch_candidate_or_probe(self):
        _,prior=self.prepare()
        for field in ('candidatePackageSha256','probeSerial'):
            wrong=copy.deepcopy(prior); wrong[field]='other'
            with self.assertRaises(ValueError): self.prepare('recover',previous=wrong)
    def test_ambiguous_generations_refused(self):
        self.source[0x1EC00:0x1F000]=self.source[0x1E800:0x1EC00]
        with self.assertRaises(ValueError): self.prepare()
    def test_v4_v5_downgrade_refused_in_update_and_recovery(self):
        _,prior=self.prepare()
        for version in (4,5):
            p=page(4)
            struct.pack_into('<I',p,36,version)
            if version==5:struct.pack_into('<3H',p,988,0,9,0)
            self.source[0x1F000:0x1F400]=seal(p)
            for mode in ('update','recover'):
                with self.subTest(version=version,mode=mode), self.assertRaisesRegex(ValueError,'不支持当前来源格式'):
                    self.prepare(mode,previous=prior)
    def test_corrupt_source_pages_are_not_silently_preserved_for_startup(self):
        self.source[0x1F000:0x1F800]=b'Q'*2048
        with self.assertRaisesRegex(ValueError,'没有有效'):
            self.prepare()
if __name__=='__main__': unittest.main()
