"""新分区Boot核心和流式DEFLATE宿主检查；无探针、无真实Flash。"""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import random
import subprocess
import zlib

def linux(path):
    p=path.resolve().as_posix(); return "/mnt/"+p[0].lower()+p[2:]
def main(args):
    private=Path(__file__).resolve().parents[1]; sdk=next(a/"jagonzn-device-sdk/at32" for a in private.parents if (a/"jagonzn-device-sdk/at32/src/jagonzn_upgrade.c").is_file())
    out=args.output.resolve(); vendor=args.bearssl.resolve()
    if out.exists(): raise ValueError("输出必须是新目录")
    if subprocess.run(["git","-C",str(sdk),"check-ignore","-q","--",str(out)]).returncode: raise ValueError("输出必须受Git忽略")
    out.mkdir(parents=True)
    paths=[sdk/"src/jagonzn_upgrade.c",sdk/"src/jagonzn_upgrade.h",sdk/"third_party/puff/puff_stream.c",sdk/"third_party/puff/puff_stream.h",private/"tests/upgrade_host.c",sdk/"tools/firmware_codec.py"]
    before={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
    exe=out/"upgrade_host"
    command=["wsl","--exec","gcc","-std=c99","-Wall","-Wextra","-Werror","-O1","-g","-fsanitize=address,undefined","-fno-omit-frame-pointer","-no-pie",
             "-I"+linux(sdk/"src"),"-I"+linux(sdk/"third_party/puff"),"-I"+linux(vendor/"inc"),linux(paths[0]),linux(paths[2]),linux(paths[4]),linux(vendor/"build/libbearssl.a"),"-o",linux(exe)]
    result=subprocess.run(command,capture_output=True); (out/"compile.log").write_bytes(result.stdout+result.stderr)
    if result.returncode: raise ValueError("升级核心编译失败")
    rng=random.Random(37); cases=[]
    def check(blob,size,expected,mode="inflate",log="case.log"):
        path=out/"input.deflate"; path.write_bytes(blob)
        p=subprocess.run(["wsl","--exec",linux(exe),mode,linux(path),str(size)],capture_output=True,timeout=60)
        text=p.stdout.decode("utf-8","replace"); (out/log).write_bytes(p.stdout+p.stderr)
        if p.returncode or (mode=="inflate" and (("result=0 " in text)!=expected)):
            raise ValueError("流式解码/Boot测试失败，见 "+log)
        return text
    for size in (0,1,2,7,8,255,1023,8191,8192,8193,16384,65536):
        for kind in ("zeros","pattern","random"):
            raw=b"\0"*size if kind=="zeros" else (b"ABCD01234567"*((size+11)//12))[:size] if kind=="pattern" else rng.randbytes(size)
            for strategy in (zlib.Z_DEFAULT_STRATEGY,zlib.Z_FIXED):
                c=zlib.compressobj(level=9,wbits=-13,strategy=strategy); data=c.compress(raw)+c.flush()
                if len(data)>0xC800: continue
                text=check(data,size,True)
                if hashlib.sha256(raw).hexdigest() not in text: raise ValueError("C/Python解码哈希不同")
                check(data+b"\0",size,False); check(data[:-1],size,False)
                cases.append(dict(size=size,kind=kind,strategy=strategy))
    for _ in range(100): check(rng.randbytes(rng.randrange(1,200)),1024,False)
    raw=bytearray((b"native-boot-fixture-"*60)[:768]); raw[:4]=(0x20004000).to_bytes(4,"little"); raw[4:8]=(0x08002009).to_bytes(4,"little")
    c=zlib.compressobj(level=9,wbits=-13); data=c.compress(raw)+c.flush()
    check(data,len(raw),True,"recover","recovery.log")
    if args.package:
        result=subprocess.run(["wsl","--exec",linux(exe),"package",linux(args.package)],capture_output=True,timeout=60)
        (out/"actual-package.log").write_bytes(result.stdout+result.stderr)
        if result.returncode: raise ValueError("实际整包与C Bootloader不一致")
    if before!={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}: raise ValueError("测试过程中源码改变")
    (out/"receipt.json").write_text(json.dumps(dict(passed=True,flashExecuted=False,hardwareExecuted=False,sourceSha256=before,validCases=len(cases),randomMalformedCases=100,
        recoveryByteCuts=len(raw)+2049,packageSha256=hashlib.sha256(args.package.read_bytes()).hexdigest() if args.package else None,
        scope="host Boot and decoder only; interrupted install pauses until explicit same-image authorization; no source authorization or hardware acceptance"),indent=2)+"\n")
    print("Boot/压缩宿主验证通过，未访问设备")
if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__); p.add_argument("--bearssl",type=Path,required=True); p.add_argument("--output",type=Path,required=True)
    p.add_argument("--package",type=Path)
    try: main(p.parse_args())
    except (ValueError,OSError,subprocess.SubprocessError) as error: p.exit(2,str(error)+"\n")
