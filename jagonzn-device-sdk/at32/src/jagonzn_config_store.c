/*
 * 文件实现概述：Jagonzn L3B 双页 Flash 乒乓原子提交存储引擎实现。
 *
 * 1024 字节单页物理格式（小端序）：
 *   [0..3]         (4B)   : 魔数 MAGIC = 0x31474643u（小端字节序 "CFG1"）
 *   [4..7]         (4B)   : 页格式版本 = 1
 *   [8..11]        (4B)   : 单调代际号 generation（首次提交为 1，每次递增 1，支持 32 位回绕比较）
 *   [12..15]       (4B)   : 载荷有效字节数 size（1..960）
 *   [16..47]       (32B)  : 绑定身份摘要 identity
 *   [48..48+n-1]   (n B)  : 上层载荷本体（如 836B 配置信封、944B 早期来源快照、108B 种子信封）
 *   [48+n..1015]   (余量) : 未用填充区，必须全部保持 Flash 擦除态 0xFF 且受 CRC32 覆盖
 *   [1016..1019]   (4B)   : IEEE 802.3 CRC-32（多项式 0xEDB88320，覆盖 [0..1015]）
 *   [1020..1023]   (4B)   : 原子提交标记 COMMIT = 0x54494D43u（小端字节序 "CMIT"）
 *
 * 原子提交与安全不变量：
 * - 两页交替写入（slot ^ 1），旧代际页在新页提交字完全落盘前始终保持完整；
 * - 写入采用两阶段提交：先擦写前 1020 字节 -> 32 字节分块回读逐字节核对 -> 最后写 4 字节 COMMIT -> 整页复验；
 * - 非空且无法识别的双页直接返回 -3 拒绝擦除，避免误破坏其他分区或隐藏损坏故障。
 */
#include "jagonzn_config_store.h"
#include <string.h>
/* 页头魔数 "CFG1"（0x31474643）与页尾原子提交标记 "CMIT"（0x54494D43）。 */
#define MAGIC 0x31474643u
#define COMMIT 0x54494D43u
/* 小端序 32 位无符号整数读取与写入辅助函数。 */
static uint32_t get(const unsigned char *p) { return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24; }
static void put(unsigned char *p,uint32_t n) { unsigned i; for(i=0;i<4;i++) p[i]=(unsigned char)(n>>(8*i)); }
/*
 * 计算 IEEE 802.3 标准 CRC-32（初值 0xFFFFFFFF，反射多项式 0xEDB88320，结果按位取反）。
 * 当启用 TL_NATIVE_V2_SHARED_ABI 时复用固件共享的 tl_upgrade_crc32 以节省 Flash 代码体积。
 */
static uint32_t crc(const unsigned char *p,size_t n) {
#ifdef TL_NATIVE_V2_SHARED_ABI
 extern uint32_t tl_upgrade_crc32(const unsigned char *,size_t);
 return tl_upgrade_crc32(p,n);
#else
 uint32_t c=0xffffffffu; unsigned j;
 while(n--) { c^=*p++; for(j=0;j<8;j++) c=(c>>1)^((0u-(c&1u))&0xedb88320u); }
 return ~c;
#endif
}
/* 检查两个地址区间 [a, a+na) 与 [b, b+nb) 是否重叠，防止身份/数据指针与页缓冲冲突。 */
static int overlap(const void *a,size_t na,const void *b,size_t nb) {
 uintptr_t x=(uintptr_t)a,y=(uintptr_t)b; return x>=y ? x-y<nb : y-x<na;
}
/* 检查双页存储端口及 read/erase/program 三个必需回调是否完整非空。 */
static int port(const tl_config_storage *s) { return s && s->read && s->erase && s->program; }
/* 有效页必须有版本、身份、完整载荷和最后提交字；尾部亦受CRC覆盖。
 * 额外强制校验载荷之后至 CRC 之前的填充区 [48+n .. 1015] 必须全部为 0xFF。 */
static int valid(const unsigned char *p,const unsigned char *id) {
 unsigned i,n=get(p+12);
 if(get(p)!=MAGIC || get(p+4)!=1 || !n || n>TL_CONFIG_PAYLOAD_MAX ||
    memcmp(p+16,id,32) || get(p+1020)!=COMMIT || get(p+1016)!=crc(p,1016)) return 0;
 for(i=48+n;i<1016;i++) if(p[i]!=0xff) return 0;
 return 1;
}
/*
 * 从双页端口读取并择优加载最新有效页：
 * 1. 依次读取槽位 0 与槽位 1，分别记录合法性 ok[i] 与代际号 generation[i]；
 * 2. 若两页均无效返回 0；若两页均有效，通过模 2^32 无符号差值 delta = gen[1] - gen[0] 判定新旧：
 *    delta == 0 或 delta == 0x80000000u 属于歧义代际冲突，返回 -2；delta < 0x80000000u 表示页 1 更新；
 * 3. 重新读取选中页并复验完整合法性，随后再二次读出 48 字节头部比对，防止选择窗口内发生并发篡改。
 */
int tl_config_load(const tl_config_storage *s,const unsigned char id[32],unsigned char p[1024],unsigned *slot) {
 unsigned char h[48]; uint32_t generation[2],delta; unsigned i; int ok[2];
 if(!port(s)||!id||!p||!slot||overlap(id,32,p,1024)) return -1;
 for(i=0;i<2;i++) {
  if(s->read(s->context,i,0,p,1024)) return -1;
  ok[i]=valid(p,id); generation[i]=get(p+8);
 }
 if(!ok[0]&&!ok[1]) return 0;
 i=ok[0]?0:1;
 if(ok[0]&&ok[1]) { delta=generation[1]-generation[0]; if(!delta||delta==0x80000000u) return -2; i=delta<0x80000000u?1:0; }
 if(s->read(s->context,i,0,p,1024)||!valid(p,id)) return -1;
 /* 二次检查头部，避免选择期间被并发改写；端口仍须提供独占访问。 */
 if(s->read(s->context,i,0,h,48)||memcmp(h,p,48)) return -1;
 *slot=i; return 1;
}
/*
 * 双页乒乓原子保存新载荷：
 * 1. 先调用 tl_config_load 探测当前有效页与代际；若返回 0（无有效页），逐字节确认两页均全为 0xFF，
 *    否则返回 -3 拒绝擦除未知非空数据；
 * 2. 确定新代际号（首次为 1，否则旧代际 + 1）与目标页（首次写页 0，否则写 slot ^ 1 保护旧页）；
 * 3. 在 scratch 缓冲区 p[1024] 中先填满 0xFF，再组装页头、载荷、CRC32 与提交字 COMMIT；
 * 4. 擦除目标页并先仅编程前 1020 字节（不含 COMMIT），再按 32 字节分块回读验证逐字节无误；
 * 5. 最后单独编程 [1020..1023] 提交字 COMMIT 完成原子提交，并整页回读通过 valid() 终验后返回 1。
 */
int tl_config_save(const tl_config_storage *s,const unsigned char id[32],const void *data,size_t n,unsigned char p[1024]) {
 unsigned slot=0,target; uint32_t generation; int result; unsigned i; unsigned char check[32];
 if(!port(s)||!id||!data||!p||!n||n>TL_CONFIG_PAYLOAD_MAX ||
    overlap(id,32,p,1024)||overlap(data,n,p,1024)) return -1;
 result=tl_config_load(s,id,p,&slot); if(result<0) return result;
 /* 非空却无法识别的存储不得当作首次配置自动擦除。 */
 if(!result) {
  for(i=0;i<2;i++) { unsigned j; if(s->read(s->context,i,0,p,1024)) return -1;
   for(j=0;j<1024;j++) if(p[j]!=0xff) return -3;
  }
 }
 generation=result?get(p+8)+1u:1u; target=result?(slot^1u):0u;
 memset(p,0xff,1024); put(p,MAGIC); put(p+4,1); put(p+8,generation); put(p+12,(uint32_t)n);
 memcpy(p+16,id,32); memcpy(p+48,data,n); put(p+1016,crc(p,1016)); put(p+1020,COMMIT);
 if(s->erase(s->context,target)||s->program(s->context,target,0,p,1020)) return -1;
 for(i=0;i<1020;i+=sizeof(check)) { size_t count=1020-i; if(count>sizeof(check)) count=sizeof(check);
  if(s->read(s->context,target,i,check,count)||memcmp(check,p+i,count)) return -1;
 }
 if(s->program(s->context,target,1020,p+1020,4)) return -1;
 if(s->read(s->context,target,0,p,1024)||!valid(p,id)) return -1;
 return 1;
}
