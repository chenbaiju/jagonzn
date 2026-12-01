/*
 * 文件实现概述：Jagonzn L3B 加密随机种子存储与防重放/掉电前向恢复实现。
 *
 * 密钥域分离与 108 字节 "TLSS" 种子信封布局（AES-256-GCM，多字节整数均为小端序）：
 * - 种子信封加密密钥：crypt_key = HMAC-SHA256(key = m->config_key,
 *                                             msg = "TL-SEED-ENVELOPE-v1" || m->credential.identity)
 * - 信封二进制布局（总计 108 字节，注：字面量 "\154" 八进制 = 108 十进制 = 0x6C）：
 *     [0..3]    (4B)  : 魔数 "TLSS"（Jagonzn Seed Store）
 *     [4]       (1B)  : 版本号 = 1
 *     [5]       (1B)  : 保留字节 = 0
 *     [6..7]    (2B)  : 信封总长 = 108（小端 0x6C, 0x00）
 *     [8..39]   (32B) : 绑定设备身份摘要 identity
 *     [40..43]  (4B)  : 密文对应种子序号 stored / seq（与硬件单调计数器对齐）
 *     [44..47]  (4B)  : 保留高 32 位序号 = 0
 *     [48..59]  (12B) : AES-256-GCM 唯一 Nonce = factory_nonce[0..3](4B) || seq(4B LE) || 0(4B)
 *     [60..91]  (32B) : 32 字节秘密种子的 AES-256-GCM 密文
 *     [92..107] (16B) : AES-256-GCM 认证标签（覆盖 [0..59] 全部 60B AAD 与 [60..91] 密文）
 *
 * 抗重放与掉电自愈安全不变量：
 * 1. 先烧计数再写密文（advance_seed）：先比对 old 与验证 next 符合单向演进公式，然后不可逆执行
 *    counter.burn(seq) 消费序号，再以新序号 after = seq + 1 生成唯一 Nonce 密封新信封并原子提交双页；
 * 2. 有限前向追赶（load）：若烧写计数器后在写盘前掉电，会出现 stored < count；只要满足
 *    0 <= count - stored <= 8，解封旧密文后按 HMAC-SHA256("TL-ENTROPY-NEXT-v1" || identity)
 *    前向迭代 count - stored 步即可精确恢复真实当前种子；若 stored > count（疑似回滚）或差值 > 8 则拒绝；
 * 3. 零残留清理：所有敏感材料、密钥、中间种子及结构体工作缓冲均在返回前通过 volatile 擦除。
 */
#include "jagonzn_seed_store.h"
#include "bearssl.h"
#include <string.h>
/* 通过 volatile 指针逐字节清零敏感内存，防止编译器死存储优化跳过擦除。 */
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
/* 小端序 32 位无符号整数读写辅助函数。 */
static uint32_t get32(const unsigned char *p){
#if defined(__CC_ARM) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
 uint32_t value;memcpy(&value,p,4);return value;
#else
 return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
#endif
}
static void put32(unsigned char *p,uint32_t v){unsigned i;for(i=0;i<4;i++)p[i]=(unsigned char)(v>>(8*i));}
/* 计算域分离 HMAC-SHA256(key, domain || id[32])，并在输出后立即擦除栈上 HMAC 密钥与上下文。 */
static void hmac(const unsigned char key[32],const char *domain,const unsigned char id[32],unsigned char out[32]){
 br_hmac_key_context k;br_hmac_context h;br_hmac_key_init(&k,&br_sha256_vtable,key,32);br_hmac_init(&h,&k,32);br_hmac_update(&h,domain,strlen(domain));br_hmac_update(&h,id,32);br_hmac_out(&h,out);wipe(&k,sizeof(k));wipe(&h,sizeof(h));
}
/* 从 sLib 配置主密钥域分离派生种子信封专属加密密钥（标签 "TL-SEED-ENVELOPE-v1"）。 */
static void crypt_key(const tl_slib_material *m,unsigned char key[32]){hmac(m->config_key,"TL-SEED-ENVELOPE-v1",m->credential.identity,key);}
/*
 * 使用 AES-256-GCM 将指定序号 seq 的 32 字节种子封装为 108 字节 "TLSS" 信封：
 * - Nonce 由产线 factory_nonce[0..3] 与小端 32 位 seq 及 4 字节零拼接组成，依靠硬件单调递增的 seq 保证全局唯一；
 * - 头部全部 60 字节（含魔数、版本、长度、身份、序号与 Nonce）均注入 AAD 参与认证；
 * - 结束后擦除派生密钥、AES 轮密钥与 GCM 上下文。
 */
static int seal(const tl_slib_material *m,const unsigned char seed[32],uint32_t seq,unsigned char out[108]){
 unsigned char key[32];br_aes_ct_ctr_keys aes;br_gcm_context gcm;unsigned i;
 memset(out,0,108);memcpy(out,"TLSS\1\0\154\0",8);memcpy(out+8,m->credential.identity,32);put32(out+40,seq);
 memcpy(out+48,m->factory_nonce,4);for(i=0;i<4;i++)out[52+i]=(unsigned char)(seq>>(8*i));
 memcpy(out+60,seed,32);crypt_key(m,key);br_aes_ct_ctr_init(&aes,key,32);br_gcm_init(&gcm,&aes.vtable,br_ghash_ctmul32);br_gcm_reset(&gcm,out+48,12);
 br_gcm_aad_inject(&gcm,out,60);br_gcm_flip(&gcm);br_gcm_run(&gcm,1,out+60,32);br_gcm_get_tag(&gcm,out+92);
 wipe(key,32);wipe(&aes,sizeof(aes));wipe(&gcm,sizeof(gcm));return 0;
}
/* 显式安装辅助：校验 initial_seed 非全零后，封装序号 seq = 0 的 108 字节初始加密种子信封。 */
int tl_seed_initial(const tl_slib_material *m,unsigned char out[108]){unsigned i,bits=0;if(!m||!out)return -1;for(i=0;i<32;i++)bits|=m->initial_seed[i];if(!bits)return -1;return seal(m,m->initial_seed,0,out);}
/*
 * 读取、验证并按需前向追赶恢复当前最新秘密种子：
 * 1. 实时通过 tl_slib_material_read 核验芯片硬件保护并读出根材料，同时从双页存储加载 108B 信封并读取硬件计数 count；
 * 2. 校验信封头 "TLSS" v1 108B、身份一致、高 32 位保留序号为 0、Nonce 前缀匹配 m->factory_nonce[0..3]、
 *    Nonce 内嵌序号与 stored 一致且满足 stored <= count 且 count - stored <= 8；
 * 3. 派生信封密钥执行 AES-256-GCM 解密并校验 16 字节认证标签；
 * 4. 若 count > stored（说明上次烧写计数器后、写盘前掉电），迭代执行 count - stored 次
 *    HMAC-SHA256("TL-ENTROPY-NEXT-v1" || identity) 追赶至与硬件计数器 count 精确同步的种子；
 * 5. 失败时擦除输出 seed，始终擦除密钥、中间缓冲与密码上下文（调用方负责擦除输出 m）。
 */
static int load(tl_seed_store *s,tl_slib_material *m,unsigned char seed[32],uint32_t *seq){
 unsigned slot,i;uint32_t stored,count;unsigned char key[32],next[32];br_aes_ct_ctr_keys aes;br_gcm_context gcm;int result=-1;
 memset(m,0,sizeof(*m));wipe(seed,32);
 if(tl_slib_material_read(s->identity,m)||tl_config_load(&s->storage,s->identity,s->page,&slot)!=1||get32(s->page+12)!=108||s->counter.read(s->counter.context,&count))goto done;
 memcpy(s->envelope,s->page+48,108);
 if(memcmp(s->envelope,"TLSS\1\0\154\0",8)||memcmp(s->envelope+8,s->identity,32)||get32(s->envelope+44))goto done;
 stored=get32(s->envelope+40);if(stored>count||count-stored>8||get32(s->envelope+52)!=stored||get32(s->envelope+56)||memcmp(s->envelope+48,m->factory_nonce,4))goto done;
 memcpy(seed,s->envelope+60,32);crypt_key(m,key);br_aes_ct_ctr_init(&aes,key,32);br_gcm_init(&gcm,&aes.vtable,br_ghash_ctmul32);br_gcm_reset(&gcm,s->envelope+48,12);
 br_gcm_aad_inject(&gcm,s->envelope,60);br_gcm_flip(&gcm);br_gcm_run(&gcm,0,seed,32);
 if(!br_gcm_check_tag(&gcm,s->envelope+92))goto done;
 for(i=stored;i<count;i++){hmac(seed,"TL-ENTROPY-NEXT-v1",s->identity,next);memcpy(seed,next,32);}*seq=count;result=0;
 done:if(result)wipe(seed,32);wipe(key,32);wipe(next,32);wipe(&aes,sizeof(aes));wipe(&gcm,sizeof(gcm));return result;
}
/* tl_entropy_storage.read 回调实现：加载当前有效种子后立即擦除临时 sLib 材料 m。 */
static int read_seed(void *p,unsigned char seed[32]){tl_seed_store *s=p;tl_slib_material m;uint32_t seq;int result=load(s,&m,seed,&seq);wipe(&m,sizeof(m));return result;}
/*
 * tl_entropy_storage.advance 回调实现（比较旧值 + 不可逆烧写计数 + 加密落盘）：
 * 1. 调用 load 取得当前真实种子 actual 与序号 seq，确认 actual == old 且 seq 未达 UINT32_MAX；
 * 2. 独立复算 expected = HMAC-SHA256(actual, "TL-ENTROPY-NEXT-v1" || identity) 并校验 next == expected，
 *    拒绝任何偏离单向演进链的外部种子注入；
 * 3. 先调用 counter.burn(seq) 不可逆消耗当前序号并回读确认 after == seq + 1；
 * 4. 以新序号 after 封装 next 为 108B 新信封并通过双页原语 tl_config_save 原子提交；
 * 5. 退出前统一擦除 sLib 材料、临时种子以及结构体内的 page 与 envelope 工作缓冲。
 */
static int advance_seed(void *p,const unsigned char old[32],const unsigned char next[32]){
 tl_seed_store *s=p;tl_slib_material m;unsigned char actual[32],expected[32];uint32_t seq,after;int result=-1;
 if(load(s,&m,actual,&seq)||memcmp(old,actual,32)||seq==UINT32_MAX)goto done;
 hmac(actual,"TL-ENTROPY-NEXT-v1",s->identity,expected);if(memcmp(next,expected,32))goto done;
 /* 先消耗不可回用的nonce序号；失败不输出，旧密文可按计数器向前恢复。 */
 if(s->counter.burn(s->counter.context,seq)||s->counter.read(s->counter.context,&after)||after!=seq+1)goto done;
 seal(&m,next,after,s->envelope);
 if(tl_config_save(&s->storage,s->identity,s->envelope,108,s->page)!=1)goto done;
 result=0;
 done:wipe(&m,sizeof(m));wipe(actual,32);wipe(expected,32);wipe(s->page,sizeof(s->page));wipe(s->envelope,sizeof(s->envelope));return result;
}
/* 组装种子存储实例并导出 tl_entropy_storage 回调接口（仅校验非空与赋值，不执行 Flash IO）。 */
int tl_seed_store_init(tl_seed_store *s,const unsigned char id[32],const tl_config_storage *storage,const tl_seed_counter *counter,tl_entropy_storage *out){
 if(!s||!id||!storage||!counter||!counter->read||!counter->burn||!out)return -1;
 memset(s,0,sizeof(*s));memcpy(s->identity,id,32);s->storage=*storage;s->counter=*counter;out->context=s;out->read=read_seed;out->advance=advance_seed;return 0;
}
