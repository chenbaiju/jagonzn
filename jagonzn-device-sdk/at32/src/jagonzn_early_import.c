/*
 * 文件实现概述：Jagonzn L3B 早期未联网来源向主发件箱隔离区的身份域绑定与确定性导入实现。
 *
 * 核心密码学派生与映射规则：
 * 1. 早期身份域派生（tl_early_domain_parts）：
 *    domain = SHA256("TL-EARLY-DOMAIN-v1" || digest[32] || model_ascii)，
 *    将早期分区强绑定到“特定设备密钥域 + 特定物模型版本”。
 * 2. 标志位映射（deliver）：
 *    将早期记录 r->sensor（0..4）转换为 tl_outbox_entry.flags：
 *    - bit0 (sensor & 1) -> flags bit0 (0x01)：门磁采样独立事件标志；
 *    - bit1 (sensor & 2) -> flags bit3 (0x08)：门态未知标志（主队列识别为需隔离记录，禁止直接常规转换）；
 *    - bit2 (sensor & 4) -> flags bit4 (0x10)：防拆告警事件标志（TL_LOCK_TAMPER_NOTICE）。
 * 3. 确定性 RFC 9562 UUIDv7 派生（deliver）：
 *    对索引 i = 0..3（0 为 source_id，1..3 为 message_ids[0..2]）：
 *    - 构造 serial[9] = sequence(8B 小端) || i(1B)；
 *    - 计算 digest = SHA256("TL-EARLY-ID-v1" || domain[32] || serial[9])，取前 16 字节；
 *    - 将已冻结的 48 位 r->import_ms 以大端序写入 id[0..5]；
 *    - 置版本号 id[6] 高 4 位为 0x70（UUIDv7），变体 id[8] 高 2 位为 0x80（RFC 9562）；
 *    因 domain、sequence 与 import_ms 均已先持久化冻结，断电重试必得完全一致的 4 个 UUID，
 *    保障 tl_lock_outbox_import_early 的幂等接收且绝不篡改原始事件 raw[16] 中的发生时间。
 */
#include "jagonzn_early_import.h"
#include "bearssl.h"
#include <string.h>
/* 校验非全零密钥摘要与合法物模型版本后，计算 "TL-EARLY-DOMAIN-v1" 域分离 SHA-256 身份域。 */
int tl_early_domain_parts(const unsigned char digest[32],const char *model,unsigned char out[32]){
 br_sha256_context h;size_t n;unsigned i,bits=0;if(!digest||!model||!out||!tl_mqtt_model_version_valid(model))return -1;
 for(i=0;i<32;i++)bits|=digest[i];
 if(!bits)return -1;
 n=strlen(model);br_sha256_init(&h);br_sha256_update(&h,"TL-EARLY-DOMAIN-v1",18);br_sha256_update(&h,digest,32);br_sha256_update(&h,model,n);br_sha256_out(&h,out);return 0;
}
/* 基于已就绪主发件箱的 identity_digest 与 model_version 派生其对应的早期来源身份域。 */
int tl_early_domain(const tl_lock_outbox *q,unsigned char out[32]){return q&&q->ready?tl_early_domain_parts(q->identity_digest,q->model_version,out):-1;}
/*
 * tl_early_sink 内部投递回调：
 * 1. 二次核验早期队列身份域与当前主发件箱一致，且 r->import_ms 位于合法可信 UTC 毫秒范围
 *    [1704067200000, 4102444799999]（2024-01-01T00:00:00Z 至 2099-12-31T23:59:59.999Z）；
 * 2. 复制原始事件载荷 raw[16] 与 valid，将 r->sensor 映射为发件箱条目 flags；
 * 3. 以 "TL-EARLY-ID-v1" + domain + (sequence_le64 || i) 确定性派生 source_id 与 3 个 message_ids 的 UUIDv7；
 * 4. 调用 tl_lock_outbox_import_early 幂等写入独立隔离区（返回 1 表示耐久接收）。
 */
static int deliver(void *p,const unsigned char domain[32],const tl_early_record *r){
 tl_lock_outbox *q=p;tl_outbox_entry e;br_sha256_context h;unsigned char expected[32],digest[32],serial[9];unsigned i,j;
 if(tl_early_domain(q,expected)||memcmp(expected,domain,32)||r->import_ms<1704067200000ULL||r->import_ms>4102444799999ULL)return -1;
 memset(&e,0,sizeof(e));memcpy(e.raw,r->raw,16);e.valid=r->valid;e.flags=(r->sensor&4)<<2|(r->sensor&1)|(r->sensor&2)<<2;
 for(i=0;i<8;i++)serial[i]=(unsigned char)(r->sequence>>(8*i));
 for(i=0;i<4;i++){
  unsigned char *id=i?e.message_ids[i-1]:e.source_id;serial[8]=(unsigned char)i;
  br_sha256_init(&h);br_sha256_update(&h,"TL-EARLY-ID-v1",14);br_sha256_update(&h,domain,32);br_sha256_update(&h,serial,9);br_sha256_out(&h,digest);
  memcpy(id,digest,16);for(j=0;j<6;j++)id[5-j]=(unsigned char)(r->import_ms>>(8*j));id[6]=(id[6]&15)|0x70;id[8]=(id[8]&63)|0x80;
 }
 return tl_lock_outbox_import_early(q,&e);
}
/*
 * 单步受控导入主入口：
 * 1. 核对早期队列就绪且其持久身份域与主发件箱一致；
 * 2. 查看队头记录（空则返回 0）；若队头尚未绑定 import_ms，先持久化冻结当前可信 UTC 时间戳 now；
 * 3. 调用 tl_early_drain_one 经 deliver 幂等导入主队列隔离区并在成功后原子删除早期记录。
 */
int tl_early_import_one(tl_early_store *s,tl_lock_outbox *q,uint64_t now){
 tl_early_record r;unsigned char domain[32];int v;
 if(!s||!s->ready||tl_early_domain(q,domain)||memcmp(s->identity,domain,32))return -1;
 v=tl_early_peek(s,&r);if(v!=1)return v;
 if(!r.import_ms&&tl_early_bind_import(s,r.sequence,now)<0)return -1;
 return tl_early_drain_one(s,deliver,q);
}
