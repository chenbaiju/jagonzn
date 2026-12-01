"""离线固件raw-DEFLATE编码：8KB窗口，Bootloader流式解码。

压缩仅降低升级缓存占用；镜像SHA-256、来源授权与部署审查仍独立核验。
"""
import zlib

WINDOW_BITS=13
WINDOW=1<<WINDOW_BITS

def encode(data):
    compressor=zlib.compressobj(level=9,wbits=-WINDOW_BITS)
    return compressor.compress(bytes(data))+compressor.flush()

def decode(data,size):
    if not isinstance(size,int) or not 0<=size<=0x14000: raise ValueError("固件镜像大小越界")
    decompressor=zlib.decompressobj(wbits=-WINDOW_BITS)
    output=decompressor.decompress(bytes(data),size+1)
    if len(output)!=size or not decompressor.eof or decompressor.unused_data or decompressor.unconsumed_tail:
        raise ValueError("固件解码长度、终止或尾随数据不匹配")
    return output
