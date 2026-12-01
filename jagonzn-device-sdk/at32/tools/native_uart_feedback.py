"""只读采集UART接收环并识别所有命令帧；诊断不推断动作成功、不发送串口。"""
import hashlib
import json
from pathlib import Path
import re
import struct
import time

MAX_BYTES = 65536

def ring_delta(previous, head, ring):
    if len(ring)!=256 or any(type(v) is not int or not 0<=v<256 for v in (previous,head)):
        raise ValueError('接收环范围无效')
    return bytes(ring[(previous+i)&255] for i in range((head-previous)&255))

def feedback(data):
    if not isinstance(data,bytes) or len(data)>MAX_BYTES: raise ValueError('接收数据超过有界输入')
    cursor=0; heartbeats=0; invalid=0; partial=False; frames=[]; dropped=0
    while cursor<len(data):
        start=data.find(b'\x55\xaa',cursor)
        if start<0: break
        if len(data)-start<6: partial=True;break
        direction,command=data[start+2:start+4];length=int.from_bytes(data[start+4:start+6],'little')
        if length>280:invalid+=1;cursor=start+1;continue
        end=start+length+7
        if end>len(data):partial=True;break
        valid=(sum(data[start:end-1])&255)==data[end-1]
        if not valid: invalid+=1
        if valid and direction==1 and command==1 and length==22:heartbeats+=1
        else:
            row=dict(offset=start,direction=direction,command=command,length=length,checksumValid=valid)
            # 仅保留已知回复的单字节结果，不输出任意负载、密码或卡号。
            if valid and direction==1 and command in (0xA2,9,10) and length==1:row['replyByte']=data[start+6]
            if len(frames)<64:frames.append(row)
            else:dropped+=1
        cursor=end
    return dict(captureBytes=len(data),sha256=hashlib.sha256(data).hexdigest(),heartbeatFrames=heartbeats,
                feedbackFrames=frames,observationsDropped=dropped,invalidFrames=invalid,partialFrame=partial,
                containsRawPayload=False,automaticSuccessInferred=False)

def map_symbols(text):
    result={}
    for name,size in [('lock_head',4),('lock_rx',256),('tl_port_uart_overruns',8)]:
        m=re.search(r'^\s*'+name+r'\s+(0x[0-9a-fA-F]+)\s+Data\s+(\d+)\b',text,re.M)
        if not m or int(m[2])!=size:raise ValueError('候选符号尺寸不匹配：'+name)
        address=int(m[1],16)
        if address&3 or not 0x20000000<=address or address+size>0x20007fc0:raise ValueError('候选符号超出RAM')
        result[name]=address
    return result

def capture(probe,symbols,directory,seconds=15,ready=None,clock=time.monotonic,pause=time.sleep):
    if type(seconds) is not int or not 1<=seconds<=60:raise ValueError('采集窗口限1至60秒')
    directory=Path(directory)
    if not directory.is_dir() or any((directory/n).exists() for n in ('uart.bin','samples.jsonl','feedback.json')):
        raise ValueError('需要新鲜、独立的采集目录')
    start=clock();previous=start;cursor=probe.read32(symbols['lock_head']);data=bytearray();samples=0;skipped=0;max_gap=0;initial_overruns=None;last_overruns=None;error=None
    try:
        if ready:ready()
        with (directory/'uart.bin').open('xb') as raw,(directory/'samples.jsonl').open('x',encoding='utf-8') as log:
            while clock()-start<seconds:
                now=clock();head=probe.read32(symbols['lock_head']);ring=probe.read(symbols['lock_rx'],256);again=probe.read32(symbols['lock_head']);overruns=list(struct.unpack('<2I',probe.read(symbols['tl_port_uart_overruns'],8)))
                if initial_overruns is None:initial_overruns=overruns
                last_overruns=overruns;stable=head==again;gap=now-previous;max_gap=max(max_gap,gap);chunk=b''
                if stable:
                    chunk=ring_delta(cursor,head,ring)
                    if len(data)+len(chunk)>MAX_BYTES:raise ValueError('采集达到64KB上限，停止')
                    data.extend(chunk);raw.write(chunk);raw.flush();cursor=head
                else:skipped+=1
                log.write(json.dumps(dict(elapsedSeconds=now-start,hostReadAtMs=time.time_ns()//1000000,head=head,stable=stable,bytes=len(chunk),overruns=overruns))+'\n');log.flush();samples+=1;previous=now;pause(.08)
    except BaseException as exc:
        error=type(exc).__name__;raise
    finally:
        report=feedback(bytes(data));report.update(samples=samples,unstableSnapshots=skipped,maximumSampleGapSeconds=max_gap,overrunsBefore=initial_overruns,overrunsAfter=last_overruns,errorClass=error,
            flashWritten=False,ramWritten=False,resetExecuted=False,uartCommandsSent=False,
            captureCompletenessProven=False,fullRingWrapCannotBeExcluded=True,timestampScope='host_snapshot_window_not_uart_edge')
        (directory/'feedback.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    return report
