/*
 * 文件实现概述：L2A 层用户凭证信封（v1）的 AES-256-GCM 解密、完整性认证与安全擦除实现。
 * 关键实现细节：
 * 1. 密钥派生：通过回调使用固定域标签 "sealed-user-key/v1"（18 字节）派生 32 字节会话密钥。
 * 2. 算法选型：使用 BearSSL 常量时间 AES-CTR（br_aes_ct_ctr_keys）与常量时间 GHASH
 *    （br_ghash_ctmul32）组合 AES-256-GCM，避免在 MCU 上因查表引入时序侧信道。
 * 3. 50 字节密文切片：[0..11] 12B Nonce、[12..33] 22B 密文（与锁控 0x11 命令负载同构）、
 *    [34..49] 16B GCM 认证标签。
 * 4. AAD 绑定顺序：协议域前缀 "Jagonzn/JG-M01/user/v1" -> 36B requestId -> 命令名 name。
 * 5. 敏感内存清理：无论成功或失败，均在出口通过 volatile 写逐字节擦除密钥、明文缓冲及加密上下文，
 *    失败路径同步擦除输出结构体 request。
 */
#include "jagonzn_lock_seal.h"
#include "bearssl.h"
#include <string.h>

/* 通过 volatile 指针逐字节清零敏感缓冲，防止编译器将“死存储”优化消除。 */
static void wipe(void *data, size_t size)
{ volatile unsigned char *p = data; while (size--) *p++ = 0; }

/*
 * 解封 50 字节密文信封并拆包为 tl_lock_request：
 * 22 字节明文格式（对应锁控 0x11 注册命令）：
 * - data[0]     ：用户编号 user_id（0..255）
 * - data[1]     ：启用/权限标志 enabled
 * - data[2]     ：凭证类型（1 密码用户，2 卡用户），须与命令名严格一致
 * - data[3..6]  ：密码模式为 24 位大端整数（data[3..5]，0..999999）+ 保留字节 data[6]==0；
 *                 刷卡模式为 4 字节卡号 UID
 * - data[7]     ：星期掩码 week_mask
 * - data[8..11] ：周时段配置 week_time[4]
 * - data[12..21]：有效期起止时间 date_time[10]
 */
int tl_lock_seal_open(tl_journal_digest derive, void *context, const char *id, const char *name,
    const unsigned char sealed[50], tl_lock_request *request)
{
    /* 密钥派生域隔离标签，确保解封密钥与日志摘要、来源身份等其他用途严格隔离。 */
    static const unsigned char domain[] = "sealed-user-key/v1";
    br_aes_ct_ctr_keys aes;
    br_gcm_context gcm;
    unsigned char key[32], data[22];
    unsigned operation, number, i;
    int result = TL_LOCK_INVALID;
    if (!request) return result;
    memset(request, 0, sizeof(*request));
    if (!derive || !id || strlen(id) != 36 || !name || !sealed) return result;
    /* 仅开放密码/卡用户注册两类敏感命令，其他命令名一律拒绝。 */
    if (!strcmp(name, "registerPasswordUser")) operation = TL_CTL_PASSWORD;
    else if (!strcmp(name, "registerCardUser")) operation = TL_CTL_CARD;
    else return result;
    /* 从设备密钥材料派生 256 位 AES 密钥；派生失败立即擦除 key 并退出。 */
    memset(key, 0, sizeof(key));
    if (derive(context, domain, sizeof(domain)-1, key)) { wipe(key, sizeof(key)); return result; }
    /* 拷贝 22 字节密文切片（偏移 12..33）准备就地解密，避免修改输入缓冲。 */
    memcpy(data, sealed+12, sizeof(data));
    /* 初始化常量时间 AES-256-GCM 上下文并载入 12 字节 Nonce（偏移 0..11）。 */
    br_aes_ct_ctr_init(&aes, key, sizeof(key));
    br_gcm_init(&gcm, &aes.vtable, br_ghash_ctmul32);
    br_gcm_reset(&gcm, sealed, 12);
    /* 按固定顺序注入三段 AAD，将密文与设备型号协议版本、客户端 requestId 和命令名强绑定。 */
    br_gcm_aad_inject(&gcm, "Jagonzn/JG-M01/user/v1", sizeof("Jagonzn/JG-M01/user/v1")-1);
    br_gcm_aad_inject(&gcm, id, 36); br_gcm_aad_inject(&gcm, name, strlen(name));
    /* 结束 AAD 阶段并执行就地解密（encrypt=0）。 */
    br_gcm_flip(&gcm); br_gcm_run(&gcm, 0, data, sizeof(data));
    /* 先校验 16 字节 GCM 标签（偏移 34..49），再核对明文凭证类型字节防跨命令替换。 */
    if (!br_gcm_check_tag(&gcm, sealed+34) || data[2] != (operation == TL_CTL_PASSWORD ? 1 : 2)) goto done;
    request->operation = operation; request->user_id = data[0]; request->enabled = data[1];
    request->week_mask = data[7]; memcpy(request->week_time, data+8, 4);
    memcpy(request->date_time, data+12, 10);
    if (operation == TL_CTL_CARD) memcpy(request->card, data+3, 4);
    else {
        /* 密码负载采用 24 位大端无符号数编码 6 位十进制 PIN，第 4 字节（data[6]）必须为 0。 */
        number = (unsigned)data[3]<<16 | (unsigned)data[4]<<8 | data[5];
        if (number > 999999 || data[6]) goto done;
        /* 展开为 6 位定长前导零 ASCII 数字（'0'..'9'）供 tl_lock_control_plan 校验编码。 */
        for (i = 6; i; --i) { request->secret[i-1] = (unsigned char)('0'+number%10); number /= 10; }
    }
    result = 0;
done:
    /* 统一以 volatile 擦除所有临时密钥、明文及加解密内部状态；失败时同步清空输出请求。 */
    wipe(key, sizeof(key)); wipe(data, sizeof(data)); wipe(&aes, sizeof(aes)); wipe(&gcm, sizeof(gcm));
    if (result) wipe(request, sizeof(*request));
    return result;
}
