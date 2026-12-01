"""来源迁移执行器：实际C计划、内存探针、批准摘要与单页/整片停止边界。"""
import json
import shutil
import unittest
from pathlib import Path

import test_outbox_migration_plan as fixtures
from native_outbox_migration import document_sha
from native_outbox_execute import execute, validate, OutboxMigrationCommander
from native_probe import Commander


class Probe:
    def __init__(self, data, serial):
        self.data=bytearray(data); self.serial=serial; self.flash_loader=True
        self.writes=[]; self.calls=[]; self.corrupt_after=False; self.before_reads=0; self.disagree=False; self.neighbor=False; self.run_states=[]
    def read32(self, address): self.calls.append('debug-read'); return 0
    def write32(self, address, value): self.calls.append('debug-write')
    def halt(self): self.calls.append('halt')
    def running(self): return self.run_states.pop(0) if self.run_states else False
    def read(self, address, size):
        result=bytes(self.data[address-0x08000000:address-0x08000000+size])
        if size==131072:
            self.before_reads+=1
            if self.disagree and self.before_reads==2: return b'X'+result[1:]
        return result
    def _load(self, address, data):
        self.writes.append((address,len(data)));offset=address-0x08000000
        self.data[offset:offset+len(data)]=data
        if self.corrupt_after: self.data[offset]^=1
        if self.neighbor: self.data[0x1F800]^=1
    write_outbox_page=OutboxMigrationCommander.write_outbox_page


class Cases(unittest.TestCase):
    @classmethod
    def setUpClass(cls): fixtures.Cases.setUpClass()
    @classmethod
    def tearDownClass(cls): fixtures.Cases.tearDownClass()
    def setUp(self):
        self.fixture=fixtures.Cases(); self.fixture.setUp(); self.addCleanup(self.fixture.doCleanups)
        self.desired,self.report=self.fixture.prepare()
        self.directory=self.fixture.fixture.root/'execution-plan';self.directory.mkdir()
        self.output=self.fixture.fixture.root/'execution-output';self.output.mkdir()
        (self.directory/'migration-plan.json').write_text(json.dumps(self.report),encoding='utf-8')
        (self.directory/'source-restore-128k.bin').write_bytes(self.fixture.source)
        (self.directory/'desired-readback-128k.bin').write_bytes(self.desired)
        shutil.copyfile(self.fixture.engine,self.directory/'outbox_migrate_host')
        self.package=self.fixture.fixture.root/'execution-package';self.package.mkdir()
        (self.package/'native-review-128k.bin').write_bytes(self.fixture.package)
        (self.package/'package-review.json').write_text(json.dumps(self.fixture.review),encoding='utf-8')
        self.probe=Probe(self.fixture.source,self.fixture.serial)
        self.args=(self.directory,self.package,self.output,self.report['desiredFlashSha256'],document_sha(self.report))
    def run_execute(self,**kwargs): return execute(self.probe,*self.args,**kwargs)
    def test_one_inactive_page_complete_readback_and_no_reset(self):
        result=self.run_execute(lock_idle=True)
        self.assertTrue(result['passed']);self.assertFalse(result['resetExecuted'])
        self.assertTrue(result['watchdogFreezeRetained']);self.assertEqual(bytes(self.probe.data),self.desired)
        row=self.report['writes'][0];self.assertEqual(self.probe.writes,[(row['address'],1024)])
        self.assertEqual(self.probe.calls,['debug-read','debug-write','halt'])
    def test_idle_missing_or_wrong_serial_has_no_target_operations(self):
        with self.assertRaises(ValueError):self.run_execute()
        self.probe.serial+=1
        with self.assertRaises(ValueError):self.run_execute(lock_idle=True)
        self.assertEqual(self.probe.calls,[]);self.assertEqual(self.probe.writes,[])
    def test_both_approval_hashes_required_before_halt(self):
        for index in (3,4):
            args=list(self.args);args[index]='0'*64
            with self.assertRaises(ValueError):execute(self.probe,*args,lock_idle=True)
        self.assertEqual(self.probe.calls,[])
    def test_new_double_backup_disagreement_or_stale_source_stops_without_flash(self):
        self.probe.disagree=True
        with self.assertRaises(ValueError):self.run_execute(lock_idle=True)
        self.assertEqual(self.probe.writes,[])
        self.probe.disagree=False;self.probe.data[0]^=1
        with self.assertRaises(ValueError):self.run_execute(lock_idle=True)
        self.assertEqual(self.probe.writes,[])
    def test_corrupt_readback_stops_after_one_attempt_and_records_failure(self):
        self.probe.corrupt_after=True
        with self.assertRaises(ValueError):self.run_execute(lock_idle=True)
        self.assertEqual(len(self.probe.writes),1)
        row=json.loads((self.output/'execution-receipt.json').read_text(encoding='utf-8'))
        self.assertFalse(row['passed']);self.assertFalse(row['automaticRetry']);self.assertFalse(row['resetExecuted'])
    def test_modified_engine_or_desired_neighbor_rejected_before_target_operations(self):
        path=self.directory/'outbox_migrate_host';original=path.read_bytes();path.write_bytes(original+b'X')
        with self.assertRaises(ValueError):self.run_execute(lock_idle=True)
        path.write_bytes(original)
        path=self.directory/'desired-readback-128k.bin';data=bytearray(path.read_bytes());data[0x1F800]^=1;path.write_bytes(data)
        with self.assertRaises(ValueError):self.run_execute(lock_idle=True)
        self.assertEqual(self.probe.calls,[])
    def test_narrow_page_loader_rejects_other_regions_and_bad_crc(self):
        from native_pc_upgrade import sha
        row=self.report['writes'][0];offset=row['address']-0x08000000;page=self.desired[offset:offset+1024]
        for address in (0x08002000,0x0801F800,0x0801FC00):
            with self.assertRaises(ValueError):self.probe.write_outbox_page(address,page,sha(page))
        damaged=bytearray(page);damaged[80]^=1
        with self.assertRaises(ValueError):self.probe.write_outbox_page(row['address'],damaged,sha(damaged))
        self.probe.flash_loader=False
        with self.assertRaises(ValueError):self.probe.write_outbox_page(row['address'],page,sha(page))
        self.assertEqual(self.probe.writes,[])
    def test_generic_firmware_loader_still_denies_business_pages(self):
        with self.assertRaises(ValueError):Commander.write_flash(self.probe,0x0801F000,b'\xff'*1024)
        self.assertEqual(self.probe.writes,[])
    def test_neighbor_corruption_rejected_by_complete_flash_readback(self):
        self.probe.neighbor=True
        with self.assertRaises(ValueError):self.run_execute(lock_idle=True)
        row=json.loads((self.output/'execution-receipt.json').read_text(encoding='utf-8'))
        self.assertFalse(row['passed']);self.assertTrue(row['cpuHalted']);self.assertEqual(len(self.probe.writes),1)
    def test_unexpected_running_loader_is_halted_and_never_reported_as_success(self):
        self.probe.run_states=[True,False]
        with self.assertRaises(ValueError):self.run_execute(lock_idle=True)
        row=json.loads((self.output/'execution-receipt.json').read_text(encoding='utf-8'))
        self.assertFalse(row['passed']);self.assertTrue(row['cpuHalted']);self.assertEqual(self.probe.calls.count('halt'),2)


if __name__=='__main__': unittest.main()
