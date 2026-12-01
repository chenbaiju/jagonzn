/*
 * 文件实现概述：Jagonzn L3B 配置安全校验与受保护凭据解析实现。
 *
 * 核心机制与安全不变量：
 * 1. P-256 曲线点验证（tl_config_p256_point）：
 *    借助 BearSSL 常数时间椭圆曲线实现 br_ec_p256_m31 执行标量乘 1 * P，利用其内部坐标域
 *    与曲线方程检查确认未压缩点在 secp256r1 上且非无穷远点，并核对乘积与原点逐字节一致。
 * 2. 凭据强绑定解析（tl_config_resolve_credential）：
 *    - 强制验证配置本身合法性（含双 P-256 点）与外部传入身份非全零；
 *    - 双向核对受保护记录中的 identity[32] 与 reference[65]（全 65 字节含尾零填充）均与配置一致；
 *    - 严格限定输出 token 为 64 位十六进制 ASCII 字符加结尾 NUL；
 *    - 严禁内存重叠，所有栈上临时秘密通过 volatile 逐字节清零防止编译器优化消除。
 */
#include "jagonzn_config_security.h"
#include "bearssl.h"
#include <string.h>
/* 通过 volatile 指针逐字节清零敏感内存，防止编译器死存储优化跳过擦除。 */
static void wipe(void *p,size_t n) { volatile unsigned char *v=p;while(n--)*v++=0; }
/*
 * 验证 65 字节未压缩 P-256 公钥点：
 * - 拒绝空指针及非 0x04（未压缩格式）前缀；
 * - 复制到局部缓冲区后调用 br_ec_p256_m31.mul 计算 1 * P，既校验坐标在有限域内且满足曲线方程，
 *   又确认规范编码与输入完全一致；返回前擦除栈上临时副本。
 */
int tl_config_p256_point(const unsigned char point[65]) {
 unsigned char copy[65];static const unsigned char one[1]={1};uint32_t ok;
 if(!point||point[0]!=4)return 0;
 memcpy(copy,point,65);
 ok=br_ec_p256_m31.mul(copy,65,one,1,BR_EC_secp256r1);
 ok=ok&&!memcmp(copy,point,65);wipe(copy,sizeof(copy));return (int)ok;
}
/* 检查两个字节区间 [a, a+na) 与 [b, b+nb) 是否存在地址重叠（无符号减法避免指针运算 UB）。 */
static int overlap(const void *a,size_t na,const void *b,size_t nb) {
 uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;return x>=y?x-y<nb:y-x<na;
}
/*
 * 解析并校验设备凭据令牌：
 * 1. 先检查输出指针非空且不与输入 c / id 重叠，随后立即擦除输出 token 与栈上临时 record；
 * 2. 校验配置 c 整体有效且 id 不为全零；
 * 3. 调用受保护存储回调 lookup 按 c->credential_ref 检索凭据记录；
 * 4. 校验 record.identity 与 id 一致、record.reference 与 c->credential_ref 全 65 字节一致、
 *    record.token[64] 为 NUL 且前 64 字节全为十六进制字符（0-9/a-f/A-F）；
 * 5. 全部通过后拷贝令牌至输出，统一在 done 处擦除栈上 record 后返回。
 */
int tl_config_resolve_credential(const tl_long_config *c,const unsigned char id[32],
                               tl_credential_lookup lookup,void *context,char token[65]) {
 tl_credential_record record;unsigned i,nonzero=0;int result=-1;
 if(!token)return -1;
 if((c&&overlap(c,sizeof(*c),token,65))||(id&&overlap(id,32,token,65)))return -1;
 wipe(token,65);memset(&record,0,sizeof(record));
 if(!c||!id||!lookup||tl_long_config_validate(c,tl_config_p256_point))goto done;
 for(i=0;i<32;i++)nonzero|=id[i];
 if(!nonzero)goto done;
 if(lookup(context,c->credential_ref,&record))goto done;
 if(memcmp(record.identity,id,32)||memcmp(record.reference,c->credential_ref,65)||record.token[64])goto done;
 for(i=0;i<64;i++) {
  unsigned char ch=(unsigned char)record.token[i];
  if(!((ch>='0'&&ch<='9')||(ch>='a'&&ch<='f')||(ch>='A'&&ch<='F')))goto done;
 }
 memcpy(token,record.token,65);result=0;
 done:wipe(&record,sizeof(record));return result;
}
