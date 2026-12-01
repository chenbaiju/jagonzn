"""构建新分区开发Bootloader及固定共享ABI；不连接、复位或烧录设备。"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import xml.etree.ElementTree as ET
from artifact_compare import elf_load_image
from baseline import hex_image

def digest(path): return hashlib.sha256(path.read_bytes()).hexdigest()
def run(args): return subprocess.run([str(a) for a in args],capture_output=True)
def build(args):
    project=args.reference_project.resolve(); vendor=args.bearssl.resolve(); compiler=args.arm_bin.resolve(); output=args.output.resolve()
    private_sdk=Path(__file__).resolve().parents[1]
    sdk=next((a/"jagonzn-device-sdk/at32" for a in private_sdk.parents
              if (a/"jagonzn-device-sdk/at32/src/jagonzn_boot_main.c").is_file()),private_sdk)
    if output.exists() or output.is_symlink(): raise ValueError("输出必须是新目录")
    if run(["git","-C",sdk,"check-ignore","-q","--",output]).returncode: raise ValueError("输出必须受Git忽略")
    version=run([compiler/"armcc.exe","--vsn"])
    if version.returncode or b"ARM Compiler 5.06 update 6 (build 750)" not in version.stdout+version.stderr: raise ValueError("编译器版本不匹配")
    lock=json.loads((sdk/"dependencies.lock.json").read_text(encoding="utf-8"))
    if run(["git","-C",vendor,"rev-parse","HEAD"]).stdout.decode().strip()!=lock["bearssl"]["commit"] or run(["git","-C",vendor,"diff","--quiet","HEAD","--","src","inc"]).returncode:
        raise ValueError("BearSSL源码未固定")
    target=next(t for t in ET.parse(project/"ZN-DM08-IV.uvprojx").findall(".//Target") if t.findtext("TargetName")=="RCU_bootloader_256K")
    inputs={row.findtext("FileName"):(project/row.findtext("FilePath").replace("\\","/")).resolve()
            for row in target.findall(".//File") if row.findtext("FilePath")}
    chip=project.parents[1]/"Libraries"; puff=sdk/"third_party/puff"
    sources=[sdk/"src/jagonzn_boot_main.c",sdk/"src/jagonzn_upgrade.c",puff/"puff_stream.c",
             sdk/"src/jagonzn_lock_control.c",sdk/"src/jagonzn_lock_journal.c",sdk/"src/jagonzn_lock_uart.c",
             sdk/"src/jagonzn_format.c",
             vendor/"src/hash/sha2small.c",vendor/"src/codec/enc32be.c",vendor/"src/codec/dec32be.c"]
    sources += [inputs[n] for n in ("system_at32f4xx.c","at32f4xx_flash.c","at32f4xx_iwdg.c","at32f4xx_rcc.c")]
    startup=inputs["startup_at32f415cbt7.s"]
    headers=list((sdk/"src").glob("*.h"))+list(puff.glob("*.h"))+list(vendor.rglob("*.h"))+list(chip.rglob("*.h"))
    before={str(p):digest(p) for p in sources+headers+[startup]}
    output.mkdir(parents=True); (output/"objects").mkdir()
    flags=["--cpu","Cortex-M4","--thumb","--c99","-O3","-Ospace","--split_sections",
           "-DTL_NATIVE_V2_SHARED_ABI","-DTL_BOOT_SHARED_VALIDATORS",
           "-DAT32F415CBT7","-DUSE_STDPERIPH_DRIVER","-DAT_START_F415_V1_0",
           *["-I"+str(p) for p in (sdk/"src",puff,vendor/"inc",vendor/"src",chip,
             chip/"AT32F4xx_StdPeriph_Driver/inc",chip/"CMSIS/CM4/DeviceSupport",chip/"CMSIS/CM4/CoreSupport")]]
    if getattr(args,"pc_only_layout3",False): flags.append("-DTL_NATIVE_PC_ONLY_LAYOUT3")
    if getattr(args,"pc_only_layout4",False): flags.append("-DTL_NATIVE_PC_ONLY_LAYOUT4")
    receipt={"flashExecuted":False,"hardwareQualified":False,"fullFeatureImplemented":False,
             "layoutVersion":4 if getattr(args,"pc_only_layout4",False) else 3 if getattr(args,"pc_only_layout3",False) else 2,
             "notFlashable":bool(getattr(args,"pc_only_layout4",False)),"requiresPackageReview":True,"sourceSha256":before,"compile":[]}
    objects=[]
    for source in sources:
        obj=output/"objects"/(source.stem+".o"); result=run([compiler/"armcc.exe",*flags,"-c",source,"-o",obj])
        (output/"objects"/(source.stem+".log")).write_bytes(result.stdout+result.stderr)
        receipt["compile"].append({"source":str(source),"exit":result.returncode}); objects.append(obj)
        if result.returncode: raise ValueError("Boot编译失败："+source.name)
    text=startup.read_text(); text,count=re.subn(r"(Stack_Size\s+EQU\s+)0x[0-9A-Fa-f]+",r"\g<1>0x00001800",text)
    if count!=1: raise ValueError("启动栈声明不唯一")
    (output/"boot-startup.s").write_text(text)
    result=run([compiler/"armasm.exe","--cpu","Cortex-M4","--pd","__MICROLIB SETA 1",output/"boot-startup.s","-o",output/"objects/startup.o"])
    (output/"objects/startup.log").write_bytes(result.stdout+result.stderr)
    if result.returncode: raise ValueError("Boot启动向量编译失败")
    objects.append(output/"objects/startup.o")
    (output/"boot.sct").write_text('''LR_BOOT 0x08000000 0x00002000 {
 ER_BOOT 0x08000000 0x00002000 { *.o(RESET,+First) *(InRoot$$Sections) .ANY(+RO) }
 RW_BOOT 0x20000000 0x00007FC0 { .ANY(+RW +ZI) }
}
''')
    # BearSSL256的update/state/set_state在头文件中别名到224的同一实现；只导出实际符号。
    exports=("br_sha256_vtable","br_sha224_vtable","br_sha224_init","br_sha224_out","br_sha256_init","br_sha224_update","br_sha256_out","br_sha224_state","br_sha224_set_state",
             "FLASH_Unlock","FLASH_Lock","FLASH_ErasePage","FLASH_ProgramHalfWord","tl_upgrade_crc32","tl_upgrade_open","tl_upgrade_stage","tl_upgrade_arm",
             "tl_lock_control_legacy_remote","tl_lock_journal_page_valid")
    result=run([compiler/"armlink.exe",*objects,"--cpu=Cortex-M4","--fpu=SoftVFP","--library_type=microlib","--strict",
                "--scatter",output/"boot.sct","--map","--symbols","--info=sizes,totals,unused","--summary_stderr",
                "--undefined=tl_upgrade_stage","--undefined=tl_upgrade_arm",
                "--undefined=tl_lock_control_legacy_remote","--undefined=tl_lock_journal_page_valid",
                "--symdefs="+str(output/"all.symdefs"),"--list",output/"boot.map","-o",output/"boot.axf"])
    (output/"link.log").write_bytes(result.stdout+result.stderr); receipt["linkExit"]=result.returncode
    (output/"build-receipt.json").write_text(json.dumps(receipt,indent=2)+"\n")
    if result.returncode: raise ValueError("Boot链接失败，见link.log")
    for kind,option in (("bin","--bin"),("hex","--i32")):
        if run([compiler/"fromelf.exe",option,"--output",output/("boot."+kind),output/"boot.axf"]).returncode: raise ValueError("Boot制品转换失败")
    image=(output/"boot.bin").read_bytes(); region={"start":0x08000000,"size":8192,"endExclusive":0x08002000}
    axf,details=elf_load_image((output/"boot.axf").read_bytes(),region)
    if image!=axf or image!=hex_image(output/"boot.hex",region) or len(image)>8192: raise ValueError("Boot AXF/HEX/BIN或容量不一致")
    all_symbols=(output/"all.symdefs").read_text()
    lines=[]
    for name in exports:
        match=re.search(r"^(0x[0-9a-fA-F]+ [TD] "+name+r")\s*$",all_symbols,re.M)
        if not match or not 0x08000000<=int(match[1].split()[0],16)<0x08002000: raise ValueError("共享ABI不在Boot只读区："+name)
        lines.append(match[1])
    (output/"shared.symdefs").write_text("#<SYMDEFS># Jagonzn native v2 pinned boot ABI\n"+"\n".join(lines)+"\n")
    symbols=(output/"shared.symdefs").read_text()
    if not symbols.startswith("#<SYMDEFS>#") or any(not re.search(r"\b"+n+r"\s*$",symbols,re.M) for n in exports): raise ValueError("共享ABI导出缺失")
    if before!={str(p):digest(p) for p in sources+headers+[startup]}: raise ValueError("Boot构建过程中源码改变")
    receipt.update(applicationBytes=len(image),binarySha256=digest(output/"boot.bin"),bootAbiSha256=digest(output/"shared.symdefs"),
                   axfHexBinIdentical=True,stackIncludedBytes=6144,axf=details)
    (output/"build-receipt.json").write_text(json.dumps(receipt,indent=2)+"\n")
    print(f"Boot开发构建通过：{len(image)}/8192，未烧录；共享ABI与该制品绑定")
if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ("reference-project","bearssl","arm-bin","output"): parser.add_argument("--"+name,type=Path,required=True)
    layouts=parser.add_mutually_exclusive_group()
    layouts.add_argument("--pc-only-layout3",action="store_true",help="PC/J-Link恢复布局；无片内压缩安装缓存")
    layouts.add_argument("--pc-only-layout4",action="store_true",help="实验布局4：仅构建与验证，打包及迁移未接通，不可烧录")
    try: build(parser.parse_args())
    except (ValueError,OSError,StopIteration,ET.ParseError) as error: parser.exit(2,str(error)+"\n")
