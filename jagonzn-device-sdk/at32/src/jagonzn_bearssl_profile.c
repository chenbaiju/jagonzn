/*
 * ============================================================================
 * 文件名称: jagonzn_bearssl_profile.c
 * 所属层级: L1 平台协议与安全核心层
 * 实现概述:
 *   按最小攻击面与最小 ROM/RAM 占用原则装配 BearSSL TLS 1.2 客户端引擎。
 *   显式只注册项目所需的单一密码套件与常时间(constant-time)密码原语：
 *   - 协议版本: 锁定 TLS 1.2 (min = BR_TLS12, max = BR_TLS12)，禁止降级；
 *   - 密码套件: 仅 BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256；
 *   - 椭圆曲线与签名: P-256 (br_ec_p256_m31) 与 ASN.1 ECDSA 验签 (i31)；
 *   - 对称与认证加密: 常时间 AES-CTR (aes_ct) + 32 位常时间 GHASH (ctmul32) + GCM；
 *   - 证书校验: 绑定 br_x509_minimal，强制校验服务器证书链至受信任 CA 锚点。
 *   此裁剪使链接器仅拉入必要原语，大幅降低 AT32 Flash 体积与栈开销。
 * ============================================================================
 */
#include "jagonzn_bearssl_profile.h"

/*
 * 功能说明:
 *   装配 BearSSL TLS 客户端上下文与 X.509 最小校验器。
 * 参数说明:
 *   - client       : BearSSL TLS 客户端上下文，先清零后注册受限协议与密码原语。
 *   - certificates : BearSSL X.509 校验上下文，用于服务端证书链与域名校验。
 *   - anchors      : 受信任 CA 锚点数组(当前平台由上层传入 P-256 CA 锚点)。
 *   - count        : 信任锚点个数。
 * 安全不变量:
 *   - 仅保留单套件与常时间实现，不引入 RSA、SHA-1、CBC 等冗余或弱算法；
 *   - 必须通过 br_ssl_engine_set_x509() 绑定真实 X.509 校验器，绝不跳过验签。
 */
void tl_bearssl_profile(br_ssl_client_context *client,
                       br_x509_minimal_context *certificates,
                       const br_x509_trust_anchor *anchors, size_t count)
{
    /* 静态常驻单套件表：仅允许 ECDHE-ECDSA + AES-128-GCM + SHA-256 */
    static const uint16_t suites[] =
        {BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256};

    /* 1. 清零客户端上下文并锁定 TLS 1.2 及唯一密码套件 */
    br_ssl_client_zero(client);
    br_ssl_engine_set_versions(&client->eng, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(&client->eng, suites, 1);

    /* 2. 注册握手摘要、TLS 1.2 PRF 及 P-256 / ECDSA 验签实现 */
    br_ssl_engine_set_hash(&client->eng, br_sha256_ID, &br_sha256_vtable);
    br_ssl_engine_set_prf_sha256(&client->eng, br_tls12_sha256_prf);
    br_ssl_engine_set_ec(&client->eng, &br_ec_p256_m31);
    br_ssl_engine_set_ecdsa(&client->eng, br_ecdsa_i31_vrfy_asn1);

    /* 3. 注册记录层常时间 AES-CTR + GHASH(32位) + GCM 收发引擎 */
    br_ssl_engine_set_aes_ctr(&client->eng, &br_aes_ct_ctr_vtable);
    br_ssl_engine_set_ghash(&client->eng, br_ghash_ctmul32);
    br_ssl_engine_set_gcm(&client->eng, &br_sslrec_in_gcm_vtable,
                         &br_sslrec_out_gcm_vtable);

    /* 4. 初始化 X.509 最小校验器(仅允许 SHA-256 + P-256 ECDSA)并挂载到引擎 */
    br_x509_minimal_init(certificates, &br_sha256_vtable, anchors, count);
    br_x509_minimal_set_hash(certificates, br_sha256_ID, &br_sha256_vtable);
    br_x509_minimal_set_ecdsa(certificates, &br_ec_p256_m31,
                             br_ecdsa_i31_vrfy_asn1);
    br_ssl_engine_set_x509(&client->eng, &certificates->vtable);
}
