/*
 * 文件职责：Jagonzn L3B 受保护配置存储层 —— 836 字节长效配置 AES-256-GCM 认证加密信封接口。
 *
 * 所属层次与前置依赖：
 * - 位于 L3B 安全存储层，负责在写入 Flash 双页存储前对 768 字节长效配置执行认证加密（AEAD），
 *   并在启动读取后完成身份核验、标签认证、解密与结构解码。
 * - 依赖 jagonzn_long_config 完成明文规范编解码，依赖 jagonzn_config_security 验证 P-256 公钥点，
 *   底层采用 BearSSL 常数时间 AES-256-GCM 实现。
 *
 * 信封格式概览（固定 836 字节 = 52B AAD 明文头 + 768B 密文 + 16B GCM 标签）：
 *   [0..3]    魔数 "TLCE"
 *   [4..7]    版本 1 | 保留 0 | 总长 836（小端 uint16）
 *   [8..19]   12 字节 AES-GCM Nonce
 *   [20..51]  32 字节设备配置身份摘要 identity
 *   [52..819] 768 字节加密后的 tl_long_config 载荷
 *   [820..835] 16 字节 AES-256-GCM 认证标签
 */
#ifndef TL_CONFIG_ENVELOPE_H
#define TL_CONFIG_ENVELOPE_H
#include "jagonzn_long_config.h"
/* 认证加密配置信封的固定字节长度：52 字节明文头 + 768 字节密文 + 16 字节 GCM 标签 = 836 字节。 */
#define TL_CONFIG_ENVELOPE_BYTES 836u
/* key来自独立受保护供应接口，nonce每次写入必须对该密钥唯一。
 * 这里实现认证加密，不提供密钥存储或nonce持久计数器。缓冲区不得重叠。 */
/*
 * 功能：校验并将长效配置编码后，以 AES-256-GCM 封装为绑定设备身份的 836 字节认证加密信封。
 * 参数：
 *   [1] 待封装的长效配置指针（不可为 NULL，须通过 tl_long_config_encode 及 P-256 校验）。
 *   [2] 32 字节设备配置身份摘要（不可为 NULL，不得全零，将写入头部并作为 AAD 参与认证）。
 *   [3] 32 字节（256 位）配置加密主密钥（不可为 NULL，不得全零，须来自受保护供应接口）。
 *   [4] 12 字节（96 位）GCM Nonce（不可为 NULL，不得全零，同一密钥下严禁重复使用）。
 *   [5] 输出 836 字节信封缓冲区（不可为 NULL，不得与任一输入参数内存重叠）。
 * 返回值：
 *   0  - 封装与认证加密成功；
 *   -1 - 参数为空、全零输入、缓冲区重叠或配置内容校验失败。
 * 安全约束：
 *   头部全部 52 字节（含魔数、版本、长度、nonce 与 identity）均作为 GCM AAD 受保护；
 *   结束前立即擦除栈上 AES 轮密钥与 GCM 上下文。
 */
int tl_config_seal(const tl_long_config *,const unsigned char identity[32],const unsigned char key[32],
                   const unsigned char nonce[12],unsigned char envelope[836]);
/*
 * 功能：校验 836 字节配置信封头部与身份域，通过 AES-256-GCM 认证解密并解码还原长效配置。
 * 参数：
 *   [1] 输入密文信封缓冲区指针（不可为 NULL）。
 *   [2] 输入信封长度，必须精确等于 TL_CONFIG_ENVELOPE_BYTES（836）。
 *   [3] 预期绑定的 32 字节设备身份摘要（不可为 NULL，不得全零）。
 *   [4] 32 字节（256 位）配置解密主密钥（不可为 NULL，不得全零）。
 *   [5] 输出长效配置结构体指针（不可为 NULL，不得与任一输入参数内存重叠）。
 * 返回值：
 *   0  - 头部核验、GCM 标签验证、解密与配置解码（含 P-256 公钥校验）全部成功；
 *   -1 - 参数非法、长度错误、缓冲区重叠、魔数/身份失配、标签认证失败或明文解码失败。
 * 安全约束：
 *   严禁将未经 GCM 标签校验通过的解密明文提交给上层解码器；所有临时明文、轮密钥与 GCM 状态
 *   在函数返回前强制清零。
 */
int tl_config_open(const unsigned char *,size_t,const unsigned char identity[32],
                   const unsigned char key[32],tl_long_config *);
#endif
