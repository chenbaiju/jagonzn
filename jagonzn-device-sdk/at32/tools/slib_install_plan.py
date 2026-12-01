"""准备sLib只读材料及安装审查，绝不连接探针或自动修改保护。
材料仅写Windows当前用户DPAPI封存；CRC不是签名，安全根依赖可信安装与实际硬件保护。
"""
import argparse,ctypes,hashlib,json,os,re,secrets,struct,zlib
from ctypes import wintypes
from pathlib import Path
from private_output import restrict_directory

def profile(identity,reference,token,key,seed,nonce,utc_offset_minutes=0):
 if len(identity)!=32 or not any(identity) or identity==b'\xff'*32:raise ValueError('非法配置身份')
 if not re.fullmatch(r'slot:[!-~]{1,59}',reference) or not re.fullmatch('[0-9a-fA-F]{64}',token):raise ValueError('非法凭据槽/令牌')
 if any(len(x)!=n or not any(x) or x==b'\xff'*n for x,n in [(key,32),(seed,32),(nonce,16)]):raise ValueError('缺少高熵材料')
 out=bytearray(288);out[:8]=b'TLSV\x02\x00\x20\x01';out[8:40]=identity;out[40:72]=key;out[72:104]=seed
 out[104:104+len(reference)]=reference.encode('ascii');out[169:233]=token.encode('ascii');out[234:250]=nonce
 if type(utc_offset_minutes) is not int or not -720<=utc_offset_minutes<=840:raise ValueError('锁控UTC偏移越界')
 struct.pack_into('<iII',out,250,utc_offset_minutes,0x544c5038,1000)
 struct.pack_into('<I',out,284,zlib.crc32(out[:284])&0xffffffff);return bytes(out)

def plan(identity,profile_bytes):
 if len(profile_bytes)!=288:raise ValueError('材料长度错误')
 regions=[('configuration',0x08017000,0x08017800),('early_sources',0x08017800,0x08018000),
          ('seed_state_candidate',0x08018000,0x08018800),('monotonic_candidate',0x08018800,0x08019800),
          ('slib_instruction',0x0801cc00,0x0801d000),('slib_data',0x0801d000,0x0801d400)]
 for i,(_,start,end) in enumerate(regions):
  if start&1023 or end&1023 or not 0x08017000<=start<end<=0x0801e800:raise ValueError('布局越界')
  if i and regions[i-1][2]>start:raise ValueError('布局重叠')
 return {'schema':'TL-SLIB-INSTALL-PLAN/1','configurationIdentity':identity.hex(),
         'profileSha256':hashlib.sha256(profile_bytes).hexdigest(),'regions':[{'name':n,'start':s,'endExclusive':e} for n,s,e in regions],
         'slibPages':{'instructionStart':115,'dataStart':116,'end':116},
         'executable':False,'flashExecuted':False,'requiresExplicitProtectionAuthorization':True,
         'requirements':['fresh matching full backups and original option-byte snapshot','bind complete application and slib code image hashes; no unbound instruction page','prove reserved pages empty or explicitly migrate','initialize and test authenticated seed state and monotonic recovery before protection','write and verify all ordinary pages before enabling slib','enable slib before read protection per vendor instructions','verify reset readback and actual outside-debug read refusal','retain encrypted manufacturing escrow and document mass-erase implications'],
         'openGates':['fresh target backups and migration of nonempty reserved pages','qualified authenticated time within the existing 100ms signer budget','vendor qualification of reserved blank instruction page','hardware acceptance after explicit installation authorization']}

def validate_application(build,application):
 if (build.get('layoutVersion')!=3 or build.get('notFlashable') or build.get('linkExit')!=0 or
     not build.get('axfHexBinIdentical') or not build.get('realBoardProviderSupplied') or
     hashlib.sha256(application).hexdigest()!=build.get('binarySha256')):
  raise ValueError('必须绑定可安装布局3的真实保护供应完整候选')

def seed_envelope(material):
 from cryptography.hazmat.primitives.ciphers.aead import AESGCM
 import hmac
 if len(material)!=288:raise ValueError('材料长度错误')
 identity=material[8:40];key=hmac.new(material[40:72],b'TL-SEED-ENVELOPE-v1'+identity,'sha256').digest()
 nonce=material[234:238]+bytes(8);header=b'TLSS\x01\x00\x6c\x00'+identity+bytes(8)+nonce
 return header+AESGCM(key).encrypt(nonce,material[72:104],header)

def store_page(identity,envelope):
 if len(identity)!=32 or not 0<len(envelope)<=960:raise ValueError('存储载荷越界')
 out=bytearray(b'\xff'*1024);struct.pack_into('<4I',out,0,0x31474643,1,1,len(envelope));out[16:48]=identity;out[48:48+len(envelope)]=envelope
 struct.pack_into('<II',out,1016,zlib.crc32(out[:1016])&0xffffffff,0x54494d43);return bytes(out)

def long_config_wire(spec,reference,time_public):
 import ipaddress
 from cryptography.hazmat.primitives.asymmetric import ec
 out=bytearray(768);out[:8]=b'TLCF\x02\x00\x00\x03'
 def text(offset,value,maximum):
  b=value.encode('ascii')
  if not b or len(b)>maximum or b'\x00' in b:raise ValueError('配置文本越界')
  out[offset:offset+len(b)]=b
 hostname=spec['hostname']
 if not isinstance(hostname,str) or len(hostname)>64 or any(not re.fullmatch(r'[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?',label) for label in hostname.split('.')):raise ValueError('DNS名称无效')
 for name in ('project','device','client_id'):
  if not isinstance(spec[name],str) or not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]{0,63}',spec[name]):raise ValueError('配置身份文本无效')
 if not re.fullmatch(r'slot:[A-Za-z0-9][A-Za-z0-9_-]{0,58}',reference):raise ValueError('凭据槽无效')
 if not re.fullmatch(r'(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})',spec['model']) or any(int(x)>65535 for x in spec['model'].split('.')):raise ValueError('模型版本无效')
 for offset,name in [(16,'hostname'),(81,'project'),(146,'device'),(211,'client_id')]:text(offset,spec[name],64)
 text(276,reference,64);text(341,spec['model'],32)
 ip=ipaddress.IPv4Address(spec['ip'])
 if ip.packed[0]==0 or ip.packed[0]==127 or ip.packed[0]>=224:raise ValueError('配置IPv4无效')
 out[374:378]=ip.packed;port=spec['port'];time_port=spec['time_port']
 if type(port)is not int or type(time_port)is not int or not 1<=port<=65535 or not 1<=time_port<=65535:raise ValueError('端口越界')
 dn=bytes.fromhex(spec['ca_dn']);point=bytes.fromhex(spec['ca_point'])
 if not 1<=len(dn)<=256 or not any(dn) or len(point)!=65 or len(time_public)!=65:raise ValueError('CA/授时公钥长度无效')
 ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(),point);ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(),time_public)
 struct.pack_into('<H',out,8,time_port);struct.pack_into('<HH',out,378,port,len(dn));out[382:382+len(dn)]=dn;out[638:703]=point;out[703:768]=time_public
 return bytes(out)

def installation_segments(material,spec,time_public,nonce):
 from cryptography.hazmat.primitives.ciphers.aead import AESGCM
 import hmac
 identity=material[8:40];reference=material[104:169].split(b'\0')[0].decode('ascii');wire=long_config_wire(spec,reference,time_public)
 header=b'TLCE\x01\x00\x44\x03'+nonce+identity
 envelope=header+AESGCM(material[40:72]).encrypt(nonce,wire,header)
 token=material[169:233];digest=hmac.new(token,b'Jagonzn/JG-M01/command/v1'+spec['project'].encode()+b'\0'+spec['device'].encode()+b'\0'+b'source-identity/v1','sha256').digest()
 domain=hashlib.sha256(b'TL-EARLY-DOMAIN-v1'+digest+spec['model'].encode()).digest()
 early=bytearray(944);struct.pack_into('<IIQ',early,0,0x31534554,0,1)
 return {'configuration':store_page(identity,envelope)+b'\xff'*1024,'early_sources':store_page(domain,early)+b'\xff'*1024,
         'seed_state_candidate':store_page(identity,seed_envelope(material))+b'\xff'*1024,'monotonic_candidate':b'\xff'*4096,
         'slib_instruction':b'\xff'*1024,'slib_data':material+b'\xff'*(1024-len(material))}

def protect(data):
 if os.name!='nt':raise ValueError('只允许Windows DPAPI封存真实材料')
 class Blob(ctypes.Structure):_fields_=[('size',wintypes.DWORD),('data',ctypes.POINTER(ctypes.c_ubyte))]
 buffer=ctypes.create_string_buffer(data);source=Blob(len(data),ctypes.cast(buffer,ctypes.POINTER(ctypes.c_ubyte)));target=Blob()
 crypt=ctypes.WinDLL('crypt32',use_last_error=True)
 crypt.CryptProtectData.argtypes=[ctypes.POINTER(Blob),ctypes.c_wchar_p,ctypes.c_void_p,ctypes.c_void_p,ctypes.c_void_p,wintypes.DWORD,ctypes.POINTER(Blob)]
 if not crypt.CryptProtectData(ctypes.byref(source),'Jagonzn sLib factory material',None,None,None,1,ctypes.byref(target)):raise ValueError('DPAPI封存失败')
 try:return ctypes.string_at(target.data,target.size)
 finally:
  ctypes.memset(buffer,0,len(buffer));ctypes.memset(target.data,0,target.size)
  kernel=ctypes.WinDLL('kernel32');kernel.LocalFree.argtypes=[ctypes.c_void_p];kernel.LocalFree(target.data)

def main():
 parser=argparse.ArgumentParser(description=__doc__)
 parser.add_argument('--lock-utc-offset-minutes',type=int,required=True);parser.add_argument('--configuration-identity',required=True);parser.add_argument('--identity-file',type=Path,required=True)
 parser.add_argument('--long-config-json',type=Path,required=True);parser.add_argument('--application-package',type=Path,required=True)
 parser.add_argument('--credential-dpapi',type=Path,required=True);parser.add_argument('--reference',required=True);parser.add_argument('--output',type=Path,required=True)
 args=parser.parse_args();root=Path(__file__).resolve().parents[3];output=args.output.resolve();allowed=(root/'.private/at32-validation').resolve()
 if not output.is_relative_to(allowed) or output==allowed or output.exists():raise ValueError('须使用独立的新私有验证目录')
 identity=bytes.fromhex(args.configuration_identity);public=json.loads(args.identity_file.read_text(encoding='utf-8'))
 from local_ram_recovery import decrypt
 credential=decrypt(args.credential_dpapi)
 if public['deviceId']!=credential['deviceId'] or public['credentialId']!=credential['id']:raise ValueError('设备及凭据不匹配')
 material=profile(identity,args.reference,credential['plainSecret'],secrets.token_bytes(32),secrets.token_bytes(32),secrets.token_bytes(16),args.lock_utc_offset_minutes)
 from cryptography.hazmat.primitives import serialization
 from cryptography.hazmat.primitives.asymmetric import ec
 signing=ec.generate_private_key(ec.SECP256R1());public_key=signing.public_key().public_bytes(serialization.Encoding.X962,serialization.PublicFormat.UncompressedPoint)
 pem=signing.private_bytes(serialization.Encoding.PEM,serialization.PrivateFormat.PKCS8,serialization.NoEncryption()).decode('ascii')
 spec=json.loads(args.long_config_json.read_text(encoding='utf-8'))
 if spec['project']!=public['projectKey'] or spec['device']!=public['deviceKey'] or spec['client_id']!=public['clientId']:raise ValueError('公开长效配置身份不匹配')
 segments=installation_segments(material,spec,public_key,secrets.token_bytes(12))
 application=(args.application_package/'test-mqtt.bin').read_bytes();build=json.loads((args.application_package/'build-receipt.json').read_text())
 validate_application(build,application)
 receipt=plan(identity,material);receipt['applicationSha256']=build['binarySha256'];receipt['applicationBytes']=len(application)
 receipt['timePublicKey']=public_key.hex();receipt['timeSourceHealthy']=False
 receipt['segmentsSha256']={name:hashlib.sha256(data).hexdigest() for name,data in segments.items()}
 receipt['instructionPagePolicy']='deliberately blank reserved instruction page; no callable secret-bearing instructions'
 receipt['deviceId']=public['deviceId'];receipt['credentialId']=public['credentialId']
 output.mkdir(parents=True);restrict_directory(output)
 payload=json.dumps({'profileHex':material.hex(),'segmentsHex':{name:data.hex() for name,data in segments.items()},'receipt':receipt},separators=(',',':')).encode()
 try:(output/'factory-material.dpapi').write_bytes(protect(payload));(output/'time-signer.dpapi').write_bytes(protect(json.dumps({'pem':pem}).encode()));(output/'install-plan.json').write_text(json.dumps(receipt,indent=2),encoding='utf-8')
 finally:credential.clear()
 print('已生成DPAPI材料和非执行安装审查；未连接探针、未开启保护')
if __name__=='__main__':main()
