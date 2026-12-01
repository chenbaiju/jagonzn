"""PC专用布局取消片内压缩缓存；迁移及后继更新不能覆盖独立来源存储。"""
import copy
import json
import struct
from pathlib import Path
import tempfile
import unittest
from test_outbox_migration_review import page,seal
from outbox_migration_review import parse_page
import test_native_package as package_tests
from native_package import assemble,sha
from native_pc_upgrade import plan,read_metadata,validate_package
from native_pc_execute import validate_plan

class Cases(unittest.TestCase):
    def setUp(self):
        self.fixture=package_tests.Cases();self.fixture.setUp();self.addCleanup(self.fixture.tearDown)
        f=self.fixture
        f.br['layoutVersion']=f.ar['layoutVersion']=3
        f.a=f.a+b'X'*66000
        (f.app/'test-mqtt.bin').write_bytes(f.a)
        f.ar.update(applicationBytes=len(f.a),binarySha256=sha(f.a),outboxReadFormats=[3,4,5],outboxSchemaSourceSha256='ab'*32)
        f.save()
        self.image,cache,self.review=f.run_package()
        self.assertEqual(cache,b'')
    def test_pc_boot_metadata_and_bound_layout(self):
        row=validate_package(self.image,self.review)
        self.assertEqual((row['layoutVersion'],row['compressedBytes']),(3,0))
        self.assertTrue(self.review['pcOnlyRecovery'])
        self.assertEqual(self.image[0x16000:0x17000],b'\xff'*4096)
        wrong=copy.deepcopy(self.review);wrong['layoutVersion']=2
        with self.assertRaisesRegex(ValueError,'布局'):validate_package(self.image,wrong)
    def test_update_preserves_archive_and_overflow_and_executor_agrees(self):
        source=bytearray(self.image)
        source[0x16000:0x17000]=b'PRESERVE'*512
        desired,result=plan(self.image,self.review,bytes(source),bytes(source),mode='update',probe_serial=4025066983)
        self.assertEqual(desired[0x16000:0x1e800],source[0x16000:0x1e800])
        self.assertEqual([x['name'] for x in result['writes']],['application-pc3','metadata-pc3'])
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp);(p/'pc-upgrade-plan.json').write_text(json.dumps(result))
            (p/'source-restore-128k.bin').write_bytes(source);(p/'desired-readback-128k.bin').write_bytes(desired)
            validate_plan(p,sha(desired))
            bad=bytearray(desired);bad[0x16000]^=1
            result['desiredFlashSha256']=sha(bad)
            (p/'desired-readback-128k.bin').write_bytes(bad);(p/'pc-upgrade-plan.json').write_text(json.dumps(result))
            with self.assertRaisesRegex(ValueError,'可靠性'):validate_plan(p,sha(bad))
    def test_v2_to_pc3_retains_tail_sources_and_erases_old_cache_in_reserve(self):
        f=package_tests.Cases();f.setUp();self.addCleanup(f.tearDown)
        old,_,_=f.run_package()
        desired,result=plan(self.image,self.review,old,old,mode='update',probe_serial=4025066983)
        self.assertEqual(desired[0x16000:0x17000],b'\xff'*4096)
        self.assertEqual(desired[0x1f000:],old[0x1f000:])
        self.assertEqual(read_metadata(desired)['layoutVersion'],3)
        self.assertEqual(result['writes'][-1]['name'],'application-cache-metadata')

    def test_first_migration_seeds_both_reserve_copies_with_owner_and_empty_original_format(self):
        f=package_tests.Cases();f.setUp();self.addCleanup(f.tearDown)
        old,_,_=f.run_package()
        for fmt in (3,4,5):
            source=bytearray(old); original=page(fmt=4 if fmt==5 else fmt)
            if fmt==5:
                struct.pack_into('<I',original,36,5)
                struct.pack_into('<3H',original,988,1,2,0)
                original=seal(original)
            source[0x1f000:0x1f400]=original
            desired,result=plan(self.image,self.review,bytes(source),bytes(source),mode='update',probe_serial=4025066983)
            self.assertEqual(desired[0x1f000:],source[0x1f000:])
            for bank in (0x16000,0x16800):
                for index in range(2):
                    raw=desired[bank+index*1024:bank+(index+1)*1024]
                    parsed=parse_page(raw)
                    self.assertEqual((parsed['format'],parsed['count'],parsed['generation']),(fmt,0,index+1))
                    self.assertEqual(raw[40:80],original[40:80])
                    self.assertEqual(raw[944:1016],original[944:1016])
                    self.assertEqual(raw[80:944],b'\xff'*864)

    def test_interrupted_pc3_metadata_recovery_never_erases_reserve_banks(self):
        source=bytearray(self.image);source[0x16000:0x17000]=b'PRESERVE'*512
        _,previous=plan(self.image,self.review,bytes(source),bytes(source),mode='update',probe_serial=4025066983)
        source[0x1e800:0x1f000]=b'\xff'*2048
        desired,result=plan(self.image,self.review,bytes(source),bytes(source),mode='recover',
                            probe_serial=4025066983,previous_plan=previous)
        self.assertTrue(result['preservedReliabilityStorage'])
        self.assertEqual(desired[0x16000:0x1e800],source[0x16000:0x1e800])
        self.assertEqual([row['name'] for row in result['writes']],['application-pc3','metadata-pc3'])
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp);(p/'pc-upgrade-plan.json').write_text(json.dumps(result))
            (p/'source-restore-128k.bin').write_bytes(source);(p/'desired-readback-128k.bin').write_bytes(desired)
            validate_plan(p,sha(desired))

if __name__=='__main__':unittest.main()
