/*
 * ============================================================================
 * 文件名称: jagonzn_quarantine.c
 * 所属层级: L1 平台协议与安全核心层
 * 实现概述:
 *   实现隔离原件的跨端规范序列化、SHA-256 证据指纹计算、上报/补查 JSON
 *   组装以及下行专用回执精确比对。
 *   关键不变量:
 *   - 96 字节线协议编码: 前 80 字节为定长字节数组(source_id 16B +
 *     message_ids 48B + raw 16B)，后 16 字节将 4 个 uint32_t 字段显式按小端序
 *     序列化，屏蔽结构体填充与 CPU 字节序差异，确保设备与云端 SHA-256 完全一致；
 *   - 上报与补查只负责构造负载，绝不直接删除 Flash 原件；必须等云端返回
 *     经 tl_quarantine_match() 精确核验的 PERSISTED 回执后，由运行时层再调用
 *     tl_lock_outbox_quarantine_confirm() 执行原子删除。
 * ============================================================================
 */
#include "jagonzn_quarantine.h"
#include "jagonzn_command.h"
#include "jagonzn_format.h"
#include "bearssl.h"
#include <string.h>
#include <stdio.h>

/*
 * 静态辅助函数: hex
 * 功能: 将 n 字节二进制缓冲区编码为 2*n 个小写十六进制 ASCII 字符并以 NUL 结尾。
 * 前置: out 容量须至少为 2*n + 1 字节。
 */
static void hex(const unsigned char *bytes,size_t n,char *out){static const char digits[]="0123456789abcdef";size_t i;for(i=0;i<n;i++){out[i*2]=digits[bytes[i]>>4];out[i*2+1]=digits[bytes[i]&15];}out[n*2]=0;}

/*
 * 静态辅助函数: wire
 * 功能: 将 tl_outbox_entry 规范打包为跨端一致的 96 字节线格式，用于上报和 SHA-256 计算。
 * 布局:
 *   - [ 0..79]: source_id[16] || message_ids[3][16] || raw[16] (共 80 字节连续字节数组)
 *   - [80..95]: valid / flags / previous_utc / reserved 依次按 32 位小端序写入(16 字节)
 */
static void wire(const tl_outbox_entry *e,unsigned char out[96]){unsigned i,j;uint32_t fields[4];memcpy(out,e,80);fields[0]=e->valid;fields[1]=e->flags;fields[2]=e->previous_utc;fields[3]=e->reserved;for(i=0;i<4;i++)for(j=0;j<4;j++)out[80+i*4+j]=(unsigned char)(fields[i]>>(j*8));}

/*
 * 功能说明:
 *   轮询发件箱三库挑选下一条需隔离上报的原件，计算 96 字节线格式 SHA-256 摘要，
 *   并构造 TL_MQTT_QUARANTINE_REPORT 上报 JSON。
 * 参数说明:
 *   - q       : 已就绪的持久发件箱上下文。
 *   - cursor  : 跨三库轮询游标指针(由 tl_lock_outbox_quarantine_next 推进)。
 *   - p       : 输出待确认隔离原件结构体(入口先清零，失败时不保证内容有效)。
 *   - message : 输出 MQTT 上报消息(包含 JSON 正文、长度与路由类型)。
 * 返回值:
 *   1 成功构造上报消息；0 当前无待隔离原件；<0 参数非法、缓冲溢出或 Flash 读取失败。
 */
int tl_quarantine_prepare(tl_lock_outbox *q,unsigned *cursor,tl_quarantine_pending *p,tl_lock_message *message){
 unsigned char raw[96];char entry[193],identity[65],digest[65];br_sha256_context hash;int r,n;
 if(!q||!cursor||!p||!message)return -1;
 /* 1. 清零待确认槽位并从主/隔离/溢出库获取下一条候选原件及其原属模型版本 */
 memset(p,0,sizeof(*p));r=tl_lock_outbox_quarantine_next(q,cursor,&p->bank,&p->entry,p->model);if(r!=1)return r;
 /* 2. 绑定当前发件箱密钥域身份摘要，按 96B 线格式打包并计算 SHA-256 证据指纹 */
 memcpy(p->identity,q->identity_digest,32);wire(&p->entry,raw);br_sha256_init(&hash);br_sha256_update(&hash,raw,sizeof(raw));br_sha256_out(&hash,p->digest);
 /* 3. 十六进制编码原件(192B)、身份摘要(64B)和原件摘要(64B)，封装上报 JSON */
 hex(raw,96,entry);hex(p->identity,32,identity);hex(p->digest,32,digest);
 n=snprintf(message->json,sizeof(message->json),"{\"version\":1,\"modelVersion\":\"%s\",\"identityDigest\":\"%s\",\"entryHex\":\"%s\",\"entrySha256\":\"%s\"}",p->model,identity,entry,digest);
 if(n<0||(size_t)n>=sizeof(message->json))return -1;
 message->size=(size_t)n;message->kind=TL_MQTT_QUARANTINE_REPORT;return 1;
}

/*
 * 功能说明:
 *   根据待确认原件上下文构造隔离持久化状态补查消息(TL_MQTT_QUARANTINE_QUERY)。
 * 参数说明:
 *   - p       : 已由 tl_quarantine_prepare() 生成的待确认上下文。
 *   - message : 输出补查消息(包含 sourceRecordId、modelVersion、identityDigest、entrySha256)。
 * 返回值:
 *   1 构造成功；-1 指针无效或 JSON 超长。
 */
int tl_quarantine_query(const tl_quarantine_pending *p,tl_lock_message *message){
 char id[37],identity[65],digest[65];int n;if(!p||!message)return -1;
 tl_uuid_format(p->entry.source_id,id);hex(p->identity,32,identity);hex(p->digest,32,digest);
 n=snprintf(message->json,sizeof(message->json),"{\"version\":1,\"sourceRecordId\":\"%s\",\"modelVersion\":\"%s\",\"identityDigest\":\"%s\",\"entrySha256\":\"%s\"}",id,p->model,identity,digest);
 if(n<0||(size_t)n>=sizeof(message->json))return -1;
 message->size=(size_t)n;message->kind=TL_MQTT_QUARANTINE_QUERY;return 1;
}

/*
 * 功能说明:
 *   将本地待确认原件的四元组(sourceRecordId、modelVersion、identityDigest、entrySha256)
 *   转为规范文本，委托封闭 JSON 匹配器 tl_quarantine_receipt_match() 执行严格比对。
 * 参数说明:
 *   - p    : 本地待确认隔离原件上下文。
 *   - body : 下行隔离回执 JSON 原始字节流。
 *   - n    : 下行 JSON 字节长度。
 * 返回值:
 *   0 全部字段精确匹配且状态为 PERSISTED；-1 参数无效、格式非法或任一字段不一致。
 */
int tl_quarantine_match(const tl_quarantine_pending *p,const char *body,size_t n){char id[37],identity[65],digest[65];if(!p)return -1;tl_uuid_format(p->entry.source_id,id);hex(p->identity,32,identity);hex(p->digest,32,digest);return tl_quarantine_receipt_match(body,n,id,p->model,identity,digest);}
