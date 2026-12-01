/*
 * 文件职责：Jagonzn L3B 受保护配置存储层 —— NIST P-256 公钥点校验与受保护凭据解析接口。
 *
 * 所属层次与前置依赖：
 * - 位于 L3B 安全存储与启动材料层，连接长效配置模型（jagonzn_long_config）与
 *   硬件保护材料提供者（如 sLib 驱动 jagonzn_slib_material）。
 * - 依赖 BearSSL 椭圆曲线原语完成 P-256 点合法性验证。
 *
 * 安全隔离约束：
 * - 本模块不保存任何持久化密钥或凭据，仅在调用方传入受保护查询回调后完成身份/槽名核验与令牌输出。
 * - 临时凭据记录使用后强制擦除，失败时保证输出 token 缓冲区清零。
 */
#ifndef TL_CONFIG_SECURITY_H
#define TL_CONFIG_SECURITY_H
#include "jagonzn_long_config.h"
/*
 * 功能：利用生产级密码库校验 65 字节未压缩 NIST P-256（secp256r1）公钥点合法性。
 * 参数：
 *   point - 待验证的 65 字节未压缩公钥点（格式 0x04 || X[32] || Y[32]）。
 * 返回值：
 *   1 - 公钥点格式正确、位于 P-256 曲线上且合法；
 *   0 - 指针为空、首字节非 0x04 或未能通过曲线点验证。
 * 安全约束：
 *   用作 tl_config_point_validator 回调，防止无效点攻击或损坏信任锚公钥进入 TLS/授时链路。
 */
int tl_config_p256_point(const unsigned char point[65]);
/*
 * 受保护凭据记录结构（由受保护存储提供者填充，使用完毕后调用方须立即擦除）：
 * - identity[32]  : 该凭据绑定的 32 字节设备配置身份摘要，用于防止跨设备/跨配置混用。
 * - reference[65] : 凭据槽引用名（NUL 结尾，须与 tl_long_config.credential_ref 逐字节一致）。
 * - token[65]     : 64 字符十六进制 ASCII 设备认证令牌 + 尾部 NUL 终止符。
 */
typedef struct {
 unsigned char identity[32];
 char reference[65];
 char token[65];
} tl_credential_record;
/* 提供者必须来自受保护存储；本接口不实现Flash密钥保护。返回0表示取得记录。
 * 参数：
 *   [1] 提供者上下文指针（由调用方透传）；
 *   [2] 待查询的凭据槽引用字符串（例如 "slot:device-main"）；
 *   [3] 输出凭据记录指针。
 * 返回值：
 *   0   - 查询并校验通过，已写入凭据记录；
 *   非0 - 未找到记录、硬件保护门控未通过或读取失败。 */
typedef int (*tl_credential_lookup)(void *,const char *,tl_credential_record *);
/* 失败清除输出，临时秘密总是擦除。身份须由已认证配置的调用方提供。
 *
 * 功能：校验长效配置与设备身份后，按配置中的 credential_ref 从受保护存储解析 64 位十六进制设备令牌。
 * 参数：
 *   [1] 已认证解封的长效配置指针（不可为 NULL，不得与 token 重叠）。
 *   [2] 与配置绑定的 32 字节设备身份摘要（不可为 NULL、不得全零、不得与 token 重叠）。
 *   [3] 受保护凭据查询回调（不可为 NULL）。
 *   [4] 透传给查询回调的上下文指针。
 *   [5] 输出 65 字节缓冲区（接收 64 位十六进制令牌 + NUL，不可为 NULL）。
 * 返回值：
 *   0  - 解析及身份/槽引用/令牌格式校验全部通过，令牌已写入 token；
 *   -1 - 任一参数非法、缓冲区重叠、配置无效、查询失败、身份/槽名失配或令牌非 64 位十六进制。
 * 安全约束：
 *   入口校验通过后先清零输出 token，失败路径不泄露部分数据；栈上临时 tl_credential_record 始终强制擦除。
 */
int tl_config_resolve_credential(const tl_long_config *,const unsigned char identity[32],
                               tl_credential_lookup,void *,char token[65]);
#endif
