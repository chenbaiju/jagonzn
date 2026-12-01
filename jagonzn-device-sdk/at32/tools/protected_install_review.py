"""片内保护首次安装的离线差异审查；不连接探针、不输出执行脚本。

先由既有包/更新规划器验证Boot ABI、应用及来源格式，再叠加已封存工厂分区。
包含真实材料的整片目标必须由调用方DPAPI封存，不能写明文BIN。
"""
import hashlib,struct,zlib

REGIONS={
 'configuration':(0x17000,2048),'early_sources':(0x17800,2048),
 'seed_state_candidate':(0x18000,2048),'monotonic_candidate':(0x18800,4096),
 'slib_instruction':(0x1cc00,1024),'slib_data':(0x1d000,1024),
}
PRESERVE=(('boot',0,0x2000),('reliable_archive_and_overflow',0x16000,0x17000),('business_sources_and_commands',0x1f000,0x20000))
def sha(data):return hashlib.sha256(data).hexdigest()

def compose(source,second,base_desired,segments,factory,read_proof):
 if len(source)!=131072 or source!=second or len(base_desired)!=131072:raise ValueError('需要一致的128KB新鲜双备份及基础目标')
 if not read_proof.get('doubleBackupMatched') or read_proof.get('sha256')!=sha(source) or read_proof.get('probeSerial')!=4025066983:raise ValueError('实板备份回执不匹配')
 if read_proof.get('flashSizeRegister')!=128 or len(read_proof.get('deviceUidSha256',''))!=64 or read_proof.get('optionBytes')!=16 or len(read_proof.get('optionBytesSha256',''))!=64:raise ValueError('缺少芯片容量/UID及原始选项字节快照')
 if read_proof.get('cpuHalted') is not False:raise ValueError('实板未明确运行')
 regs=read_proof.get('registers',{})
 if any(type(regs.get(name))is not int for name in ('UOB','SLIB_CDR0','SLIB_CDR1')):raise ValueError('保护寄存器回执不完整')
 if regs.get('UOB',2)&2 or regs.get('SLIB_CDR0',8)&8 or regs.get('SLIB_CDR1',-1)!=0:raise ValueError('只允许已核实未保护状态的首次安装')
 if set(segments)!=set(REGIONS) or set(factory.get('segmentsSha256',{}))!=set(REGIONS):raise ValueError('工厂分区集合不一致')
 material=segments['slib_data'][:288]
 if len(material)!=288 or sha(material)!=factory['profileSha256'] or material[:8]!=b'TLSV\x02\x00\x20\x01' or struct.unpack_from('<I',material,284)[0]!=zlib.crc32(material[:284]):raise ValueError('工厂材料摘要/版本/CRC错误')
 if material[8:40].hex()!=factory['configurationIdentity']:raise ValueError('工厂配置身份不符')
 if factory.get('slibPages')!={'instructionStart':115,'dataStart':116,'end':116}:raise ValueError('sLib页布局不符')
 from native_pc_upgrade import read_metadata
 old=read_metadata(source);new=read_metadata(base_desired)
 for image,meta in ((source,old),(base_desired,new)):
  if meta.get('layoutVersion')!=3 or meta['state']!=2 or sha(image[:8192])!=meta['bootSha256'] or sha(image[8192:8192+meta['appBytes']])!=meta['appSha256']:raise ValueError('源或候选元数据未绑定完整Boot/应用')
 if new['appSha256']!=factory['applicationSha256'] or new['appBytes']!=factory['applicationBytes']:raise ValueError('候选与工厂审查不符')
 target=bytearray(base_desired);allowed=[(0x2000,0x16000),(0x1e800,0x1f000)]
 for name,(start,size) in REGIONS.items():
  data=segments[name]
  if len(data)!=size or sha(data)!=factory['segmentsSha256'][name]:raise ValueError('工厂分区长度或摘要不符')
  if source[start:start+size]!=b'\xff'*size:raise ValueError('首次安装分区不是空白；需要独立迁移/恢复审查')
  target[start:start+size]=data;allowed.append((start,start+size))
 if segments['monotonic_candidate']!=b'\xff'*4096 or segments['slib_instruction']!=b'\xff'*1024:raise ValueError('计数或指令保留区不是规定初值')
 if segments['slib_data'][288:]!=b'\xff'*(1024-288):raise ValueError('sLib材料尾部不是空白')
 preserved=[]
 for name,start,end in PRESERVE:
  if target[start:end]!=source[start:end]:raise ValueError('目标改变了禁止覆盖的现有分区')
  preserved.append({'name':name,'address':0x08000000+start,'bytes':end-start,'sha256':sha(source[start:end])})
 if any(source[i]!=target[i] and not any(lo<=i<hi for lo,hi in allowed) for i in range(131072)):raise ValueError('目标改变了审查范围之外的字节')
 writes=[]
 for start in range(0,131072,1024):
  data=target[start:start+1024]
  if source[start:start+1024]!=data:writes.append({'address':0x08000000+start,'bytes':1024,'sha256':sha(data)})
 return bytes(target),{'schema':'TL-PROTECTED-INSTALL-REVIEW/1','probeSerial':read_proof['probeSerial'],
  'sourceFlashSha256':sha(source),'targetFlashSha256':sha(target),'applicationSha256':new['appSha256'],
  'sourceMetadata':old,'targetMetadata':new,'writes':writes,'writeBytes':sum(w['bytes'] for w in writes),'preserved':preserved,
  'protectionPlan':{'sLibPages':factory['slibPages'],'readProtectionRequired':True,'readProtectionLevel':'low/access protection only; no irreversible high-level protection','order':['verify ordinary writes','enable and verify sLib','enable read protection while restoring all other original option bytes','controlled reset and functional acceptance'],'originalOptionBytesSha256':read_proof['optionBytesSha256'],'preserveOptionFields':['USR','DATA0','DATA1','WRPRT0','WRPRT1','WRPRT2','WRPRT3'],'executionImplementationQualified':False,'executed':False},
  'requiresExplicitInstallationAndProtectionAuthorization':True,'requiresFreshSourceMatchBeforeWrite':True,
  'hardwareQualified':False,'flashExecuted':False,'resetIssued':False,'protectionChanged':False,'executableScriptProduced':False,
  'openGates':['qualify blank sLib instruction page and actual protected data access','board-facing signed-time service reachability and live health','counter lifetime and runtime stack acceptance','explicit authorization for this exact target and protection operation'],
  'recovery':'before protection retain complete original backup; disabling sLib or reverting read protection may mass erase; do not promise debug rollback after protection'}
