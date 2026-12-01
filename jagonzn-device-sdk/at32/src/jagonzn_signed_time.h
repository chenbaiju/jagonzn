/*
 * ============================================================================
 * 文件名称: jagonzn_signed_time.h
 * 所属层级: L1 平台协议与安全核心层
 * 模块职责:
 *   定义 Jagonzn 设备自主启动阶段的签名授时挑战-响应协议(TLTQ / TLTR)。
 *   在设备尚无可靠 RTC 因而无法校验证书有效期的冷启动阶段，通过带 32 字节
 *   随机 nonce 的 P-256/ECDSA 签名时间应答，建立可信 UTC 毫秒时钟与不确定度上界，
 *   同时防御重放攻击、时间回拨与超时滞后应答。
 * 外部依赖:
 *   - <stdint.h>, <stddef.h>
 *   - 实现层依赖 BearSSL (SHA-256 / P-256 ECDSA) 与 jagonzn_config_security.h
 * 可移植性与约束:
 *   - 协议编解码与验签纯内存操作、显式小端字节序、无传输层与硬件绑定，
 *     可承载于 HTTP 或任意面向消息的底层通道；
 *   - 遵循 C89/C99 及 ARMCC 5.06 兼容规范，无动态内存分配。
 * ============================================================================
 */
#ifndef TL_SIGNED_TIME_H
#define TL_SIGNED_TIME_H
#include <stdint.h>
#include <stddef.h>

/* 签名授时请求报文(TLTQ)固定长度：80 字节 */
#define TL_TIME_REQUEST_BYTES 80u
/* 签名授时响应报文(TLTR)固定长度：160 字节 */
#define TL_TIME_RESPONSE_BYTES 160u

/*
 * 签名授时挑战上下文结构体:
 *   首次使用前必须先清零；nonce 必须来自每次启动重新建立的密码学随机源，
 *   严禁重放 Flash 中的静态种子或连续两次复用同一 nonce。
 * 字段说明:
 *   - identity[32]   : 设备 32 字节身份摘要，用于绑定本次授时请求归属(禁止全零)。
 *   - nonce[32]      : 本次挑战生成的 32 字节密码学随机数，用于防重放(禁止全零及复用)。
 *   - started        : 发起挑战时的本机 32 位单调毫秒 tick，用于测算往返耗时(RTT)。
 *   - active         : 当前挑战是否处于待应答状态(1=活跃，0=未启动/已消费/已超时作废)。
 *   - has_nonce      : 是否已记录过至少一次历史 nonce(1=后续新挑战必须与上次 nonce 不同)。
 *   - minimum_utc_ms : 允许接受的最小 UTC 毫秒下界(来自可信来源，防止时间回拨)。
 */
typedef struct {
 unsigned char identity[32],nonce[32];
 uint32_t started,active,has_nonce;
 uint64_t minimum_utc_ms;
} tl_time_challenge;

/*
 * 功能说明:
 *   发起一次新的签名授时挑战，记录挑战上下文并打包 80 字节 TLTQ 请求报文。
 * 参数说明(按声明顺序):
 *   1. challenge      (tl_time_challenge *)       : 挑战上下文指针(首次调用前须清零)。
 *   2. identity       (const unsigned char [32])  : 设备 32 字节身份摘要，不得全零。
 *   3. nonce          (const unsigned char [32])  : 本次挑战 32 字节随机数，不得全零，
 *                                                   且在 has_nonce=1 时不得与上次 nonce 相同。
 *   4. ticks          (uint32_t)                  : 发起请求时的本机单调毫秒 tick。
 *   5. minimum_utc_ms (uint64_t)                  : 可信最小 UTC 毫秒下界，须落在
 *                                                   [2024-01-01T00:00:00.000Z,
 *                                                    2099-12-31T23:59:59.999Z] 区间内。
 *   6. request        (unsigned char [80])        : 输出 80 字节 TLTQ 二进制请求报文缓冲区。
 * 返回值:
 *   -  0 : 挑战建立成功，request 已填充且 challenge->active 置 1；
 *   - -1 : 存在空指针、全零 identity/nonce、重复 nonce 或下界时间越界。
 */
int tl_time_begin(tl_time_challenge *,const unsigned char identity[32],const unsigned char nonce[32],
                  uint32_t ticks,uint64_t minimum_utc_ms,unsigned char request[80]);

/*
 * 功能说明:
 *   验证 160 字节 TLTR 签名授时响应，并在全部校验通过后输出可信 UTC 毫秒及不确定度。
 *   响应签名覆盖报文前 96 字节，采用 P-256 / SHA-256，签名为固定 64 字节 raw 格式(r || s)。
 *   minimum_utc_ms 只能来自可信来源；验签成功后立即消费当前挑战(active 置 0)，
 *   输出参数 utc_ms 与 uncertainty_ms 仅在返回 0 时更新。
 * 参数说明(按声明顺序):
 *   1. challenge      (tl_time_challenge *)       : 处于活跃状态(active=1)的挑战上下文指针。
 *   2. public_key     (const unsigned char [65])  : 授时服务端 P-256 未压缩公钥点(0x04 || X || Y)。
 *   3. response       (const unsigned char *)     : 收到的响应报文字节缓冲区。
 *   4. response_size  (size_t)                    : 响应报文长度，必须严格等于 160 字节。
 *   5. ticks          (uint32_t)                  : 收到响应时的本机单调毫秒 tick，用于防回绕计算 RTT。
 *   6. utc_ms         (uint64_t *)                : 输出校准后的当前 UTC 毫秒时间戳(服务端时间 + RTT/2)。
 *   7. uncertainty_ms (uint32_t *)                : 输出时间不确定度上界(毫秒，计算为 RTT + 100)。
 * 返回值:
 *   -  0 : 帧格式、身份/nonce 匹配、时效/TTL、公钥合法性及 ECDSA 验签全部通过，挑战已消费；
 *   - -1 : 任意校验失败；若往返超时(>900ms)还会立即将 challenge->active 清零作废。
 */
int tl_time_accept(tl_time_challenge *,const unsigned char public_key[65],const unsigned char *,size_t,
                   uint32_t ticks,uint64_t *utc_ms,uint32_t *uncertainty_ms);
#endif
