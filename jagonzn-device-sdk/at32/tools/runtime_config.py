"""v2原生候选RAM置备编码；不连接探针、不写文件、不推断协议资格。"""
import ipaddress
import re
import struct

def _field(value):
    if not isinstance(value,str): raise ValueError('配置文本类型无效')
    data=value.encode('ascii')
    if not 1<=len(data)<=64 or b'\0' in data: raise ValueError('配置文本长度无效')
    return data

def config_blob(*,project_key,device_key,client_id,token,hostname,broker_ip,port,
                ca_dn,ca_point,utc_ms,entropy):
    ip=ipaddress.IPv4Address(broker_ip)
    if ip.is_unspecified or ip.is_multicast or ip.is_loopback or type(port) is not int or not 1<=port<=65535:
        raise ValueError('板端Broker地址或端口无效')
    if type(utc_ms) is not int or not 1704067200000<=utc_ms<=4102444799999:
        raise ValueError('可信毫秒UTC越界')
    if not re.fullmatch(r'[0-9a-fA-F]{64}',token): raise ValueError('设备凭据无效')
    for key in (project_key,device_key):
        if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]{0,63}',key): raise ValueError('设备身份无效')
    ca_dn,ca_point,entropy=bytes(ca_dn),bytes(ca_point),bytes(entropy)
    if not 1<=len(ca_dn)<=256 or len(ca_point)!=65 or ca_point[0]!=4 or len(entropy)!=32 or not any(entropy):
        raise ValueError('信任锚或随机种子无效')
    data=bytearray(700)
    struct.pack_into('<III4sHH',data,0,0,2,utc_ms//1000,ip.packed,port,len(ca_dn))
    for offset,value in ((20,hostname),(85,project_key),(150,device_key),(215,client_id),(280,token)):
        value=_field(value); data[offset:offset+len(value)]=value
    data[345:377]=entropy; data[377:377+len(ca_dn)]=ca_dn; data[633:698]=ca_point
    struct.pack_into('<H',data,698,utc_ms%1000)
    return bytes(data) # ready仍为0，调用方完成候选/身份/写后核验后最后置位。

def features_blob(*,model_version,utc_offset_minutes,verified_operations,delay_min,delay_max,
                  buzzer_values,voices,clock_uncertainty_ms,owned_pages=4):
    if not isinstance(model_version,str) or not re.fullmatch(r'(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)',model_version):
        raise ValueError('模型版本格式无效')
    if any(int(n)>65535 for n in model_version.split('.')): raise ValueError('模型版本分段越界')
    if any(type(n) is not int for n in (utc_offset_minutes,verified_operations,delay_min,delay_max,buzzer_values,clock_uncertainty_ms)):
        raise ValueError('显式运行资格必须为整数')
    if (not -720<=utc_offset_minutes<=840 or not 0<=clock_uncertainty_ms<=1000 or
        not 0<=verified_operations<1<<15 or
        (verified_operations&(1<<13) and not verified_operations&1) or
        not 0<=delay_min<=delay_max<=255 or not 0<=buzzer_values<=0xFFFFFFFF):
        raise ValueError('显式运行资格越界')
    if type(owned_pages) is not int or owned_pages not in (4,8): raise ValueError('独占页资格必须为4或8')
    data=bytearray(104); struct.pack_into('<III',data,0,0,1,0x544C5034 if owned_pages==4 else 0x544C5038)
    encoded=model_version.encode('ascii'); data[12:12+len(encoded)]=encoded
    struct.pack_into('<i4I',data,48,utc_offset_minutes,verified_operations,delay_min,delay_max,buzzer_values)
    for voice in voices:
        if type(voice) is not int or not 0<=voice<=255: raise ValueError('语音编号越界')
        data[68+voice//8]|=1<<(voice%8)
    struct.pack_into('<I',data,100,clock_uncertainty_ms)
    return bytes(data) # 资格ready最后独立置位，不能因编码成功自动授权物理功能。
