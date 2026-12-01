/*
 * ============================================================================
 * 文件名称: jagonzn_signed_time.c
 * 所属层级: L1 平台协议与安全核心层
 * 实现概述:
 *   实现签名授时挑战-响应协议(TLTQ / TLTR)的二进制编码、严格字段校验及
 *   P-256 / SHA-256 ECDSA 验签逻辑。
 *
 *   1. 请求报文 TLTQ (80 字节, 显式小端):
 *      - [ 0.. 3] 魔数 "TLTQ"
 *      - [ 4]     协议版本 = 1
 *      - [ 5]     保留 = 0
 *      - [ 6.. 7] 报文总长小端 = 80 (req[6]=80, req[7]=0)
 *      - [ 8..15] 保留 = 全 0
 *      - [16..47] 设备身份摘要 identity (32 字节, 禁止全 0)
 *      - [48..79] 挑战随机数 nonce (32 字节, 禁止全 0 且禁止连续复用)
 *
 *   2. 响应报文 TLTR (160 字节, 显式小端):
 *      - [ 0.. 3] 魔数 "TLTR"
 *      - [ 4]     协议版本 = 1
 *      - [ 5]     保留 = 0
 *      - [ 6.. 7] 报文总长小端 = 160 (p[6]=160, p[7]=0)
 *      - [ 8..15] 保留 = 全 0
 *      - [16..47] 回显 identity (须逐字节匹配挑战)
 *      - [48..79] 回显 nonce (须逐字节匹配挑战)
 *      - [80..87] 服务端签发 UTC 毫秒 (uint64_t 小端)
 *      - [88..91] 响应允许最大往返有效期 ttl (uint32_t 小端, 1..1000ms)
 *      - [92..95] 保留 = 全 0
 *      - [96..159] 对前 96 字节 SHA-256 摘要的 P-256 ECDSA raw 签名 (r||s, 64 字节)
 *
 *   安全不变量:
 *   - 所有保留字节必须为 0，杜绝未校验隐蔽通道；
 *   - 往返耗时 elapsed 超过 900ms 立即作废当前挑战，防止慢速延迟重放；
 *   - 公钥须经 tl_config_p256_point() 校验处于 secp256r1 曲线上；
 *   - 验签成功后立即消费挑战(active = 0)，单次挑战只允许接受一次应答。
 * ============================================================================
 */
#include "jagonzn_signed_time.h"
#include "jagonzn_config_security.h"
#include "bearssl.h"
#include <string.h>

/* 平台合法 UTC 毫秒下界: 2024-01-01T00:00:00.000Z */
#define MIN_UTC 1704067200000ULL
/* 平台合法 UTC 毫秒上界: 2099-12-31T23:59:59.999Z */
#define MAX_UTC 4102444799999ULL

/* 从小端字节流解码 32 位无符号整数，避免非对齐访问与宿主机端序依赖 */
static uint32_t get32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
/* 从小端字节流解码 64 位无符号整数 */
static uint64_t get64(const unsigned char *p){return get32(p)|((uint64_t)get32(p+4)<<32);}
/* 检验 32 字节缓冲区是否包含至少一个非零字节(拒绝全零身份或全零随机源) */
static int present(const unsigned char *p){unsigned i,n=0;for(i=0;i<32;i++)n|=p[i];return n!=0;}

/*
 * 功能说明:
 *   建立新的签名授时挑战并序列化 80 字节 TLTQ 请求。
 * 参数说明:
 *   - s     : 挑战状态上下文(首次调用前须清零)。
 *   - id    : 32 字节设备身份摘要(不得全零)。
 *   - nonce : 32 字节密码学随机数(不得全零，且 has_nonce=1 时不得与上次重复)。
 *   - tick  : 发起挑战时的本机 32 位单调毫秒计数。
 *   - floor : 可信最小 UTC 毫秒下界，须落在 [MIN_UTC, MAX_UTC]。
 *   - req   : 输出 80 字节 TLTQ 请求报文。
 * 返回值:
 *   0 成功；-1 参数无效、全零值、nonce 复用或时间下界越界。
 */
int tl_time_begin(tl_time_challenge *s,const unsigned char id[32],const unsigned char nonce[32],uint32_t tick,uint64_t floor,unsigned char req[80]){
 /* 校验参数完整性、非全零、合法时间下界及禁止相邻重复 nonce */
 if(!s||!id||!nonce||!req||!present(id)||!present(nonce)||floor<MIN_UTC||floor>MAX_UTC||
    (s->has_nonce&&!memcmp(s->nonce,nonce,32)))return -1;
 memcpy(s->identity,id,32);memcpy(s->nonce,nonce,32);s->started=tick;s->minimum_utc_ms=floor;s->active=s->has_nonce=1;
 /* 组装 80 字节固定格式 TLTQ 请求报文(其余保留字段保持清零) */
 memset(req,0,80);memcpy(req,"TLTQ",4);req[4]=1;req[6]=80;memcpy(req+16,id,32);memcpy(req+48,nonce,32);return 0;
}

/*
 * 功能说明:
 *   核验 160 字节 TLTR 签名授时响应并计算校准后 UTC 毫秒与不确定度。
 * 参数说明:
 *   - s           : 活跃的挑战上下文(验签成功或超时 >900ms 时将 active 置 0)。
 *   - key         : 65 字节服务端 P-256 未压缩公钥点(0x04 || X || Y)。
 *   - p           : 收到的响应报文首地址。
 *   - n           : 响应报文字节数(必须严格等于 160)。
 *   - tick        : 收到响应时的本机 32 位单调毫秒计数。
 *   - utc         : 输出估算 UTC 毫秒(time + elapsed/2)，仅成功时写入。
 *   - uncertainty : 输出时间不确定度上界(elapsed + 100 ms)，仅成功时写入。
 * 返回值:
 *   0 校验通过并已消费挑战；-1 任一检查或 ECDSA 验签失败。
 */
int tl_time_accept(tl_time_challenge *s,const unsigned char key[65],const unsigned char *p,size_t n,uint32_t tick,uint64_t *utc,uint32_t *uncertainty){
 uint32_t elapsed,ttl;uint64_t time;unsigned i;unsigned char hash[32];br_sha256_context sha;br_ec_public_key pk;
 if(!s||!key||!p||!utc||!uncertainty||!s->active)return -1;
 /* 防 32 位 tick 回绕计算往返耗时；超过 900ms 窗口直接作废本次挑战 */
 elapsed=(uint32_t)(tick-s->started);if(elapsed>900){s->active=0;return -1;}
 /* 严格校验报文长度、魔数 "TLTR"、版本 1 及小端长度字段 160 */
 if(n!=160||memcmp(p,"TLTR",4)||p[4]!=1||p[5]||p[6]!=160||p[7])return -1;
 /* 强制核验全部保留字节为 0，杜绝未签名/未定义填充歧义 */
 for(i=8;i<16;i++)if(p[i])return -1;
 for(i=92;i<96;i++)if(p[i])return -1;
 /* 校验回显的设备身份与挑战 nonce 与本地活跃挑战完全一致 */
 if(memcmp(p+16,s->identity,32)||memcmp(p+48,s->nonce,32))return -1;
 time=get64(p+80);ttl=get32(p+88);
 /* 校验 TTL(1..1000ms)、往返耗时不超 TTL、时间不低于可信下界不超上界，且公钥点有效 */
 if(!ttl||ttl>1000||elapsed>ttl||time<s->minimum_utc_ms||time>MAX_UTC-elapsed||!tl_config_p256_point(key))return -1;
 /* 对前 96 字节计算 SHA-256 并使用 BearSSL 常时间 P-256 ECDSA 校验末尾 64 字节 raw 签名 */
 br_sha256_init(&sha);br_sha256_update(&sha,p,96);br_sha256_out(&sha,hash);
 pk.curve=BR_EC_secp256r1;pk.q=(unsigned char *)key;pk.qlen=65;
 if(!br_ecdsa_i31_vrfy_raw(&br_ec_p256_m31,hash,32,&pk,p+96,64))return -1;
 /* 对称 RTT 中点补偿；不确定度包含全部 RTT 及 100ms 服务端处理余量，随后消费挑战 */
 *utc=time+elapsed/2;*uncertainty=elapsed+100;s->active=0;return 0;
}
