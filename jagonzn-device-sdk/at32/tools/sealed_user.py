"""JG-M01用户登记密文构造；调用方另以正常平台权限提交命令。

秘密只在本进程参数中处理，不写普通命令日志。requestId在平台commandId
产生前生成，设备分别持久去重两个身份；单独生成密文不授权任何物理动作。
"""
from datetime import datetime, timezone
import hashlib
import hmac
import os
import re
import uuid
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

def request_id(now_ms=None):
    now_ms=int(datetime.now(timezone.utc).timestamp()*1000) if now_ms is None else now_ms
    if not isinstance(now_ms,int) or not 1704067200000<=now_ms<=4102444799999: raise ValueError("登记时间无效")
    data=bytearray(os.urandom(16)); data[:6]=now_ms.to_bytes(6,"big")
    data[6]=(data[6]&15)|0x70; data[8]=(data[8]&63)|0x80
    return str(uuid.UUID(bytes=bytes(data)))

def seal(project_key,device_key,token,identity,command_key,payload,nonce=None):
    """payload为已按板端资格校验的22字节UART11用户计划，不自动填权限/期限。"""
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}",project_key) or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}",device_key):
        raise ValueError("设备身份格式无效")
    if not re.fullmatch(r"[0-9a-fA-F]{64}",token): raise ValueError("设备密钥格式无效")
    if not re.fullmatch(r"[0-9a-f]{8}-[0-9a-f]{4}-7[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}",identity): raise ValueError("requestId格式无效")
    types={"registerPasswordUser":1,"registerCardUser":2}
    if command_key not in types: raise ValueError("登记类型无效")
    payload=bytes(payload)
    if len(payload)!=22 or payload[2]!=types[command_key] or payload[0]>254 or payload[1]>1 or payload[7]>127:
        raise ValueError("用户计划格式无效")
    if payload[8]>=24 or payload[9]>=60 or payload[10]>=24 or payload[11]>=60: raise ValueError("周时段无效")
    if types[command_key]==1 and (payload[6] or int.from_bytes(payload[3:6],"big")>999999): raise ValueError("密码编码无效")
    if any(payload[12:]):
        try:
            dates=[datetime(2000+payload[i],payload[i+1],payload[i+2],payload[i+3],payload[i+4]) for i in (12,17)]
        except ValueError: raise ValueError("日期时段无效") from None
        if dates[0]>dates[1]: raise ValueError("日期时段倒置")
    nonce=os.urandom(12) if nonce is None else bytes(nonce)
    if len(nonce)!=12: raise ValueError("GCM nonce长度无效")
    domain=(b"Jagonzn/JG-M01/command/v1"+project_key.encode("ascii")+b"\0"+device_key.encode("ascii")+b"\0"+b"sealed-user-key/v1")
    key=hmac.new(token.encode("ascii"),domain,hashlib.sha256).digest()
    aad=b"Jagonzn/JG-M01/user/v1"+identity.encode("ascii")+command_key.encode("ascii")
    encrypted=AESGCM(key).encrypt(nonce,payload,aad)
    return {"requestId":identity,"sealed":(nonce+encrypted).hex()}
