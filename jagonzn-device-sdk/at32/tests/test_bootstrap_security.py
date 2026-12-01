"""真实C模块及Python签名服务互操作；不连接设备、不写真实凭据。"""
import os
import shutil
import hashlib
import json
import subprocess
import sys
import unittest
import uuid
from pathlib import Path

SDK=Path(__file__).resolve().parents[1]
ROOT=SDK.parents[1]
sys.path.insert(0,str(SDK/'tools'))
from signed_time_server import TimeSigner
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

def linux(path):
    text=path.resolve().as_posix()
    if os.name!='nt':return text
    if len(text)<3 or text[1:3]!=':/':raise ValueError('测试入口要求Windows工作区')
    return '/mnt/'+text[0].lower()+text[2:]

class Cases(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if shutil.which('wsl' if os.name=='nt' else 'gcc') is None:raise unittest.SkipTest('缺少WSL/gcc宿主编译器')
        cls.output=ROOT/'.private/at32-validation'/('bootstrap-security-regression-'+str(uuid.uuid4()))
        cls.output.mkdir(parents=True)
    def run_c(self,name,sources,crypto=False,args=()):
        library=ROOT/'.private/at32-toolchain/bearssl/build/libbearssl.a'
        if crypto and not library.is_file():self.skipTest('未提供已核定BearSSL宿主库，不能声称密码回归通过')
        folder=self.output/name;folder.mkdir()
        library=ROOT/'.private/at32-toolchain/bearssl/build/libbearssl.a'
        files=[SDK/'src'/(s+'.c') for s in sources]+[SDK/'tests'/(name+'_vectors.c')]
        command=['gcc','-std=c99','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-I'+linux(SDK/'src')]
        if name in ('time_ch395','startup_session'):command+=['-DTL_TIME_CH395_HOST','-I'+linux(SDK/'tests')]
        if name in ('slib_material','seed_store'):command+=['-DTL_SLIB_HOST']
        if name=='seed_store':command+=['-DTL_SEED_COUNTER_HOST']
        if name=='config_flash':command+=['-DTL_CONFIG_FLASH_HOST']
        if crypto:command+=['-I'+linux(library.parents[1]/'inc')]
        command += [linux(p) for p in files]
        if crypto:command+=[linux(library)]
        command+=['-o',linux(folder/'test')]
        build=subprocess.run((["wsl","--"] if os.name=='nt' else [])+command,capture_output=True,timeout=60)
        (folder/'compile.stdout').write_bytes(build.stdout);(folder/'compile.stderr').write_bytes(build.stderr)
        self.assertEqual(build.returncode,0,build.stderr.decode(errors='replace'))
        run=subprocess.run((["wsl","--"] if os.name=='nt' else [])+[linux(folder/'test'),*[linux(p) for p in args]],capture_output=True,timeout=60)
        (folder/'run.stdout').write_bytes(run.stdout);(folder/'run.stderr').write_bytes(run.stderr)
        self.assertEqual(run.returncode,0,run.stderr.decode(errors='replace'));self.assertIn(b'PASS:',run.stdout)
        (folder/'proof.json').write_text(json.dumps({'passed':True,'sha256':{str(p.relative_to(ROOT)):hashlib.sha256(p.read_bytes()).hexdigest() for p in files},'hardwareWritten':False},indent=2))
    def test_early_outbox_import(self):self.run_c('early_import',['jagonzn_config_store','jagonzn_lock_uart','jagonzn_early_store','jagonzn_early_import','jagonzn_lock_outbox','jagonzn_lock_uplink','jagonzn_mqtt','jagonzn_format'],True)
    def test_early_source_durability(self):self.run_c('early_store',['jagonzn_config_store','jagonzn_lock_uart','jagonzn_early_store'])
    def test_slib_material_gate(self):
        from slib_install_plan import profile
        material=self.output/'slib-fixture.bin'
        material.write_bytes(profile(bytes([1])*32,'slot:fixture','a'*64,bytes([2])*32,bytes([3])*32,bytes([4])*16))
        self.run_c('slib_material',['jagonzn_slib_material'],args=(material,))
    def test_protected_seed_atomicity(self):
        from slib_install_plan import profile,installation_segments,seed_envelope
        material=self.output/'seed-fixture.bin'
        raw=profile(bytes([1])*32,'slot:fixture','a'*64,bytes([2])*32,bytes([3])*32,bytes([4])*16);material.write_bytes(raw)
        public=ec.generate_private_key(ec.SECP256R1()).public_key().public_bytes(serialization.Encoding.X962,serialization.PublicFormat.UncompressedPoint)
        spec={'hostname':'mqtt.test','project':'project_1','device':'device_1','client_id':'client_1','model':'1.1.0','ip':'192.168.1.99','port':18883,'time_port':18884,'ca_dn':'30','ca_point':public.hex()}
        segments=installation_segments(raw,spec,public,bytes([5])*12)
        seed=self.output/'initial-seed.bin';seed.write_bytes(seed_envelope(raw))
        config=self.output/'factory-config.bin';config.write_bytes(segments['configuration'])
        early=self.output/'factory-early.bin';early.write_bytes(segments['early_sources'])
        self.run_c('seed_store',['jagonzn_slib_material','jagonzn_seed_store','jagonzn_seed_counter','jagonzn_entropy_state','jagonzn_config_store','jagonzn_boot_config','jagonzn_config_envelope','jagonzn_config_security','jagonzn_long_config','jagonzn_early_store','jagonzn_lock_uart'],True,(material,seed,config,early))
    def test_storage_power_interruptions(self):self.run_c('config_store',['jagonzn_config_store'])
    def test_long_config_bounds(self):self.run_c('long_config',['jagonzn_long_config'])
    def test_real_curve_and_credentials(self):self.run_c('config_security',['jagonzn_long_config','jagonzn_config_security'],True)
    def test_signed_time_replay(self):self.run_c('signed_time',['jagonzn_long_config','jagonzn_config_security','jagonzn_signed_time'],True)
    def test_encrypted_envelope(self):self.run_c('config_envelope',['jagonzn_long_config','jagonzn_config_security','jagonzn_config_envelope'],True)
    def test_authenticated_store_power_interruptions(self):self.run_c('boot_config',['jagonzn_long_config','jagonzn_config_security','jagonzn_config_envelope','jagonzn_config_store','jagonzn_boot_config'],True)
    def test_entropy_commit_before_output(self):self.run_c('entropy_state',['jagonzn_entropy_state'],True)
    def test_bounded_time_http(self):self.run_c('time_http',['jagonzn_long_config','jagonzn_config_security','jagonzn_time_http'],True)
    def test_board_config_flash_whitelist(self):self.run_c('config_flash',['jagonzn_config_store','jagonzn_config_flash'])
    def test_client_configuration_handoff(self):self.run_c('boot_client',['jagonzn_long_config','jagonzn_config_security','jagonzn_boot_client'],True)
    def test_ch395_time_socket(self):self.run_c('time_ch395',['jagonzn_long_config','jagonzn_config_security','jagonzn_time_http','jagonzn_time_ch395'],True)
    def test_startup_session_chain(self):
        import hmac
        key=ec.generate_private_key(ec.SECP256R1())
        public=self.output/'session-public.bin';response=self.output/'session-response.bin'
        public.write_bytes(key.public_key().public_bytes(serialization.Encoding.X962,serialization.PublicFormat.UncompressedPoint))
        identity=bytes([1])+bytes(31)
        nonce=hmac.new(bytes([0xa5])*32,b'TL-ENTROPY-OUTPUT-v1'+identity,'sha256').digest()
        request=b'TLTQ\x01\x00P\x00'+bytes(8)+identity+nonce
        response.write_bytes(TimeSigner(key,lambda:1792650000000,lambda:True).respond(request))
        self.run_c('startup_session',['jagonzn_long_config','jagonzn_config_security','jagonzn_config_envelope','jagonzn_config_store','jagonzn_boot_config','jagonzn_entropy_state','jagonzn_signed_time','jagonzn_time_http','jagonzn_time_ch395','jagonzn_bootstrap','jagonzn_boot_client','jagonzn_startup_session'],True,(public,response))
    def test_cross_language_boot_chain(self):
        key=ec.generate_private_key(ec.SECP256R1())
        public=self.output/'public.bin';response=self.output/'response.bin'
        public.write_bytes(key.public_key().public_bytes(serialization.Encoding.X962,serialization.PublicFormat.UncompressedPoint))
        request=b'TLTQ\x01\x00P\x00'+bytes(8)+bytes([1])+bytes(31)+bytes([2])+bytes(31)
        response.write_bytes(TimeSigner(key,lambda:1792650000000,lambda:True).respond(request))
        self.run_c('bootstrap',['jagonzn_long_config','jagonzn_config_security','jagonzn_signed_time','jagonzn_bootstrap'],True,(public,response))
if __name__=='__main__':unittest.main()
