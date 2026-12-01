/*
 * 文件实现概述：Jagonzn L3B 早期未联网来源缓冲 FIFO 队列持久化实现。
 *
 * 944 字节快照载荷布局（封装在双页存储 [48..991]，魔数 "TES1"，多字节整数均为小端序）：
 *   [0..3]    (4B)  : 魔数 0x31534554u（小端字节序 "TES1"，Jagonzn Early Store v1）
 *   [4..7]    (4B)  : 当前记录条数 n（合法范围 0..29）
 *   [8..15]   (8B)  : 下一个待分配的 64 位单调序号 next（初始为 1，严格大于所有已存条目序号）
 *   [16..943] (928B): 最多 29 条固定 32 字节 FIFO 记录槽（每条偏移 e = payload + 16 + 32 * i）：
 *       e[0..7]   (8B)  : 记录序号 sequence（严格单调递增且满足 0 < sequence < next）
 *       e[8..23]  (16B) : 原始 16 字节锁控事件记录 raw（末字节含多项式 0x8C 的 CRC-8）
 *       e[24]     (1B)  : valid 可选字段有效掩码（0..3）
 *       e[25]     (1B)  : sensor 传感器/来源类型标记（0..4）
 *       e[26..31] (6B)  : 48 位小端冻结导入 UTC 毫秒 import_ms（0 表示未绑定；队头位于 payload[42..47]）
 *
 * 资源与安全不变量：
 * - 栈上按需快照：约 2KB 的 snapshot 仅在单次读写函数栈帧内短暂存活，串行主循环零常驻缓冲占用；
 * - 完整性全量复核：每次加载均检查魔数、条数上限、全部记录序号严格递增、每条 raw CRC-8 与标志范围；
 * - 写入失败熔断：任一写盘异常立即将 s->ready 清零，阻止后续在状态不一致的句柄上继续操作。
 */
#include "jagonzn_early_store.h"
#include <string.h>
/* 小端序 32 位与 64 位无符号整数序列化/反序列化辅助函数。 */
static uint32_t get(const unsigned char *p){
#if defined(__CC_ARM) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
 uint32_t value;memcpy(&value,p,4);return value;
#else
 return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
#endif
}
static void put(unsigned char *p,uint32_t v){unsigned i;for(i=0;i<4;i++)p[i]=(unsigned char)(v>>(8*i));}
static uint64_t seq(const unsigned char *p){return get(p)|((uint64_t)get(p+4)<<32);}
static void putseq(unsigned char *p,uint64_t v){put(p,(uint32_t)v);put(p+4,(uint32_t)(v>>32));}
/* 校验 16 字节原始锁控记录末尾字节 raw[15] 的 Dallas/Maxim CRC-8（反射多项式 0x8C，覆盖前 15 字节）。 */
static int valid_raw(const unsigned char *raw){unsigned i,j;unsigned char c=0;for(i=0;i<15;i++){c^=raw[i];for(j=0;j<8;j++)c=(c>>1)^((c&1)?0x8c:0);}return c==raw[15];}
/*
 * 校验 944 字节早期来源队列快照的完整结构不变量：
 * - 核对魔数 "TES1"（0x31534554u）、条数 n <= 29、下一序号 next != 0；
 * - 逐条核对记录序号严格递增且小于 next、raw 通过 CRC-8 校验、valid <= 3 且 sensor <= 4。
 */
static int check(const unsigned char *p){unsigned i,n=get(p+4);uint64_t last=0,next=seq(p+8);
 if(get(p)!=0x31534554u||n>TL_EARLY_LIMIT||!next)return -1;
 for(i=0;i<n;i++){const unsigned char *e=p+16+32*i;uint64_t v=seq(e);if(!v||v<=last||v>=next||!valid_raw(e+8)||e[24]>3||e[25]>4)return -1;last=v;}
 return 0;
}
/* 快照只在单次操作栈上存活；串行主循环不保留约2KB常驻副本。 */
typedef struct {unsigned char payload[944],page[1024];} snapshot;
/* 从底层双页存储加载最新快照并校验长度（必须 944B）及队列内部不变量；返回 1 有效、0 无记录、-1 损坏/错误。 */
static int load(const tl_early_store *s,snapshot *v){unsigned slot;int result=tl_config_load(&s->storage,s->identity,v->page,&slot);
 if(result!=1)return result;
 if(get(v->page+12)!=944)return -1;
 memcpy(v->payload,v->page+48,944);return check(v->payload)?-1:1;
}
/* 将 944 字节快照通过双页乒乓原语原子提交落盘；失败时置 s->ready = 0 熔断，成功同步更新 s->count。 */
static int save(tl_early_store *s,snapshot *v){int r=tl_config_save(&s->storage,s->identity,v->payload,944,v->page);
 if(r!=1){s->ready=0;return -1;}s->count=get(v->payload+4);return 1;
}
/*
 * 打开或首次初始化早期来源队列：
 * - 若双页已有匹配身份域的有效快照，直接校验并装载当前条数；
 * - 若双页无有效记录（load 返回 0），构造空队列头（魔数 "TES1"、count = 0、next = 1）并调用 save；
 *   若双页实际残留非 0xFF 未知数据，底层 tl_config_save 将返回 -3 拒绝擦除并向上报错。
 */
int tl_early_open(tl_early_store *s,const tl_config_storage *port,const unsigned char id[32]){
 snapshot v;int r;if(!s||!port||!id)return -1;
 memset(s,0,sizeof(*s));s->storage=*port;memcpy(s->identity,id,32);
 r=load(s,&v);if(r<0)return -1;
 if(!r){memset(v.payload,0,944);put(v.payload,0x31534554u);putseq(v.payload+8,1);if(save(s,&v)!=1)return -1;}
 s->count=get(v.payload+4);s->ready=1;return 0;
}
/* 查询队列当前已持久化条数；句柄为空或熔断失效时返回 0。 */
unsigned tl_early_count(const tl_early_store *s){return s&&s->ready?s->count:0;}
/*
 * 追加一条原始早期事件到队列尾部并原子落盘：
 * - 校验句柄就绪、字段值域及 raw CRC-8；
 * - 满 29 条时返回 TL_EARLY_FULL（-4）保护历史来源；序号耗尽 UINT64_MAX 时拒绝；
 * - 写入新记录槽（import_ms 初始保持 0），递增 next 与 count 后双页原子提交。
 */
int tl_early_push(tl_early_store *s,const unsigned char raw[16],unsigned valid,unsigned sensor){
 snapshot v;unsigned n;unsigned char *e;uint64_t serial;
 if(!s||!s->ready||!raw||valid>3||sensor>4||!valid_raw(raw))return -1;
 if(load(s,&v)!=1){s->ready=0;return -1;}n=get(v.payload+4);if(n==TL_EARLY_LIMIT)return TL_EARLY_FULL;
 serial=seq(v.payload+8);if(serial==UINT64_MAX)return -1;
 e=v.payload+16+32*n;memset(e,0,32);putseq(e,serial);memcpy(e+8,raw,16);e[24]=(unsigned char)valid;e[25]=(unsigned char)sensor;
 putseq(v.payload+8,serial+1);put(v.payload+4,n+1);return save(s,&v);
}
/* 只读解析当前队头槽位（payload + 16）中的序号、原始记录、字段标志与 48 位冻结导入时间戳。 */
int tl_early_peek(const tl_early_store *s,tl_early_record *out){snapshot v;const unsigned char *e;unsigned i;
 if(!s||!s->ready||!out||load(s,&v)!=1)return -1;
 if(!get(v.payload+4))return 0;
 e=v.payload+16;out->sequence=seq(e);memcpy(out->raw,e+8,16);out->valid=e[24];out->sensor=e[25];out->import_ms=0;
 for(i=0;i<6;i++)out->import_ms|=(uint64_t)e[26+i]<<(8*i);
 return 1;
}
/* 严格按队头序号确认出队：校验 sequence 与队头一致后将剩余记录前移、尾部槽清零、条数减一并原子提交。 */
int tl_early_confirm(tl_early_store *s,uint64_t sequence){snapshot v;unsigned n;
 if(!s||!s->ready||load(s,&v)!=1)return -1;
 n=get(v.payload+4);if(!n||seq(v.payload+16)!=sequence)return -1;
 memmove(v.payload+16,v.payload+48,32*(n-1));memset(v.payload+16+32*(n-1),0,32);put(v.payload+4,n-1);return save(s,&v);
}

/*
 * 捕获锁控板串口帧中的早期“发生型”心跳事件：
 * 1. 仅处理心跳帧（command == 1），通用 ACK 等其他命令直接返回 0 忽略；
 * 2. 解析心跳并忽略无事件发生帧（occurred == 0）；
 * 3. Path 8 仅捕获防拆发生态（occurred == 1），调用 tl_lock_uart_tamper 并置 sensor = 4；
 *    其他路径调用 tl_lock_uart_record_pending 保留原发生记录（门态未知时置 sensor = 2）；
 * 4. 最终写入持久化早期队列。
 */
int tl_early_frame(tl_early_store *s,const tl_uart_frame *frame,unsigned known,unsigned door){
 tl_uart_heartbeat h;unsigned char raw[16];unsigned fields=0,sensor;int r;
 if(!s||!s->ready||!frame||known>1||door>1)return -1;
 if(frame->command!=1)return 0;
 if(tl_lock_uart_heartbeat(frame,&h)!=1)return -1;
 if(!h.occurred)return 0;
 sensor=known?0:2;
 if(h.path==8){if(h.occurred!=1)return 0;r=tl_lock_uart_tamper(&h,raw);sensor=4;}
 else r=tl_lock_uart_record_pending(&h,known,door,raw,&fields);
 if(r!=1)return r;
 return tl_early_push(s,raw,fields,sensor);
}

/* 单步安全排空：先 peek 队头，再转交给下游 sink；仅当 sink 返回 1 表示耐久落盘后才调用 confirm 删除。 */
int tl_early_drain_one(tl_early_store *s,tl_early_sink sink,void *context){
 tl_early_record record;int r;if(!sink)return -1;
 r=tl_early_peek(s,&record);if(r!=1)return r;
 r=sink(context,s->identity,&record);if(r!=1)return r<0?-1:0;
 return tl_early_confirm(s,record.sequence);
}

/*
 * 一次性持久化冻结队头记录的 48 位导入 UTC 毫秒时间戳（位于 payload[42..47]）：
 * - 若该 6 字节已有任意非零值，说明已冻结过，幂等返回 0 且绝不覆盖；
 * - 否则校验 utc 落在 [1704067200000, 4102444799999]（2024-01-01 至 2099-12-31 UTC）后小端写入并原子提交。
 */
int tl_early_bind_import(tl_early_store *s,uint64_t sequence,uint64_t utc){
 snapshot v;unsigned i,bound=0;
 if(!s||!s->ready||load(s,&v)!=1||!get(v.payload+4)||seq(v.payload+16)!=sequence)return -1;
 for(i=0;i<6;i++)bound|=v.payload[42+i];
 if(bound)return 0;
 if(utc<1704067200000ULL||utc>4102444799999ULL)return -1;
 for(i=0;i<6;i++)v.payload[42+i]=(unsigned char)(utc>>(8*i));
 return save(s,&v);
}
