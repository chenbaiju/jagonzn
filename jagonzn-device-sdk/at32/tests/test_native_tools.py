"""原生PC工具的内存目标/正常API反例；不连接探针，不执行实物操作。"""
import copy
import json
import struct
import subprocess
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import urllib.parse
import test_native_package as fixtures
from native_pc_upgrade import plan,sha
from native_pc_execute import execute,validate_plan
from native_runtime import profile,provision,confirm_source,reset_waiting,CONFIG_READY,FEATURE_READY
from native_probe import Commander,memory_range,word,quoted,CPUID,DEBUG_CONTROL
from outbox_proof import prove_source
from native_pc_read import read_info

class Target:
    def __init__(self,flash):
        self.flash=bytearray(flash); self.ram=bytearray(32768); self.debug=0; self.serial=4025066983
        self.calls=[]; self.halted=False; self.fail_write=False; self.elapsed=0; self.last_delay=.005; self.corrupt_after=False
    def read(self,address,size):
        self.elapsed+=self.last_delay
        if 0x08000000<=address and address+size<=0x08020000:
            return bytes(self.flash[address-0x08000000:address-0x08000000+size])
        if address==DEBUG_CONTROL: return struct.pack('<I',self.debug)
        return bytes(self.ram[address-0x20000000:address-0x20000000+size])
    def read32(self,address): return struct.unpack('<I',self.read(address,4))[0]
    def write32(self,address,value):
        self.elapsed+=self.last_delay; self.calls.append(('word',address,value))
        if address==DEBUG_CONTROL: self.debug=value
        else: struct.pack_into('<I',self.ram,address-0x20000000,value)
    def write_ram(self,address,data):
        self.elapsed+=2 if len(data)>=104 else self.last_delay
        self.ram[address-0x20000000:address-0x20000000+len(data)]=data
        self.calls.append(('ram',address,len(data)))
    def write_flash(self,address,data):
        self.calls.append(('flash',address,len(data)))
        self.flash[address-0x08000000:address-0x08000000+len(data)]=data
        if self.fail_write: raise OSError('synthetic interrupted transfer')
    def halt(self): self.halted=True; self.calls.append(('halt',))
    def running(self): return not self.halted

class Cases(unittest.TestCase):
    def setUp(self):
        self.fixture=fixtures.Cases(); self.fixture.setUp(); self.addCleanup(self.fixture.tearDown)
        f=self.fixture
        f.ar['debugSymbols']={key:dict(address=address,bytes=size) for key,address,size in
            [('tl_board_phase',0x20000000,4),('tl_ram_config',0x20000100,700),
             ('tl_ram_features',0x20000400,104),('tl_ram_confirmation',0x20000500,36)]}
        f.save(); self.image,_,self.review=f.run_package()
        self.candidate=profile(f.app,f.boot,sha(f.a)); self.target=Target(self.image)
        struct.pack_into('<I',self.target.ram,0,1)
        self.identity=dict(deviceId='device-id',credentialId='credential-id',projectKey='p',deviceKey='d',clientId='c')
        self.credential=dict(deviceId='device-id',id='credential-id',plainSecret='01'*32)
        self.anchor=dict(hostname='synthetic.local',dn=b'dn'.hex(),point=(b'\x04'+b'\1'*64).hex())
        self.qualifications=dict(model_version='1.2.0',utc_offset_minutes=480,verified_operations=8191,
                                delay_min=1,delay_max=60,buzzer_values=3,voices=[11],clock_uncertainty_ms=1000)
    def install_plan(self):
        f=self.fixture; desired,report=plan(self.image,self.review,f.backup,f.backup,mode='migration',probe_serial=self.target.serial)
        directory=f.root/'plan'; directory.mkdir(); output=f.root/'result'; output.mkdir()
        (directory/'pc-upgrade-plan.json').write_text(json.dumps(report))
        (directory/'desired-readback-128k.bin').write_bytes(desired); (directory/'source-restore-128k.bin').write_bytes(f.backup)
        return directory,output,desired,report
    def test_reset_requires_cookie_clear_despite_stale_phase_and_same_counter(self):
        class Probe:
            reads=0; resets=0
            def read(self,address,size):
                self.reads+=1
                if self.reads>=4:self.cookie=0
                return struct.pack('<II',0x4D303152,7)
            def write32(self,address,value):self.cookie=value
            def reset_run(self):self.resets+=1
            def read32(self,address):return self.cookie if address==0x20007FF0 else 1
            def running(self):return True
        probe=Probe()
        result=reset_waiting(probe,self.candidate,0x20007FC0,sleep=lambda _:None)
        self.assertEqual(result['bootCount'],7);self.assertTrue(result['startupCookieCleared']);self.assertEqual(probe.reads,4);self.assertEqual(probe.resets,1)
    def test_reset_without_fresh_marker_stops_without_second_reset(self):
        class Probe:
            resets=0
            def read(self,address,size):return struct.pack('<II',0x4D303152,7)
            def write32(self,address,value):self.cookie=value
            def reset_run(self):self.resets+=1
            def read32(self,address):return self.cookie if address==0x20007FF0 else 1
            def running(self):return True
        probe=Probe();clock=iter(range(20))
        with self.assertRaises(ValueError):reset_waiting(probe,self.candidate,0x20007FC0,timeout=2,monotonic=lambda:next(clock),sleep=lambda _:None)
        self.assertEqual(probe.resets,1)
    def provision(self):
        return provision(self.target,self.candidate,self.identity,self.credential,self.anchor,self.qualifications,
                         '192.168.1.2',28883,100,utc_ms=lambda:1791770000123+int(self.target.elapsed*1000),
                         monotonic=lambda:self.target.elapsed,entropy=lambda n:b'\1'*n)
    def test_flash_executor_whole_readback_boot_last_protected_tail_no_reset(self):
        directory,output,desired,_=self.install_plan(); self.target.flash[:]=self.fixture.backup
        receipt=execute(self.target,directory,output,sha(desired))
        self.assertTrue(receipt['passed']); self.assertFalse(receipt['resetExecuted']); self.assertTrue(self.target.halted)
        writes=[c for c in self.target.calls if c[0]=='flash']
        self.assertEqual([w[1] for w in writes],[0x08002000,0x08000000])
        self.assertTrue(all(w[1]+w[2]<=0x0801F000 for w in writes))
        self.assertEqual(bytes(self.target.flash),desired); self.assertEqual(self.target.debug,0x100)
        self.assertTrue(receipt['cpuHalted']); self.assertTrue(receipt['watchdogFreezeRetained'])
    def test_fresh_backup_change_refused_before_flash(self):
        directory,output,desired,_=self.install_plan()
        with self.assertRaises(ValueError): execute(self.target,directory,output,sha(desired))
        self.assertFalse(any(c[0]=='flash' for c in self.target.calls))
        self.assertEqual(len((output/'fresh-before-1.bin').read_bytes()),131072)
    def test_interrupted_write_retains_restore_no_retry_or_reset(self):
        directory,output,desired,_=self.install_plan(); self.target.flash[:]=self.fixture.backup; self.target.fail_write=True
        with self.assertRaises(OSError): execute(self.target,directory,output,sha(desired))
        self.assertEqual(len([c for c in self.target.calls if c[0]=='flash']),1)
        receipt=json.loads((output/'execution-receipt.json').read_text()); self.assertFalse(receipt['passed']); self.assertTrue(receipt['flashExecuted'])
        self.assertTrue(self.target.halted); self.assertEqual(self.target.debug,0x100)
    def test_tampered_write_list_and_wrong_approval_refused(self):
        directory,_,desired,report=self.install_plan()
        with self.assertRaises(ValueError): validate_plan(directory,'0'*64)
        report['writes'][0]['address']=0x0801F000; (directory/'pc-upgrade-plan.json').write_text(json.dumps(report))
        with self.assertRaises(ValueError): validate_plan(directory,sha(desired))
    def test_pc3_requires_explicit_eight_page_qualification_before_target_access(self):
        self.candidate['layoutVersion']=3
        before=list(self.target.calls)
        with self.assertRaisesRegex(ValueError,'独占页布局'):
            self.provision()
        self.assertEqual(self.target.calls,before)

    def test_provision_stamps_after_large_writes_ready_last_and_exact_candidate(self):
        result=self.provision(); self.assertTrue(result['passed']); self.assertLess(result['maximumClockErrorMs'],1000)
        self.assertEqual(self.target.read32(0x20000100),CONFIG_READY); self.assertEqual(self.target.read32(0x20000400),FEATURE_READY)
        seconds=struct.unpack_from('<I',self.target.ram,0x108)[0]; millis=struct.unpack_from('<H',self.target.ram,0x100+698)[0]
        self.assertGreater(seconds*1000+millis,1791770004000)
        self.assertFalse(any(c[0]=='flash' for c in self.target.calls))
        ready=[c for c in self.target.calls if c[0]=='word']; self.assertEqual([c[1] for c in ready],[0x20000400,0x20000100])
    def test_slow_clock_before_ready_never_activates(self):
        self.target.last_delay=.4
        with self.assertRaises(ValueError): self.provision()
        self.assertEqual(self.target.read32(0x20000100),0); self.assertFalse(any(c[0]=='word' for c in self.target.calls))
    def test_halted_cpu_is_not_implicitly_resumed_or_provisioned(self):
        self.target.halted=True
        with self.assertRaises(ValueError): self.provision()
        self.assertFalse(self.target.calls)
    def test_clock_failure_after_ready_pauses_cpu_without_repeating(self):
        original=self.target.write32
        def delay_ready(address,value):
            original(address,value)
            if value==CONFIG_READY: self.target.elapsed+=2
        self.target.write32=delay_ready
        with self.assertRaises(ValueError): self.provision()
        self.assertTrue(self.target.halted); self.assertEqual(sum(c[0]=='word' and c[2]==CONFIG_READY for c in self.target.calls),1)
    def test_wrong_device_credential_target_and_active_config_refused(self):
        self.credential['deviceId']='wrong'
        with self.assertRaises(ValueError): self.provision()
        self.assertFalse(self.target.calls); self.credential['deviceId']='device-id'; self.target.flash[9000]^=1
        with self.assertRaises(ValueError): self.provision()
        self.target.flash[:]=self.image; struct.pack_into('<I',self.target.ram,0x100,CONFIG_READY)
        with self.assertRaises(ValueError): self.provision()
        self.assertFalse(self.target.calls)
    def test_wrong_abi_or_overlapping_symbols_refused(self):
        f=self.fixture; f.ar['bootAbiSha256']='x'; f.save()
        with self.assertRaises(ValueError): profile(f.app,f.boot,sha(f.a))
        f.ar['bootAbiSha256']=f.br['bootAbiSha256']; f.ar['debugSymbols']['tl_ram_features']['address']=0x20000100; f.save()
        with self.assertRaises(ValueError): profile(f.app,f.boot,sha(f.a))
    def test_probe_memory_ranges_and_output_parser_fail_closed(self):
        for address,size in ((0x08000000,131072),(0x20000000,32768),(CPUID,4)): memory_range(address,size)
        for address,size in ((0x1FFFF800,4),(0x0801FFFF,2),(0x20008000,4),(CPUID,5)):
            with self.assertRaises(ValueError): memory_range(address,size)
        self.assertEqual(word('J-Link>E000ED00 = 410FC241\n',CPUID),0x410FC241)
        with self.assertRaises(ValueError): word('read failed',CPUID)
        with self.assertRaises(ValueError): quoted('bad\npath')
    def test_read_only_candidate_discovery_never_reads_secret_fields(self):
        receipt=copy.deepcopy(self.fixture.ar)
        receipt['debugSymbols'].update({name:dict(address=address,bytes=4) for name,address in
                                       [('tl_board_error',0x20000004),('tl_millis',0x20000008),('tl_board_ip',0x2000000C)]})
        self.target.ram[12:16]=bytes([192,168,1,24])
        result=read_info(self.target,self.candidate,receipt)
        self.assertEqual(result['tl_board_ip'],'192.168.1.24'); self.assertFalse(result['flashWritten'])
        self.assertFalse(result['ramReady']); self.assertFalse(self.target.calls)
    def test_mailbox_sequence_reuse_and_busy_refused_before_write(self):
        address=self.candidate['addresses']['tl_ram_confirmation']; struct.pack_into('<I',self.target.ram,address-0x20000000+32,5)
        with self.assertRaises(ValueError): confirm_source(self.target,self.candidate,1,'01a12400-0000-7000-8001-000000000001',5)
        self.assertFalse(self.target.calls)
    def test_mailbox_result_reports_busy_without_retry(self):
        original=self.target.write32
        def respond(address,value):
            original(address,value)
            if address==0x20000500:
                seq=struct.unpack_from('<I',self.target.ram,0x504)[0]
                struct.pack_into('<iI',self.target.ram,0x51C,-3,seq)
        self.target.write32=respond
        with self.assertRaises(ValueError): confirm_source(self.target,self.candidate,1,'01a12400-0000-7000-8001-000000000001',1)
        self.assertEqual(sum(c[0]=='word' for c in self.target.calls),1)
    def test_persistent_commander_pipe_barrier_and_error_without_hardware(self):
        script=self.fixture.root/'fake_commander.py'
        script.write_text('import sys\npending="S/N: -269900313\\nVTref=3.340V\\nJ-Link uptime (since boot): N/A (Not supported by this model)\\n"\n'
            'for line in sys.stdin:\n'
            ' if line.strip()=="exit": break\n'
            ' if line.strip()=="bad": pending+="ERROR: synthetic\\n"\n'
            ' if line.strip()=="unsupported": pending+="Command string not supported\\n"\n'
            ' if line.strip()=="mem32 0xE000EDF0 1": pending+="J-Link>E000EDF0 = 01010001\\n"\n'
            ' if line.startswith("mem32"): pending+="J-Link>E000ED00 = 410FC241\\n"\n'
            ' if line.strip()=="?": print(pending+"Perform power trace (not supported by all models)\\n",flush=True);pending=""\n')
        original=subprocess.Popen
        def spawn(arguments,**kwargs):
            self.assertIn('-AutoConnect',arguments)
            self.assertEqual(kwargs.pop('creationflags'),0x08000000)
            return original([sys.executable,'-u',str(script)],**kwargs)
        # The child is a Python pipe fixture on every host; keep the real
        # Commander's Windows-only gate unchanged and scope the OS mock here.
        with (patch('native_probe.os', SimpleNamespace(name='nt')),
              patch('native_probe.subprocess.CREATE_NO_WINDOW',0x08000000,create=True),
              patch('native_probe.subprocess.Popen',spawn)):
            captured=[];exchange=Commander.exchange
            def record(probe,commands,*args,**kwargs):
                captured.extend(commands);return exchange(probe,commands,*args,**kwargs)
            with patch.object(Commander,'exchange',record):
                probe=Commander('unused-fake-executable',4025066983,self.fixture.root)
            try:
                self.assertIn('exec SetRestartOnClose=0',captured)
                self.assertIn('exec SetSkipDebugDeInit=1',captured)
                self.assertFalse(probe.flash_loader)
                with self.assertRaises(ValueError): probe.write_flash(0x08002000,b'\xff'*1024)
                self.assertEqual(word(probe.exchange([]),CPUID),0x410FC241)
                self.assertTrue(probe.running())
                self.assertEqual(word(probe.exchange([]),CPUID),0x410FC241)
                with self.assertRaises(RuntimeError): probe.exchange(['bad'])
                with self.assertRaises(RuntimeError): probe.exchange(['unsupported'])
            finally: probe.close()
            loader=Commander('unused-fake-executable',4025066983,self.fixture.root,flash_loader=True)
            try:self.assertTrue(loader.flash_loader)
            finally:loader.close()
    def test_ram_adapter_uses_direct_aligned_words_no_downloader(self):
        probe=Commander.__new__(Commander); calls=[]; probe.exchange=lambda commands:calls.extend(commands)
        probe.write_ram(0x20000102,b'\x01\x02\x03\x04\x05\x06\x07')
        self.assertEqual(calls,['w2 0x20000102 0x0201','w4 0x20000104 0x06050403','w1 0x20000108 0x07'])
        with self.assertRaises(ValueError): probe.write_ram(0x20007FBC,b'\0'*8)
    def test_cpu_state_uses_dhcsr_without_register_dump(self):
        probe=Commander.__new__(Commander);calls=[]
        for status,expected in ((0x01010001,True),(0x00030003,False)):
            def exchange(commands):
                calls.extend(commands);return f'E000EDF0 = {status:08X}\n'
            probe.exchange=exchange
            self.assertEqual(probe.running(),expected)
        self.assertEqual(calls,['mem32 0xE000EDF0 1']*2)
        for status in (0,0x00080001,0x01090001):
            probe.exchange=lambda commands:f'E000EDF0 = {status:08X}\n'
            with self.assertRaises(ValueError):probe.running()

class BusinessProofCases(unittest.TestCase):
    def setUp(self):
        self.identity=dict(projectId='p',deviceId='d',model=dict(id='model',versionNumber='1.2.0'))
        self.source=dict(sourceRecordId='source',convertResult=2,messages=[
            dict(kind=0,body=dict(messageId='prop',modelVersion='1.2.0',occurredAt='2026-10-12T01:00:00Z',payload=dict(doorOpen=False,unlockCount=11))),
            dict(kind=2,body=dict(messageId='event',modelVersion='1.2.0',occurredAt='2026-10-12T01:00:00Z',params=dict(sourceRecordId='source',doorOpen=False,unlockCount=11)))])
        self.event=dict(messageId='event',eventKey='unlockRecord',params=copy.deepcopy(self.source['messages'][1]['body']['params']),
                        occurredAt='2026-10-12T01:00:00Z',modelVersion='1.2.0',thingModelVersionId='model',eligibility='CURRENT',level='INFO')
        self.rows={key:dict(ts='2026-10-12T01:00:00Z',value=value,dataType='SWITCH' if type(value) is bool else 'NUMBER',
                            modelVersion='1.2.0',thingModelVersionId='model') for key,value in dict(doorOpen=False,unlockCount=11).items()}
        self.cursor=None; self.extra=False
        self.log=dict(messageId='prop',deviceId='d',protocol='MQTT',direction='UP',messageType='PROPERTY_REPORT',ts='2026-10-12T01:00:00Z',processedAt='2026-10-12T01:00:01Z',errorCode=None,truncated=False,sampled=False,payloadSummary=json.dumps(dict(doorOpen=False,unlockCount=11)))
        self.logs=[self.log];self.missing=False
    def request(self,path):
        if '/events/' in path: return self.event
        if '/messages?' in path:return dict(items=self.logs,nextCursor=self.cursor,hasMore=self.cursor is not None)
        key=urllib.parse.parse_qs(urllib.parse.urlparse(path).query)['propertyKey'][0]
        return dict(items=[] if self.missing else [self.rows[key]]*(2 if self.extra else 1),nextCursor=self.cursor)
    def test_exact_processed_message_and_history_without_claiming_history_row_id(self):
        proof=prove_source(self,self.identity,self.source); self.assertTrue(proof['allBusinessFactsPresent']); self.assertTrue(proof['propertyMessageIdVerified']);self.assertFalse(proof['propertyHistoryRowMessageIdVerified'])
    def test_distinct_same_second_messages_require_complete_multiset_of_points(self):
        self.logs.append(dict(self.log,messageId='other'));self.extra=True
        self.assertTrue(prove_source(self,self.identity,self.source)['allBusinessFactsPresent'])
        self.extra=False
        with self.assertRaises(ValueError):prove_source(self,self.identity,self.source)
    def test_degraded_history_cannot_be_replaced_by_processed_log(self):
        self.missing=True
        with self.assertRaises(ValueError):prove_source(self,self.identity,self.source)
    def test_missing_id_payload_or_processing_and_truncated_logs_refused(self):
        for key,value in [('messageId','wrong'),('payloadSummary','{}'),('processedAt',None),('truncated',True),('sampled',True),('errorCode','QUOTA')]:
            old=self.log[key];self.log[key]=value
            with self.subTest(key=key),self.assertRaises(ValueError):prove_source(self,self.identity,self.source)
            self.log[key]=old
    def test_wrong_event_id_model_source_or_level_refused(self):
        for key,value in [('messageId','other'),('thingModelVersionId','other'),('level','WARNING')]:
            old=self.event[key]; self.event[key]=value
            with self.assertRaises(ValueError): prove_source(self,self.identity,self.source)
            self.event[key]=old
        self.event['params']['sourceRecordId']='wrong'
        with self.assertRaises(ValueError): prove_source(self,self.identity,self.source)
    def test_boolean_number_coercion_missing_duplicate_and_cursor_refused(self):
        self.rows['doorOpen']['value']=0
        with self.assertRaises(ValueError): prove_source(self,self.identity,self.source)
        self.rows['doorOpen']['value']=False; self.extra=True
        with self.assertRaises(ValueError): prove_source(self,self.identity,self.source)
        self.extra=False; self.cursor='more'
        with self.assertRaises(ValueError): prove_source(self,self.identity,self.source)
    def test_quarantined_source_cannot_be_confirmed(self):
        self.source['convertResult']=-1
        with self.assertRaises(ValueError): prove_source(self,self.identity,self.source)
if __name__=='__main__': unittest.main()
