/*
 * 文件实现概述：Jagonzn L3B 836 字节长效配置 AES-256-GCM 认证加密信封实现。
 *
 * 加密算法与存储布局（"TLCE" v1，总计 836 字节）：
 * - 算法组合：BearSSL 常数时间 AES-256-CTR（br_aes_ct_ctr_init）+ 32 位常数时间 GHASH
 *   （br_ghash_ctmul32），抵抗缓存/分支时序侧信道；
 * - 头部 AAD [0..51]（52B）：
 *     [0..3]   = "TLCE"（魔数）
 *     [4]      = 1（版本号）
 *     [5]      = 0（保留字节）
 *     [6..7]   = 68, 3（小端 uint16 = 3 * 256 + 68 = 836 字节）
 *     [8..19]  = 12B Nonce（非全零）
 *     [20..51] = 32B 设备身份摘要 identity（非全零，防止跨设备置换配置）
 * - 密文区 [52..819]（768B）：tl_long_config_encode 产出的规范配置密文；
 * - 标签区 [820..835]（16B）：覆盖 52B AAD 与 768B 密文的 GCM 认证标签。
 *
 * 安全不变量：
 * - 拒绝全零身份、全零密钥与全零 Nonce；
 * - 拒绝输入与输出缓冲区任何形式的内存重叠；
 * - 解封时必须在 br_gcm_check_tag 通过后才将栈上明文交给解码器，并在退出前擦除全部敏感栈数据。
 */
#include "jagonzn_config_envelope.h"
#include "jagonzn_config_security.h"
#include "bearssl.h"
#include <string.h>
/* 安全内存擦除：通过 volatile 指针清零，防止编译器优化删除密钥与明文清理操作。 */
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
/* 检测定长字节序列是否包含至少一个非零字节（拒绝全零身份、密钥或 Nonce）。 */
static int present(const unsigned char *p,size_t n){unsigned v=0;while(n--)v|=*p++;return v!=0;}
/* 检测两个内存区间 [a, a+na) 与 [b, b+nb) 是否重叠，防止就地覆盖导致安全检查失效。 */
static int overlaps(const void *a,size_t na,const void *b,size_t nb){uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;return x>=y?x-y<nb:y-x<na;}
/*
 * 封装长效配置为 836 字节 AES-256-GCM 认证加密信封：
 * 1. 验证指针非空、id/key/nonce 均非全零，且输出 out[836] 与所有输入不重叠；
 * 2. 将配置 c 校验（含 P-256 点检查）并编码写入 out[52..819]；
 * 3. 构造 52 字节明文信封头并作为 GCM AAD 注入，随后原地加密 768 字节载荷并输出 16 字节标签至 out[820..835]；
 * 4. 擦除栈上 AES 密钥调度表与 GCM 上下文后返回。
 */
int tl_config_seal(const tl_long_config *c,const unsigned char id[32],const unsigned char key[32],const unsigned char nonce[12],unsigned char out[836]){
 br_aes_ct_ctr_keys aes;br_gcm_context gcm;
 if(!c||!id||!key||!nonce||!out||!present(id,32)||!present(key,32)||!present(nonce,12))return -1;
 if(overlaps(c,sizeof(*c),out,836)||overlaps(id,32,out,836)||overlaps(key,32,out,836)||overlaps(nonce,12,out,836))return -1;
 if(tl_long_config_encode(c,tl_config_p256_point,out+52,768))return -1;
 memset(out,0,52);memcpy(out,"TLCE",4);out[4]=1;out[6]=68;out[7]=3;memcpy(out+8,nonce,12);memcpy(out+20,id,32);
 br_aes_ct_ctr_init(&aes,key,32);br_gcm_init(&gcm,&aes.vtable,br_ghash_ctmul32);br_gcm_reset(&gcm,nonce,12);
 br_gcm_aad_inject(&gcm,out,52);br_gcm_flip(&gcm);br_gcm_run(&gcm,1,out+52,768);br_gcm_get_tag(&gcm,out+820);
 wipe(&aes,sizeof(aes));wipe(&gcm,sizeof(gcm));return 0;
}
/*
 * 验证并解封 836 字节配置信封：
 * 1. 校验输入指针、固定长度 836、非全零 id/key 以及输入与输出结构体不重叠；
 * 2. 校验 52 字节信封头魔数 "TLCE"、版本 1、保留位 0、长度 836、Nonce 非全零且身份域与预期 id 一致；
 * 3. 拷贝密文至栈上临时明文区 plain[768]，注入 52 字节 AAD 并执行 AES-256-GCM 解密；
 * 4. 仅当 br_gcm_check_tag 校验 16 字节标签通过后，才调用 tl_long_config_decode 解码并校验公钥点；
 * 5. 无论成功与否，均彻底擦除栈上明文、AES 轮密钥与 GCM 上下文。
 */
int tl_config_open(const unsigned char *p,size_t n,const unsigned char id[32],const unsigned char key[32],tl_long_config *out){
 br_aes_ct_ctr_keys aes;br_gcm_context gcm;unsigned char plain[768];int result=-1;
 if(!p||!id||!key||!out||n!=836||!present(id,32)||!present(key,32))return -1;
 if(overlaps(p,n,out,sizeof(*out))||overlaps(id,32,out,sizeof(*out))||overlaps(key,32,out,sizeof(*out)))return -1;
 if(memcmp(p,"TLCE",4)||p[4]!=1||p[5]||p[6]!=68||p[7]!=3||!present(p+8,12)||memcmp(p+20,id,32))return -1;
 memcpy(plain,p+52,768);br_aes_ct_ctr_init(&aes,key,32);br_gcm_init(&gcm,&aes.vtable,br_ghash_ctmul32);br_gcm_reset(&gcm,p+8,12);
 br_gcm_aad_inject(&gcm,p,52);br_gcm_flip(&gcm);br_gcm_run(&gcm,0,plain,768);
 if(br_gcm_check_tag(&gcm,p+820))result=tl_long_config_decode(plain,768,tl_config_p256_point,out);
 wipe(plain,sizeof(plain));wipe(&aes,sizeof(aes));wipe(&gcm,sizeof(gcm));return result;
}
