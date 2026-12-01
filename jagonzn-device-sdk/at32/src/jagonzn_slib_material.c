/*
 * 文件实现概述：Jagonzn L3B AT32F415 硬件读保护/sLib 寄存器只读门控与 288 字节根材料解析实现。
 *
 * AT32F415 硬件保护寄存器门控（真机实时读取，宿主机模式由 TL_SLIB_HOST 测试桩注入）：
 * - FLASH->UOB       bit 1 (uob & 2)    : FAP（Flash Access Protection / 读保护）必须生效；
 * - FLASH->SLIB_CDR0 bit 3 (status & 8) : SLIB_ENF（sLib 安全库保护状态位）必须置位；
 * - FLASH->SLIB_CDR1 位段划分           : start = [10:0] 必须为 115（0x0801CC00 指令区）、
 *                                         data  = [21:11] 必须为 116（0x0801D000 数据区）、
 *                                         end   = [31:22] 必须为 116（单页结束）；
 *   任意一项未激活或范围偏离即立即拒绝读取材料，防止在未上锁样板或错配分区上暴露根密钥。
 *
 * 288 字节 "TLSV" v2 根材料镜像精确布局（位于 TL_SLIB_DATA_BASE = 0x0801D000，多字节整数为小端序）：
 *   [0..3]     (4B)  : 魔数 "TLSV"（Jagonzn sLib Vault）
 *   [4]        (1B)  : 格式版本号 = 2
 *   [5]        (1B)  : 保留字节 = 0
 *   [6..7]     (2B)  : 镜像总长度 = 288（小端字节 32, 1，即 1 * 256 + 32 = 288）
 *   [8..39]    (32B) : credential.identity（不得全 0x00 或全 0xFF）
 *   [40..71]   (32B) : config_key（256 位配置主密钥，不得全 0x00 或全 0xFF）
 *   [72..103]  (32B) : initial_seed（256 位初始随机种子，不得全 0x00 或全 0xFF）
 *   [104..168] (65B) : credential.reference（以 "slot:" 开头，至少 1 字符，可见 ASCII 33..126，NUL 后全零）
 *   [169..233] (65B) : credential.token（64 字符十六进制 ASCII + 结尾 NUL）
 *   [234..249] (16B) : factory_nonce（16 字节产线随机 Nonce，不得全 0x00 或全 0xFF）
 *   [250..253] (4B)  : lock_utc_offset_minutes（有符号 int32，合法范围 -720..+840）
 *   [254..257] (4B)  : owned_pages（必须等于 0x544C5038u，ASCII "TLP8"）
 *   [258..261] (4B)  : clock_uncertainty_ms（无符号 uint32，合法范围 0..1000）
 *   [262..283] (22B) : 保留字节，必须全部为 0
 *   [284..287] (4B)  : IEEE 802.3 CRC-32（覆盖 [0..283]）
 */
#include "jagonzn_slib_material.h"
#include <string.h>
#ifdef TL_SLIB_HOST
/* 宿主机仿真测试桩：模拟芯片 UOB、SLIB_CDR0、SLIB_CDR1 硬件寄存器及 288 字节 sLib 数据区读出。 */
extern unsigned tl_slib_test_uob(void);
extern unsigned tl_slib_test_status(void);
extern unsigned tl_slib_test_range(void);
extern int tl_slib_test_read(unsigned char *,unsigned);
#else
#include "jagonzn_board_port.h"
#endif
/* 通过 volatile 指针逐字节擦除敏感栈内存，防止编译器优化省略。 */
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
/* 小端序 32 位无符号整数读取辅助函数（小端架构采用 memcpy 规避非对齐访问 UB）。 */
static unsigned get32(const unsigned char *p){
#if defined(__CC_ARM) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
 unsigned value;memcpy(&value,p,4);return value;
#else
 return (unsigned)p[0]|(unsigned)p[1]<<8|(unsigned)p[2]<<16|(unsigned)p[3]<<24;
#endif
}
/* 计算 IEEE 802.3 标准 CRC-32（多项式 0xEDB88320）；启用共享 ABI 时复用 tl_upgrade_crc32。 */
static unsigned crc(const unsigned char *p,unsigned n){
#ifdef TL_NATIVE_V2_SHARED_ABI
 extern uint32_t tl_upgrade_crc32(const unsigned char *,size_t);
 return tl_upgrade_crc32(p,n);
#else
 unsigned c=0xffffffffu,j;while(n--){c^=*p++;for(j=0;j<8;j++)c=(c>>1)^((0u-(c&1u))&0xedb88320u);}return ~c;
#endif
}
/* 校验定长秘密或身份字段既非全 0x00 也非全 0xFF（避免未置备清零态或 Flash 擦除态误通过）。 */
static int present(const unsigned char *p,unsigned n){unsigned z=0,f=255;while(n--){z|=*p;f&=*p++;}return z&&f!=255;}
/*
 * 内部统一只读门控与镜像解析实现（bound = 1 强制绑定预期 identity，bound = 0 允许冷启动无入参发现）：
 * 1. 先检查输出非空及与 identity 不重叠，再立即清零输出与栈上 288 字节镜像缓冲 p；
 * 2. 实时检查硬件 FAP（uob & 2）、sLib 激活位（status & 8）及精确页区间（start=115, data=116, end=116）；
 * 3. 从 TL_SLIB_DATA_BASE（或宿主机测试桩）读取 288 字节镜像；
 * 4. 逐项核验魔数 "TLSV"、版本 2、总长 288、身份有效/匹配、CRC-32、三组密钥材料非全 0/FF、
 *    "slot:" 槽名格式与尾零填充、64 位十六进制 token、时区/布局魔数/时钟不确定度范围及 22B 保留全零；
 * 5. 全部通过后赋值输出，经 done 始终擦除栈上 288 字节原始镜像缓冲 p。
 */
static int read_material(const unsigned char identity[32],tl_slib_material *out,unsigned bound){
 unsigned char p[288];unsigned uob,status,range,i,start,data,end;int result=-1;
 if(!out)return -1;
 /* 拒绝身份与输出重叠，避免先清除身份导致接受错误材料。 */
 if(identity){uintptr_t x=(uintptr_t)identity,y=(uintptr_t)out;if(x>=y?x-y<sizeof(*out):y-x<32)return -1;}
 wipe(out,sizeof(*out));memset(p,0,sizeof(p));if(bound&&(!identity||!present(identity,32)))return -1;
#ifdef TL_SLIB_HOST
 uob=tl_slib_test_uob();status=tl_slib_test_status();range=tl_slib_test_range();
#else
 uob=FLASH->UOB;status=FLASH->SLIB_CDR0;range=FLASH->SLIB_CDR1;
#endif
 start=range&0x7ff;data=range>>11&0x7ff;end=range>>22&0x3ff;
 if(!(uob&2)||!(status&8)||start!=115||data!=116||end!=116)goto done;
#ifdef TL_SLIB_HOST
 if(tl_slib_test_read(p,sizeof(p)))goto done;
#else
 memcpy(p,(const void *)TL_SLIB_DATA_BASE,sizeof(p));
#endif
 if(memcmp(p,"TLSV",4)||p[4]!=2||p[5]||p[6]!=32||p[7]!=1||(!present(p+8,32)||(identity&&memcmp(p+8,identity,32)))||get32(p+284)!=crc(p,284))goto done;
 if(!present(p+40,32)||!present(p+72,32)||!present(p+234,16)||memcmp(p+104,"slot:",5)||!p[109]||p[168]||p[233])goto done;
 {unsigned zero=0;for(i=104;i<169;i++){if(!p[i])zero=1;else if(zero||p[i]<33||p[i]>126)goto done;}}
 for(i=169;i<233;i++)if(!((p[i]>='0'&&p[i]<='9')||(p[i]>='a'&&p[i]<='f')||(p[i]>='A'&&p[i]<='F')))goto done;
 if((int32_t)get32(p+250)<-720||(int32_t)get32(p+250)>840||get32(p+254)!=0x544c5038u||get32(p+258)>1000)goto done;
 for(i=262;i<284;i++)if(p[i])goto done;
 memcpy(out->credential.identity,p+8,32);memcpy(out->config_key,p+40,32);memcpy(out->initial_seed,p+72,32);
 memcpy(out->credential.reference,p+104,65);memcpy(out->credential.token,p+169,65);memcpy(out->factory_nonce,p+234,16);out->lock_utc_offset_minutes=(int32_t)get32(p+250);out->owned_pages=get32(p+254);out->clock_uncertainty_ms=get32(p+258);result=0;
 done:wipe(p,sizeof(p));return result;
}

/*
 * 配置主密钥供应适配回调：
 * 检查输出非空与不重叠并先清零，核对上下文身份与入参 id 一致后读取完整材料，
 * 仅拷贝 32 字节 config_key 至 key，随后立即擦除栈上临时材料 value（隔离 initial_seed/token）。
 */
int tl_slib_config_key(void *context,const unsigned char id[32],unsigned char key[32]){
 tl_slib_context *c=context;tl_slib_material value;int result=-1;
 if(!key)return -1;
 if(id){uintptr_t x=(uintptr_t)id,y=(uintptr_t)key;if(x>=y?x-y<32:y-x<32)return -1;}
 wipe(key,32);memset(&value,0,sizeof(value));
 if(c&&id&&!memcmp(c->identity,id,32)&&!tl_slib_material_read(id,&value)){memcpy(key,value.config_key,32);result=0;}
 wipe(&value,sizeof(value));return result;
}
/*
 * 受保护凭据检索适配回调：
 * 先清零输出并校验 reference 在 65 字节内有 NUL 终止符，随后按上下文绑定身份读取 sLib 材料，
 * 确认 reference 与镜像中 credential.reference 完全一致后输出凭据并立即擦除临时材料 value。
 */
int tl_slib_credential(void *context,const char *reference,tl_credential_record *out){
 tl_slib_context *c=context;tl_slib_material value;int result=-1;
 if(!out)return -1;
 wipe(out,sizeof(*out));memset(&value,0,sizeof(value));
 if(c&&reference&&memchr(reference,0,65)&&!tl_slib_material_read(c->identity,&value)&&!strcmp(reference,value.credential.reference)){
  *out=value.credential;result=0;
 }
 wipe(&value,sizeof(value));return result;
}

/* 公开绑定身份读取入口（bound = 1）与冷启动发现入口（bound = 0）。 */
int tl_slib_material_read(const unsigned char id[32],tl_slib_material *out){return read_material(id,out,1);}
int tl_slib_material_load(tl_slib_material *out){return read_material(0,out,0);}
