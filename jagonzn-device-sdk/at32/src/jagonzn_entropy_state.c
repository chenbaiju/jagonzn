/*
 * 文件实现概述：Jagonzn L3B 基于 HMAC-SHA256 域分离的前向安全秘密熵状态演进实现。
 *
 * 密码学演进公式（给定当前 32 字节秘密种子 old 与 32 字节设备身份 id）：
 * - 下一代持久化种子：next     = HMAC-SHA256(key = old, msg = "TL-ENTROPY-NEXT-v1"   || id[32])
 * - 本次对外输出材料：material = HMAC-SHA256(key = old, msg = "TL-ENTROPY-OUTPUT-v1" || id[32])
 *
 * 核心安全不变量：
 * 1. 单向前向安全：由于 HMAC-SHA256 单向性，后续即便状态 next 泄露也无法逆推历史输出 material 或旧种子 old；
 * 2. 输出与状态正交隔离：即使单次输出 material 暴露，也无法由其推算出持久化状态 next；
 * 3. 先提交后输出（Commit-Before-Output）：必须先经 s->advance(old, next) 将新状态及硬件防重放计数落盘，
 *    成功后才将 material 拷贝至 output，从根源阻断掉电重放相同随机种子或 TLS/授时 Nonce；
 * 4. 零残留清理：所有中间密钥、HMAC 上下文与派生结果离开作用域前一律通过 volatile 擦除。
 */
#include "jagonzn_entropy_state.h"
#include "bearssl.h"
#include <stdint.h>
/* 安全内存擦除：通过 volatile 指针逐字节清零，防止编译器优化省略敏感数据销毁。 */
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
/* 校验 32 字节缓冲区是否非全零（拒绝全零身份或未初始化全零旧种子）。 */
static int present(const unsigned char *p){unsigned i,v=0;for(i=0;i<32;i++)v|=p[i];return v!=0;}
/*
 * 执行单次域分离 HMAC-SHA256 派生：output = HMAC-SHA256(key, domain[0..length-1] || id[0..31])。
 * 计算完成后立即擦除 BearSSL HMAC 密钥调度与哈希上下文。
 */
static void derive(const unsigned char key[32],const unsigned char id[32],const char *domain,size_t length,unsigned char output[32]){
 br_hmac_key_context k;br_hmac_context h;br_hmac_key_init(&k,&br_sha256_vtable,key,32);br_hmac_init(&h,&k,32);br_hmac_update(&h,domain,length);br_hmac_update(&h,id,32);br_hmac_out(&h,output);wipe(&h,sizeof(h));wipe(&k,sizeof(k));
}
/*
 * 推进秘密熵状态并输出 32 字节启动随机材料：
 * 1. 先检查 output 非空且与 id 无地址区间重叠，再将 output 与栈上临时缓冲全部清零；
 * 2. 验证存储端口、回调函数与非全零 id，并读取非全零旧种子 old；
 * 3. 分别用正交域标签派生 next（下一状态）与 material（本次输出）；
 * 4. 先调用 s->advance 原子推进底层状态；仅提交成功后才复制 material 到 output；
 * 5. 经 done 统一擦除 old、next、material 后返回。
 */
int tl_entropy_next(const tl_entropy_storage *s,const unsigned char id[32],unsigned char output[32]){
 unsigned char old[32],next[32],material[32];int result=-1;uintptr_t x,y;
 if(!output)return -1;
 if(id){x=(uintptr_t)id;y=(uintptr_t)output;if(x>=y?x-y<32:y-x<32)return -1;}
 wipe(output,32);wipe(old,32);wipe(next,32);wipe(material,32);
 if(!s||!s->read||!s->advance||!id||!present(id))goto done;
 if(s->read(s->context,old)||!present(old))goto done;
 derive(old,id,"TL-ENTROPY-NEXT-v1",18,next);derive(old,id,"TL-ENTROPY-OUTPUT-v1",20,material);
 if(s->advance(s->context,old,next))goto done;
 {unsigned i;for(i=0;i<32;i++)output[i]=material[i];}result=0;
 done:wipe(old,32);wipe(next,32);wipe(material,32);return result;
}
