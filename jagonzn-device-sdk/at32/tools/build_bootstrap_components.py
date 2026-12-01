"""构建启动组件的ARM对象审查包；不链接完整固件、不连接探针、不烧录。"""
import argparse
import hashlib
import json
import subprocess
from pathlib import Path

NAMES = ('config_store','long_config','config_security','signed_time','bootstrap',
         'config_envelope','boot_config','entropy_state','time_http','config_flash',
         'boot_client','time_ch395','startup_session','early_store','early_import','slib_material','seed_store','seed_counter')

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--arm-bin',type=Path,required=True)
    parser.add_argument('--baseline-source',type=Path,required=True)
    parser.add_argument('--bearssl',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    sdk=Path(__file__).resolve().parents[1];root=sdk.parents[1]
    output=args.output.resolve();allowed=(root/'.private/at32-validation').resolve()
    if not output.is_relative_to(allowed) or output==allowed or output.exists():
        raise ValueError('输出须为本仓忽略验证区中的新目录，不覆盖既有审查证据')
    compiler=args.arm_bin.resolve()/'armcc.exe'
    if not compiler.is_file():raise ValueError('缺ARMCC编译器')
    baseline=args.baseline_source.resolve();vendor=args.bearssl.resolve()
    includes=[sdk/'src',vendor/'inc',baseline/'AT32F4xx/Libraries/CMSIS/CM4/DeviceSupport',
              baseline/'AT32F4xx/Libraries/CMSIS/CM4/CoreSupport',
              baseline/'AT32F4xx/Libraries/AT32F4xx_StdPeriph_Driver/inc',baseline/'GeneralFun/CH395/PUB']
    for folder in includes:
        if not folder.is_dir():raise ValueError('缺依赖目录: '+str(folder))
    output.mkdir();rows=[]
    try:
        for name in NAMES:
            source=sdk/'src'/('jagonzn_'+name+'.c');obj=output/(name+'.o')
            command=[str(compiler),'--cpu','Cortex-M4','--thumb','--c99','-O2','--split_sections',
                     '-DAT32F415CBT7','-DUSE_STDPERIPH_DRIVER',*['-I'+str(p) for p in includes],
                     '-c',str(source),'-o',str(obj)]
            result=subprocess.run(command,capture_output=True,timeout=60)
            (output/(name+'.log')).write_bytes(result.stdout+result.stderr)
            rows.append({'source':str(source),'sourceSha256':hashlib.sha256(source.read_bytes()).hexdigest(),
                         'exit':result.returncode,'objectSha256':hashlib.sha256(obj.read_bytes()).hexdigest() if obj.exists() else None})
            if result.returncode:raise RuntimeError('组件编译失败，见'+str(output/(name+'.log')))
    finally:
        inputs=[*list((sdk/'src').glob('*.h')), *list(vendor.joinpath('inc').glob('*.h'))]
        receipt={'passed':len(rows)==len(NAMES) and all(r['exit']==0 for r in rows),
                 'compilerSha256':hashlib.sha256(compiler.read_bytes()).hexdigest(),
                 'headersSha256':{str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in inputs},
                 'compile':rows,'fullFirmwareLinked':False,'hardwareWritten':False}
        (output/'proof.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2),encoding='utf-8')
    print('ARM组件编译通过：'+str(len(rows))+'，尚未链接完整固件')
if __name__=='__main__':main()
