"""经正常API证明整条来源后，显式通知原生候选耐久释放；不以PUBACK作证明。"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import uuid

def main():
    private=Path(__file__).resolve().parents[1]
    public=next(a/'jagonzn-device-sdk/at32' for a in private.parents if (a/'jagonzn-device-sdk/at32/src/jagonzn_client.c').is_file())
    sys.path[:0]=[str(public/'tools'),str(private/'tests')]
    from native_probe import Commander
    from native_runtime import profile,verify_runtime,confirm_source
    from outbox_proof import prove_source
    from private_output import restrict_directory
    from platform_uplink_cases import Api,linux_path
    parser=argparse.ArgumentParser(description=__doc__)
    for key in ('application','boot','host-output','session','identity','output','jlink'):
        parser.add_argument('--'+key,type=Path,required=True)
    parser.add_argument('--approved-app-sha',required=True); parser.add_argument('--probe-serial',type=int,required=True)
    parser.add_argument('--source-id',required=True); parser.add_argument('--sequence',type=int,required=True)
    parser.add_argument('--api-base',required=True); parser.add_argument('--confirm',action='store_true'); args=parser.parse_args()
    if not args.confirm or str(uuid.UUID(args.source_id))!=args.source_id or uuid.UUID(args.source_id).version!=7:
        raise ValueError('需要明确来源确认操作及UUID7')
    candidate=profile(args.application.resolve(),args.boot.resolve(),args.approved_app_sha)
    host=args.host_output.resolve(); executable=host/'outbox_manifest'
    receipt=json.loads((host/'host-receipt.json').read_text(encoding='utf-8'))
    if (not receipt.get('passed') or not receipt.get('pcSourceManifestPassed') or
        hashlib.sha256(executable.read_bytes()).hexdigest()!=receipt.get('pcManifestExecutableSha256')):
        raise ValueError('来源读取器不是已验证的实际C转换器')
    for path,digest in receipt['sourceSha256'].items():
        if hashlib.sha256(Path(path).read_bytes()).hexdigest()!=digest: raise ValueError('宿主源码绑定已改变，需重建')
    output=args.output.resolve()
    if output.exists() or subprocess.run(['git','check-ignore','-q','--',str(output)]).returncode:
        raise ValueError('来源证据必须放新的Git忽略目录')
    output.mkdir(parents=True); restrict_directory(output)
    identity=json.loads(args.identity.read_text(encoding='utf-8')); api=Api(args.session,args.api_base)
    probe=Commander(args.jlink,args.probe_serial,output)
    pages=output/'source-pages.bin'
    def manifest(data):
        pages.write_bytes(data)
        run=subprocess.run(['wsl','--exec',linux_path(executable),linux_path(pages)],capture_output=True,timeout=10)
        if run.returncode: raise ValueError('来源页无有效一致快照；不释放')
        return json.loads(run.stdout)
    try:
        verify_runtime(probe,candidate)
        first=probe.read(0x0801F000,2048); second=probe.read(0x0801F000,2048)
        if first!=second: raise ValueError('来源双快照不同；不释放')
        before=manifest(first)
        selected=[s for s in before['sources'] if s['sourceRecordId']==args.source_id]
        if len(selected)!=1: raise ValueError('指定来源不存在或有歧义')
        proof=prove_source(api,identity,selected[0])
        (output/'business-proof.json').write_text(json.dumps(proof,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
        result=confirm_source(probe,candidate,before['generation'],args.source_id,args.sequence)
        after=manifest(probe.read(0x0801F000,2048))
        expected={s['sourceRecordId'] for s in before['sources']}-{args.source_id}
        actual={s['sourceRecordId'] for s in after['sources']}
        if args.source_id in actual or not expected<=actual: raise ValueError('来源耐久读回不满足精确释放')
        result.update(hardwareExecuted=True,firmwareFlashWritten=True,passed=True,automaticRetry=False,
                      proof=proof,appSha256=candidate['appSha256'])
        (output/'confirmation-receipt.json').write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    finally: probe.close(); pages.unlink(missing_ok=True)
    print('指定来源的正常API业务证据及耐久释放读回完成；属性仅证明业务语义，不宣称属性messageId已公开验证')
if __name__=='__main__': main()
