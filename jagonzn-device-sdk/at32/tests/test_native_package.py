"""离线包跨候选绑定和损坏拒绝；纯合成Flash，不访问设备。"""
import copy
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
private=Path(__file__).resolve().parents[1]
sdk=next(a/'jagonzn-device-sdk/at32' for a in private.parents if (a/'jagonzn-device-sdk/at32/tools/native_package.py').is_file())
sys.path.insert(0,str(sdk/'tools'))
from native_package import assemble,sha
from runtime_config import config_blob,features_blob
class Cases(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory(); self.root=Path(self.temp.name)
        self.boot=self.root/'boot'; self.app=self.root/'app'; self.boot.mkdir(); self.app.mkdir()
        self.b=struct.pack('<2I',0x20001800,0x08000009)+b'BOOT'*20
        self.a=struct.pack('<2I',0x20002000,0x08002009)+b'APPLICATION'*100
        abi=b'#<SYMDEFS>#\n0x08000041 T synthetic_abi\n'
        self.br=dict(linkExit=0,layoutVersion=2,axfHexBinIdentical=True,binarySha256=sha(self.b),applicationBytes=len(self.b),bootAbiSha256=sha(abi))
        self.ar=dict(self.br,binarySha256=sha(self.a),applicationBytes=len(self.a),bootBinarySha256=sha(self.b),staticRamBytes=28000)
        (self.boot/'boot.bin').write_bytes(self.b); (self.boot/'shared.symdefs').write_bytes(abi)
        (self.app/'test-mqtt.bin').write_bytes(self.a); self.backup=b'\xff'*0x20000; self.save()
    def tearDown(self): self.temp.cleanup()
    def test_outbox_capability_is_bound_to_app_and_receipt(self):
        self.ar.update(outboxReadFormats=[3,4,5],outboxSchemaSourceSha256='ab'*32)
        self.save()
        image,_,report=self.run_package()
        cap=report['outboxCompatibility']
        self.assertEqual(cap['readFormats'],[3,4,5])
        self.assertEqual(cap['applicationSha256'],sha(self.a))
        self.assertEqual(cap['buildReceiptSha256'],sha((self.app/'build-receipt.json').read_bytes()))
        self.assertEqual(cap['sourceSha256'],'ab'*32)
    def test_incomplete_or_invalid_outbox_capability_refused(self):
        for formats,source in (([3,True,5],'ab'*32),([3,6],'ab'*32),([3,4,5],None)):
            self.ar.update(outboxReadFormats=formats,outboxSchemaSourceSha256=source)
            self.save()
            with self.assertRaisesRegex(ValueError,'来源格式能力'):
                self.run_package()
    def save(self):
        (self.boot/'build-receipt.json').write_text(json.dumps(self.br)); (self.app/'build-receipt.json').write_text(json.dumps(self.ar))
    def run_package(self,other=None): return assemble(self.boot,self.app,self.backup,self.backup if other is None else other)
    def test_complete_layout_restoration_and_no_implicit_qualification(self):
        image,cache,review=self.run_package(); self.assertEqual(len(image),0x20000)
        self.assertEqual(image[0x1F000:],b'\xff'*4096)
        self.assertEqual(struct.unpack_from('<I',image,0x1E800+16)[0],2)
        self.assertFalse(review['flashAuthorized']); self.assertFalse(review['fullFeatureImplemented'])
        self.assertEqual(review['originalBackupSha256'],sha(self.backup))
    def test_mixed_abi_refused(self):
        self.ar['bootAbiSha256']='0'*64; self.save()
        with self.assertRaises(ValueError): self.run_package()
    def test_experimental_layout4_cannot_use_existing_packager(self):
        self.br.update(layoutVersion=4,notFlashable=True)
        self.ar.update(layoutVersion=4,notFlashable=True)
        self.save()
        with self.assertRaises(ValueError): self.run_package()
        # 即使有人错误清除标记，旧布局组包也必须拒绝新编号。
        self.br['notFlashable']=False; self.ar['notFlashable']=False; self.save()
        with self.assertRaises(ValueError): self.run_package()
    def test_door_polarity_is_carried_without_default_for_historical_receipt(self):
        self.assertIsNone(self.run_package()[2]['doorClosedLevel'])
        self.ar['doorClosedLevel']=1; self.save()
        self.assertEqual(self.run_package()[2]['doorClosedLevel'],1)
    def test_bad_door_polarity_receipt_refused_before_review_image(self):
        for value in (None,False,True,-1,2,'1'):
            with self.subTest(value=value):
                self.ar['doorClosedLevel']=value; self.save()
                with self.assertRaisesRegex(ValueError,'门磁关门电平'):
                    self.run_package()
    def test_changed_binary_refused(self):
        (self.boot/'boot.bin').write_bytes(self.b+b'x')
        with self.assertRaises(ValueError): self.run_package()
    def test_disagreeing_backup_refused(self):
        with self.assertRaises(ValueError): self.run_package(b'\0'+self.backup[1:])
    def test_bad_vector_refused_even_with_updated_receipt(self):
        self.a=struct.pack('<2I',0x20008000,0x08000009)+self.a[8:]
        (self.app/'test-mqtt.bin').write_bytes(self.a); self.ar['binarySha256']=sha(self.a); self.save()
        with self.assertRaises(ValueError): self.run_package()
    def test_config_precise_time_and_ready_last(self):
        data=config_blob(project_key='p',device_key='d',client_id='c',token='01'*32,hostname='synthetic.local',
                         broker_ip='192.168.1.2',port=28883,ca_dn=b'dn',ca_point=b'\x04'+b'\1'*64,utc_ms=1791770000999,entropy=b'\1'*32)
        self.assertEqual(len(data),700); self.assertEqual(struct.unpack_from('<3I',data)[0:2],(0,2))
        self.assertEqual(struct.unpack_from('<H',data,698)[0],999)
    def test_explicit_profile_and_no_default_writes(self):
        args=dict(model_version='1.2.0',utc_offset_minutes=480,verified_operations=3,delay_min=1,delay_max=60,
                  buzzer_values=3,voices=[11,255],clock_uncertainty_ms=500)
        data=features_blob(**args); self.assertEqual(len(data),104); self.assertEqual(data[0:4],b'\0'*4)
        owned=features_blob(**dict(args,owned_pages=8))
        self.assertIn(b'8PLT',owned)
        self.assertEqual(data[69],8); self.assertEqual(data[99],128)
        legacy=features_blob(**dict(args,verified_operations=(1<<13)|1))
        self.assertEqual(struct.unpack_from('<I',legacy,52)[0],8193)
        tamper=features_blob(**dict(args,verified_operations=1<<14))
        self.assertEqual(struct.unpack_from('<I',tamper,52)[0],1<<14)
        for key,value in [('verified_operations',1<<13),('verified_operations',1<<15),('clock_uncertainty_ms',1001),('model_version','65536.0.0'),('voices',[256])]:
            bad=copy.deepcopy(args); bad[key]=value
            with self.assertRaises(ValueError): features_blob(**bad)
if __name__=='__main__': unittest.main()
