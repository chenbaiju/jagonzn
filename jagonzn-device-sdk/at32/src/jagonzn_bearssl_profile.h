/*
 * ============================================================================
 * 文件名称: jagonzn_bearssl_profile.h
 * 所属层级: L1 平台协议与安全核心层
 * 模块职责:
 *   封装 Jagonzn AT32 设备端 BearSSL TLS 客户端的最小安全配置剖面，
 *   统一收口协议版本、密码套件、椭圆曲线/签名算法、对称加密与 X.509
 *   证书链校验器初始化，避免各调用方自行拼装不安全或冗余的密码套件。
 * 外部依赖:
 *   - bearssl.h (BearSSL 核心 TLS 引擎与 X.509 最小校验器接口)
 * 可移植性与约束:
 *   - 仅依赖 BearSSL 公开 C API，无平台/芯片硬件耦合，可直接跨 MCU/宿主机移植；
 *   - 遵循 C89/C99 及 ARMCC 5.06 兼容规范，无动态内存分配；
 *   - 安全基线：强制 TLS 1.2，仅启用 P-256 / ECDSA / SHA-256 / AES-128-GCM，
 *     严禁降级或跳过 X.509 服务端证书验证。
 * ============================================================================
 */
#ifndef JAGONZN_BEARSSL_PROFILE_H
#define JAGONZN_BEARSSL_PROFILE_H

#include "bearssl.h"

/*
 * 功能说明:
 *   使用 Jagonzn 最小安全剖面初始化 BearSSL TLS 客户端引擎和 X.509 校验器。
 *   仅启用 TLS 1.2、ECDHE-ECDSA-AES128-GCM-SHA256、P-256/ECDSA/SHA-256，
 *   不跳过 X.509 证书链校验。
 * 参数说明(按声明顺序):
 *   1. client       (br_ssl_client_context *)     : 待初始化的 BearSSL TLS 客户端上下文指针，
 *                                                   函数内部会先执行清零。
 *   2. certificates (br_x509_minimal_context *)   : BearSSL 最小 X.509 证书校验器上下文指针，
 *                                                   调用期间须与 client 保持相同生命周期。
 *   3. anchors      (const br_x509_trust_anchor *): 受信任根证书(Trust Anchor)数组首地址，
 *                                                   须包含至少一个有效的 P-256 ECDSA CA 锚点。
 *   4. count        (size_t)                      : anchors 数组中的信任锚点数量。
 * 返回值:
 *   无返回值 (void)。
 * 调用前置与注意事项:
 *   - 所有指针参数不得为 NULL；
 *   - 调用完成后，上层还需自行配置证书校验时间(br_x509_minimal_set_time)、
 *     TLS I/O 缓冲区(br_ssl_engine_set_buffer)、注入密码学熵并调用
 *     br_ssl_client_reset() 启动握手。
 */
void tl_bearssl_profile(br_ssl_client_context *, br_x509_minimal_context *,
                       const br_x509_trust_anchor *, size_t);

#endif
