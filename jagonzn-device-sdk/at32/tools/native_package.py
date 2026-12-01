"""离线组装JG-M01 v2分区审查包；无探针调用，不构成烧录或OTA授权。"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import zlib
from firmware_codec import encode, decode
from private_output import restrict_directory

FLASH_BYTES=0x20000
ORIGINAL_REGIONS=(('bootloader',0,0x2000),('application',0x2000,0xD800),
                  ('records',0xF800,0x400),('configuration',0xFC00,0x400),
                  ('upgrade-cache',0x10000,0xD800),('tail',0x1D800,0x2800))

def sha(data): return hashlib.sha256(data).hexdigest()

def metadata(app, compressed, boot, layout=2):
    page=bytearray(b'\xff'*1024)
    # INSTALLED表示本机包中应用字节已安装；不是平台健康、原子提交或来源签名。
    struct.pack_into('<7I',page,0,0x32554C54,layout,1,1,2,len(app),len(compressed))
    page[28:60]=hashlib.sha256(app).digest()
    page[60:92]=hashlib.sha256(compressed).digest()
    page[92:124]=hashlib.sha256(boot).digest()
    struct.pack_into('<2I',page,1016,zlib.crc32(page[:1016]),0x43554C54)
    return bytes(page)

def receipt(directory, binary_name):
    directory=Path(directory).resolve()
    data=json.loads((directory/'build-receipt.json').read_text(encoding='utf-8'))
    binary=(directory/binary_name).read_bytes()
    if data.get('linkExit')!=0 or data.get('layoutVersion') not in (2,3) or data.get('axfHexBinIdentical') is not True or data.get('notFlashable'):
        raise ValueError('缺少通过的v2原生构建回执')
    if data.get('binarySha256')!=sha(binary) or data.get('applicationBytes')!=len(binary):
        raise ValueError('制品与构建回执不一致')
    if 'doorClosedLevel' in data and (type(data['doorClosedLevel']) is not int or data['doorClosedLevel'] not in (0,1)):
        raise ValueError('构建回执中的门磁关门电平无效')
    return data,binary

def assemble(boot_directory,app_directory,backup_a,backup_b):
    boot_receipt,boot=receipt(boot_directory,'boot.bin')
    app_receipt,app=receipt(app_directory,'test-mqtt.bin')
    abi=(Path(boot_directory)/'shared.symdefs').read_bytes()
    if (boot_receipt.get('bootAbiSha256')!=sha(abi) or app_receipt.get('bootBinarySha256')!=sha(boot) or
        app_receipt.get('bootAbiSha256')!=sha(abi)):
        raise ValueError('应用共享ABI必须精确绑定同一Bootloader')
    if not 8<=len(boot)<=0x2000 or not 8<=len(app)<=(0x14000 if app_receipt.get('layoutVersion')==3 else 0x10000) or len(backup_a)!=FLASH_BYTES or backup_a!=backup_b:
        raise ValueError('容量或原128KB双备份不一致')
    boot_sp,boot_reset=struct.unpack_from('<2I',boot)
    if not 0x20000000<boot_sp<=0x20007FC0 or boot_sp&7 or not boot_reset&1 or not 0x08000000<=boot_reset&~1<0x08000000+len(boot):
        raise ValueError('Bootloader栈/复位向量越界')
    if not isinstance(app_receipt.get('staticRamBytes'),int) or not 0<app_receipt['staticRamBytes']<=32768:
        raise ValueError('应用静态RAM未通过容量核验')
    sp,reset=struct.unpack_from('<2I',app)
    if not 0x20000000<sp<=0x20007FC0 or sp&7 or not reset&1 or not 0x08002000<=reset&~1<0x08002000+len(app):
        raise ValueError('应用栈/复位向量不在v2允许范围')
    layout=app_receipt['layoutVersion']
    if layout!=boot_receipt['layoutVersion']: raise ValueError('Boot与应用布局不匹配')
    if layout==3 and not 8<=len(app)<=81920: raise ValueError('PC布局应用超过80KB')
    padded_boot=boot.ljust(8192,b'\xff'); compressed=encode(app) if layout==2 else b''
    if layout==2 and (len(compressed)>0xC800 or decode(compressed,len(app))!=app):
        raise ValueError('压缩缓存超过50KB或完整解码不一致')
    image=bytearray(b'\xff'*FLASH_BYTES)
    image[:8192]=padded_boot; image[0x2000:0x2000+len(app)]=app
    image[0x12000:0x12000+len(compressed)]=compressed
    image[0x1E800:0x1EC00]=metadata(app,compressed,padded_boot,layout)
    changes=[]
    for name,start,size in ORIGINAL_REGIONS:
        old=backup_a[start:start+size]; new=image[start:start+size]
        changes.append(dict(originalRegion=name,offset=start,bytes=size,
                            differentBytes=sum(a!=b for a,b in zip(old,new)),oldSha256=sha(old),newSha256=sha(new)))
    report=dict(contractVersion='jagonzn-jg-m01-native-review/v1',layoutVersion=layout,
                packageSha256=sha(image),originalBackupSha256=sha(backup_a),bootBytes=len(boot),
                applicationBytes=len(app),compressedBytes=len(compressed),bootPaddedSha256=sha(padded_boot),
                applicationSha256=sha(app),compressedSha256=sha(compressed),bootAbiSha256=sha(abi),
                staticRamBytes=app_receipt.get('staticRamBytes'),fullFeatureImplemented=False,
                requiresCompleteFeatureReview=True,requiresFreshDeviceBackups=True,flashAuthorized=False,
                flashExecuted=False,hardwareQualified=False,platformOtaCompatible=False,
                originalLayoutCompatible=False,changedOriginalRegions=changes,
                recovery='INSTALLING pauses on reboot; explicit same-image recovery authorization required',
                rollback='original full 128KB restore retained on PC; no independent A/B rollback',
                sourceAuthorization='integrity hashes only; no production signature/OTA install authority',
                bootBuildReceiptSha256=sha((Path(boot_directory)/'build-receipt.json').read_bytes()),
                appBuildReceiptSha256=sha((Path(app_directory)/'build-receipt.json').read_bytes()))
    if layout==3:
        report['pcOnlyRecovery']=True
        report['recovery']='Boot verifies installed app only; no on-chip cached recovery; PC/J-Link complete approved image required'
        report['reliabilityStorage']=dict(start=0x08016000,bytes=4096,archivePages=2,alarmOverflowPages=2)
    # 旧回执缺失极性保持未知，不补默认值；新构建的显式选择随审查包绑定。
    report['doorClosedLevel']=app_receipt.get('doorClosedLevel')
    if 'outboxReadFormats' in app_receipt:
        report['outboxCompatibility']=dict(readFormats=app_receipt['outboxReadFormats'],
            applicationSha256=sha(app),sourceSha256=app_receipt.get('outboxSchemaSourceSha256'),
            buildReceiptSha256=report['appBuildReceiptSha256'])
        from outbox_migration_review import declared_formats
        declared_formats(report,sha(app))
    report['producer']={'zlibVersion':zlib.ZLIB_RUNTIME_VERSION,'codecSha256':sha((Path(__file__).parent/'firmware_codec.py').read_bytes()),
                        'packagerSha256':sha(Path(__file__).read_bytes())}
    return bytes(image),compressed,report

def build(args):
    output=args.output.resolve(); sdk=Path(__file__).resolve().parents[1]
    if output.exists() or output.is_symlink(): raise ValueError('输出必须是新目录')
    if subprocess.run(['git','-C',str(sdk),'check-ignore','-q','--',str(output)]).returncode:
        raise ValueError('包含原配置和恢复备份的输出必须受Git忽略')
    original=args.original_a.read_bytes(); other=args.original_b.read_bytes()
    image,compressed,report=assemble(args.boot_package,args.app_package,original,other)
    output.mkdir(parents=True)
    restrict_directory(output)
    for name,data in (('native-review-128k.bin',image),('application.deflate',compressed),
                      ('original-restore-128k.bin',original),('original-records.bin',original[0xF800:0xFC00]),
                      ('original-configuration.bin',original[0xFC00:0x10000])):
        (output/name).write_bytes(data)
        if (output/name).read_bytes()!=data: raise ValueError('离线制品写后读回不一致')
    (output/'package-review.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    cache_note="PC/J-Link专用，无片内恢复缓存" if report["layoutVersion"]==3 else f'缓存 {report["compressedBytes"]}/51200'
    print(f'离线分区审查包已生成：Boot {report["bootBytes"]}/8192，应用 {report["applicationBytes"]}/{81920 if report["layoutVersion"]==3 else 65536}，{cache_note}；未烧录')

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('boot-package','app-package','original-a','original-b','output'):
        parser.add_argument('--'+name,type=Path,required=True)
    try: build(parser.parse_args())
    except (ValueError,OSError,KeyError,TypeError,struct.error) as error: parser.exit(2,str(error)+'\n')
