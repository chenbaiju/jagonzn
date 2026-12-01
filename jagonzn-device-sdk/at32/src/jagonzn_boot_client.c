/*
 * 文件实现概述：L3A 自主启动客户端 v2 配置装填实现（jagonzn_boot_client.h）。
 * 安全实现要点：
 *   1. 通过无符号地址差 overlaps() 阻止输入材料与输出 tl_test_config 发生内存重叠；
 *   2. 严控时间总不确定度与耗时上限：uncertainty < 1000ms 且 age=(now-at) < 1000-uncertainty，
 *      防止验签/取熵过程拖延导致校准时钟偏移超标；UTC 范围限定于 [2024-01-01, 2099-12-31]；
 *   3. 强制校验 token 为严格 64 字符十六进制并带 '\0' 结尾、32 字节熵非全零，以及长效配置内 P-256 公钥合法；
 *   4. 先在栈上局部结构 value 中完整构建，全部成功后再整块拷贝至 out 并立即用 volatile 擦除栈上含秘密的副本。
 */
#include "jagonzn_boot_client.h"
#include "jagonzn_config_security.h"
#include <string.h>

/* 使用 volatile 指针擦除栈上临时构造结构中的 token 与熵材料，避免编译器优化跳过清零。 */
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}

/* 检测两段内存区间 [a, a+na) 与 [b, b+nb) 是否存在任意字节重叠；返回非 0 表示重叠。 */
static int overlaps(const void *a,size_t na,const void *b,size_t nb){uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;return x>=y?x-y<nb:y-x<na;}

/*
 * 功能：校验认证配置、token、新鲜熵与授时新鲜度，组装 v2 版 tl_test_config 输出（ready 维持 0）。
 * 关键字段换算：
 *   - 补计耗时后的可信 UTC 毫秒：utc_now = utc + (uint32_t)(now - at)；
 *   - value.version = 2，拆分为整秒 value.utc = utc_now / 1000 与毫秒余数 value.utc_millis = utc_now % 1000；
 *   - 逐项复制服务器 IP/端口、CA DN/P-256 公钥、主机名/项目/设备/客户端标识、token 与 32 字节熵。
 */
int tl_boot_client_prepare(const tl_long_config *c,const char token[65],const unsigned char entropy[32],uint64_t utc,uint32_t at,uint32_t now,uint32_t uncertainty,tl_test_config *out){
 tl_test_config value;uint32_t age=(uint32_t)(now-at);unsigned i,bits=0;
 /* 步骤 1：空指针与输入/输出内存重叠检查。 */
 if(!c||!token||!entropy||!out||overlaps(c,sizeof(*c),out,sizeof(*out))||overlaps(token,65,out,sizeof(*out))||overlaps(entropy,32,out,sizeof(*out)))return -1;
 /* 步骤 2：校验总时间误差 < 1000ms、UTC 位于 [2024-01-01, 2099-12-31]、token 结尾符与长效配置 P-256 公钥合法性。 */
 if(uncertainty>=1000||age>=1000-uncertainty||utc<1704067200000ULL||utc>4102444799999ULL-age||token[64]||tl_long_config_validate(c,tl_config_p256_point))return -1;
 /* 步骤 3：校验 64 字符十六进制 token 与 32 字节非全零随机熵。 */
 for(i=0;i<64;i++){unsigned char ch=(unsigned char)token[i];if(!((ch>='0'&&ch<='9')||(ch>='a'&&ch<='f')||(ch>='A'&&ch<='F')))return -1;}
 for(i=0;i<32;i++)bits|=entropy[i];
 if(!bits)return -1;
 /* 步骤 4：在栈上装填 v2 配置（ready 保持 0），补计 age 毫秒耗时，原子拷贝输出后擦除栈副本。 */
 memset(&value,0,sizeof(value));utc+=age;value.version=2;value.utc=(uint32_t)(utc/1000);value.utc_millis=(uint16_t)(utc%1000);
 memcpy(value.ip,c->ip,4);value.port=c->port;value.dn_size=c->dn_size;
 memcpy(value.hostname,c->hostname,65);memcpy(value.project,c->project,65);memcpy(value.device,c->device,65);memcpy(value.client_id,c->client_id,65);memcpy(value.token,token,65);memcpy(value.entropy,entropy,32);memcpy(value.ca_dn,c->ca_dn,256);memcpy(value.ca_point,c->ca_point,65);
 memcpy(out,&value,sizeof(value));wipe(&value,sizeof(value));return 0;
}
