/*
 * 文件实现概述：L3A 自主启动受保护长效配置的加载与保存实现。
 * 核心流程：
 *   - 加载路径（tl_boot_config_load）：双页择优读取 -> 核验载荷长度精确等于 836 字节
 *     （TL_CONFIG_ENVELOPE_BYTES）-> 临时获取身份绑定密钥 -> 从页偏移 48 处解封 AEAD 密文 ->
 *     仅全部成功后才输出 identity，最后无条件用 volatile 擦除栈上临时密钥。
 *   - 保存路径（tl_boot_config_save）：临时获取密钥 -> AEAD 密封至 836 字节 envelope 缓冲 ->
 *     双页 ping-pong 原子落盘并回读验证 -> 无条件擦除栈上临时密钥。
 */
#include "jagonzn_boot_config.h"
#include <string.h>

/* 通过 volatile 指针逐字节清零敏感缓冲，防止编译器将临时密钥擦除优化掉。 */
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}

/* 从双页存储原始页头偏移 12..15 处按小端序解析 32 位载荷字节长度（载荷正文紧随 48 字节页头之后）。 */
static unsigned length(const unsigned char *p){return (unsigned)p[12]|(unsigned)p[13]<<8|(unsigned)p[14]<<16|(unsigned)p[15]<<24;}

/*
 * 功能：读取并认证解封长效配置。
 * 实现步骤：校验指针 -> tl_config_load 读出最新有效页并检查载荷长度==836 -> 拉取临时密钥 ->
 *           tl_config_open 解封 page+48 处的密文 -> 成功则拷贝 32B identity -> done 处统一擦除 key。
 */
int tl_boot_config_load(void *context,tl_long_config *config,unsigned char identity[32]){
 tl_boot_config_source *s=context;unsigned char key[32];unsigned slot;int result=-1;
 memset(key,0,sizeof(key));
 if(!s||!config||!identity||!s->page||!s->key||!s->storage)goto done;
 if(tl_config_load(s->storage,s->identity,s->page,&slot)!=1||length(s->page)!=836)goto done;
 if(s->key(s->key_context,s->identity,key))goto done;
 if(tl_config_open(s->page+48,836,s->identity,key,config))goto done;
 memcpy(identity,s->identity,32);result=0;
 done:wipe(key,sizeof(key));return result;
}

/*
 * 功能：认证加密并原子持久化长效配置。
 * 实现步骤：校验指针及外部缓冲（含 envelope）-> 拉取临时密钥 -> tl_config_seal 密封 836 字节密文 ->
 *           tl_config_save 原子写入备用页并校验返回 1 -> done 处统一擦除 key。
 */
int tl_boot_config_save(tl_boot_config_source *s,const tl_long_config *config,const unsigned char nonce[12]){
 unsigned char key[32];int result=-1;memset(key,0,sizeof(key));
 if(!s||!config||!nonce||!s->page||!s->envelope||!s->key||!s->storage)goto done;
 if(s->key(s->key_context,s->identity,key))goto done;
 if(tl_config_seal(config,s->identity,key,nonce,s->envelope))goto done;
 result=tl_config_save(s->storage,s->identity,s->envelope,836,s->page)==1?0:-1;
 done:wipe(key,sizeof(key));return result;
}
