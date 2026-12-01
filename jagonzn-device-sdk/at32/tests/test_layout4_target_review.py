"""布局4历史快照目标不具备安装资格，并保护记录和种子域。"""
import copy
import hashlib
import json
import struct
import tempfile
import unittest
from pathlib import Path
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec
from layout4_target_review import candidate, compose
from slib_install_plan import installation_segments, profile
from test_layout4_migration_review import snapshot


class Cases(unittest.TestCase):
    def setUp(self):
        point=ec.generate_private_key(ec.SECP256R1()).public_key().public_bytes(
            serialization.Encoding.X962,serialization.PublicFormat.UncompressedPoint)
        spec=dict(hostname='mqtt.test',project='project',device='device',client_id='device',model='1.1.0',
                  ip='192.168.1.99',port=18883,time_port=18884,ca_dn='30',ca_point=point.hex())
        old=profile(b'i'*32,'slot:test','a'*64,b'k'*32,b's'*32,b'n'*16)
        new=profile(b'i'*32,'slot:test','a'*64,b'q'*32,b't'*32,b'o'*16)
        before=installation_segments(old,spec,point,b'1'*12)
        self.segments=installation_segments(new,spec,point,b'2'*12)
        source=bytearray(snapshot())
        for name,start in (('configuration',0x17000),('early_sources',0x17800),('seed_state_candidate',0x18000),
                           ('monotonic_candidate',0x18800),('slib_instruction',0x1cc00),('slib_data',0x1d000)):
            source[start:start+len(before[name])]=before[name]
        self.source=bytes(source);self.identity=bytes(range(32))
        self.spec=spec;self.point=point;self.new_profile=new
        self.boot=struct.pack('<2I',0x20004000,0x08000009)+b'B'*40
        self.app=struct.pack('<2I',0x20004000,0x08002009)+b'A'*83000

    def test_original_pages_are_preserved_and_target_never_qualified(self):
        target,report=compose(self.source,self.source,self.boot,self.app,self.segments,self.identity)
        self.assertEqual(target[0x19800:0x1a800],self.source[0x16000:0x17000])
        self.assertEqual(target[0x17800:0x18000],self.source[0x17800:0x18000])
        self.assertEqual(target[0x1f000:],self.source[0x1f000:])
        self.assertEqual(struct.unpack_from('<I',target,0x1e804)[0],4)
        for k in ('executable','flashExecuted','sourceCurrentPhysicalStateVerified','recoveryQualified'):
            self.assertFalse(report[k])

    def test_wrong_identity_reused_material_and_changed_early_domain_fail(self):
        with self.assertRaises(ValueError): compose(self.source,self.source,self.boot,self.app,self.segments,b'x'*32)
        old=self.source[0x1d000:0x1d400]; bad=copy.deepcopy(self.segments);bad['slib_data']=old
        with self.assertRaises(ValueError): compose(self.source,self.source,self.boot,self.app,bad,self.identity)
        bad=copy.deepcopy(self.segments);early=bytearray(bad['early_sources']);early[16]^=1;bad['early_sources']=bytes(early)
        with self.assertRaises(ValueError): compose(self.source,self.source,self.boot,self.app,bad,self.identity)

    def test_reviewed_endpoint_change_allows_only_broker_ip(self):
        spec=dict(self.spec,ip='192.168.1.128')
        segments=installation_segments(self.new_profile,spec,self.point,b'3'*12)
        target,report=compose(self.source,self.source,self.boot,self.app,segments,self.identity,
                              allow_endpoint_change=True)
        self.assertEqual(report['configChange'],['ip'])
        self.assertEqual(target[0x17000:0x17800],segments['configuration'])
        with self.assertRaises(ValueError):
            compose(self.source,self.source,self.boot,self.app,segments,self.identity)
        bad=installation_segments(self.new_profile,dict(spec,project='other'),self.point,b'4'*12)
        with self.assertRaises(ValueError):
            compose(self.source,self.source,self.boot,self.app,bad,self.identity,
                    allow_endpoint_change=True)

    def test_clear_command_journal_preserves_source_queue_and_identity(self):
        target,report=compose(self.source,self.source,self.boot,self.app,self.segments,self.identity,
                              clear_command_journal=True)
        self.assertTrue(report['commandJournalCleared'])
        self.assertEqual(target[0x1f800:0x20000],b'\xff'*0x800)
        self.assertEqual(target[0x1f000:0x1f800],self.source[0x1f000:0x1f800])
        self.assertEqual(target[0x1d000:0x1d120],self.segments['slib_data'][:0x120])
        # 不清日志时仍必须逐字节保留。
        target2,_=compose(self.source,self.source,self.boot,self.app,self.segments,self.identity)
        self.assertEqual(target2[0x1f000:],self.source[0x1f000:])

    def test_wrong_vector_or_oversize_rejected(self):
        for app in (self.app+b'A'*5000,struct.pack('<2I',0x20004000,0x08017001)+self.app[8:]):
            with self.assertRaises(ValueError): compose(self.source,self.source,self.boot,app,self.segments,self.identity)

    def test_corrupt_or_wrongly_bound_new_config_and_seed_rejected(self):
        for name,offset in (('configuration',100),('seed_state_candidate',100),('monotonic_candidate',0)):
            bad=copy.deepcopy(self.segments);value=bytearray(bad[name]);value[offset]^=1;bad[name]=bytes(value)
            with self.subTest(name=name), self.assertRaises(ValueError):
                compose(self.source,self.source,self.boot,self.app,bad,self.identity)

    def test_experimental_candidate_requires_exact_boot_abi_and_nonflashable_receipts(self):
        sha=lambda b:hashlib.sha256(b).hexdigest()
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp); boot=root/'boot'; app=root/'app';boot.mkdir();app.mkdir();abi=b'abi'
            (boot/'boot.bin').write_bytes(self.boot);(boot/'shared.symdefs').write_bytes(abi)
            (app/'test-mqtt.bin').write_bytes(self.app)
            source=root/'source.c';source.write_bytes(b'source')
            base=dict(layoutVersion=4,notFlashable=True,linkExit=0,axfHexBinIdentical=True)
            br={**base,'applicationBytes':len(self.boot),'binarySha256':sha(self.boot),'bootAbiSha256':sha(abi),
                'sourceSha256':{str(source):sha(b'source')}}
            ar={**base,'applicationBytes':len(self.app),'binarySha256':sha(self.app),'bootAbiSha256':sha(abi),
                'bootBinarySha256':sha(self.boot),'autonomousStartupEnabled':True,'realBoardProviderSupplied':True,
                'sourceInputs':[{'path':str(source),'sha256':sha(b'source')}]}
            def save():
                (boot/'build-receipt.json').write_text(json.dumps(br));(app/'build-receipt.json').write_text(json.dumps(ar))
            save();self.assertEqual(candidate(boot,app),(self.boot,self.app))
            for field,value in (('notFlashable',False),('bootAbiSha256','0'*64),('realBoardProviderSupplied',False)):
                old=ar[field];ar[field]=value;save()
                with self.assertRaises(ValueError):candidate(boot,app)
                ar[field]=old
            save();source.write_bytes(b'changed')
            with self.assertRaises(ValueError):candidate(boot,app)


if __name__=='__main__': unittest.main()
