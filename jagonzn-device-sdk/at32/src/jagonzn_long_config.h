/*
 * 文件职责：Jagonzn L3B 受保护配置存储层 —— 长效配置模型、字段校验与 768 字节规范编解码接口。
 *
 * 所属层次与前置依赖：
 * - 属于 L3B 受保护配置存储与启动材料层，供上层认证加密信封（jagonzn_config_envelope）
 *   及安全凭据解析（jagonzn_config_security）模块使用。
 * - 依赖调用方注入生产级 NIST P-256 公钥点合法性校验回调（如 tl_config_p256_point）；
 *   缺失校验回调时严禁接受或解码任何配置。
 *
 * 安全隔离约束：
 * - 本结构仅承载长效连接拓扑、设备标识与信任锚公钥，严禁混入运行时易失状态或秘密材料
 *   （无设备认证 token 明文、无 ready 就绪标志、无 UTC 时间锚点、无随机种子）。
 * - 认证凭据仅通过 credential_ref 间接引用独立受保护存储槽，由运行时单独解析与擦除。
 */
#ifndef TL_LONG_CONFIG_H
#define TL_LONG_CONFIG_H
#include <stddef.h>
#include <stdint.h>
/* 长效配置规范二进制编码的固定字节长度（768 字节，对应信封密文载荷大小）。 */
#define TL_LONG_CONFIG_BYTES 768u
/* 无token、ready、UTC或随机种子；仅引用受保护凭据槽。
 * 所有定长字符串字段均为 NUL 结尾，且首个 NUL 之后的尾随填充字节必须全为 0，
 * 以避免未初始化栈内存泄漏或在编码层夹带隐蔽数据。 */
typedef struct {
 /* 云端连接与设备身份标识文本字段：
  * - hostname[65]       : TLS/MQTT 服务端主机名（RFC 标签语法，最长 64 字符 + NUL）。
  * - project[65]        : 平台项目标识（字母数字开头，允许字母/数字/'-'/'_'，最长 64 字符 + NUL）。
  * - device[65]         : 平台设备标识（同 project 字符约束，最长 64 字符 + NUL）。
  * - client_id[65]      : MQTT 客户端 ID（同 project 字符约束，最长 64 字符 + NUL）。
  * - credential_ref[65] : 受保护凭据槽引用，必须以 "slot:" 开头，后接合法槽标识符（总长含 NUL 65B）。
  * - model[33]          : 物模型版本号，格式为无前导零三段版本号 MAJOR.MINOR.PATCH（每段 0..65535）。 */
 char hostname[65],project[65],device[65],client_id[65],credential_ref[65],model[33];
 /* 网络端点与 CA Subject DN 长度字段：
  * - ip[4]     : 服务端单播 IPv4 地址（禁止 0.x、127.x 回环、>=224 组播/保留及 255 广播段）。
  * - port      : MQTT/TLS 服务端口（非 0）。
  * - time_port : 签名授时服务端口（非 0）。
  * - dn_size   : ca_dn 有效字节长度，合法范围 1..256。 */
 unsigned char ip[4]; uint16_t port,time_port,dn_size;
 /* 密码学信任锚字段：
  * - ca_dn[256]     : 信任锚 CA 的 DER 编码 Subject DN（前 dn_size 字节非全零，剩余尾部全零）。
  * - ca_point[65]   : 信任锚 CA 的 NIST P-256 未压缩公钥点（0x04 || X[32] || Y[32]）。
  * - time_point[65] : 签名时间服务的 NIST P-256 未压缩验签公钥点（0x04 || X[32] || Y[32]）。 */
 unsigned char ca_dn[256],ca_point[65],time_point[65];
} tl_long_config;
/* 由生产密码库核验P-256公钥合法性；缺少验证器不能接受配置。
 * 参数：
 *   point - 65 字节未压缩 P-256 公钥点（首字节须为 0x04）。
 * 返回值：
 *   非 0 - 公钥点在 NIST P-256（secp256r1）曲线上且有效；
 *   0    - 公钥点无效、非曲线点或参数为空。 */
typedef int (*tl_config_point_validator)(const unsigned char point[65]);
/*
 * 功能：完整校验长效配置结构体的字段语法、填充清零、网络边界及双 P-256 公钥点。
 * 参数：
 *   [1] 待校验的长效配置指针（只读，不可为 NULL）。
 *   [2] 生产密码库提供的 P-256 公钥点验证回调（不可为 NULL）。
 * 返回值：
 *   0  - 全部字段与公钥点合法；
 *   -1 - 参数为空、任意字段语法/尾零填充违规、IP/端口非法或公钥点未通过校验。
 * 安全约束：
 *   强制检查所有定长缓冲尾部零填充与 "slot:" 凭据前缀，防止注入非法槽名或隐蔽尾部数据。
 */
int tl_long_config_validate(const tl_long_config *,tl_config_point_validator);
/*
 * 功能：校验长效配置并将其序列化为固定 768 字节规范小端二进制格式（"TLCF" v2）。
 * 参数：
 *   [1] 待编码的长效配置指针（不可为 NULL）。
 *   [2] P-256 公钥点验证回调（不可为 NULL）。
 *   [3] 输出缓冲区指针（不可为 NULL，不得与输入配置结构体内存重叠）。
 *   [4] 输出缓冲区字节长度，必须精确等于 TL_LONG_CONFIG_BYTES（768）。
 * 返回值：
 *   0  - 校验并编码成功；
 *   -1 - 参数无效、长度不等于 768、配置校验失败或输入输出缓冲区重叠。
 * 安全约束：
 *   编码前先将 768 字节输出区整体清零，保证保留字节确定为 0，便于上层认证加密。
 */
int tl_long_config_encode(const tl_long_config *,tl_config_point_validator,unsigned char *,size_t);
/*
 * 功能：将 768 字节规范二进制载荷反序列化为长效配置，并在提交输出前执行全量合法性校验。
 * 参数：
 *   [1] 输入二进制载荷指针（不可为 NULL，应先经上层 AES-GCM 认证解密）。
 *   [2] 输入载荷字节长度，必须精确等于 TL_LONG_CONFIG_BYTES（768）。
 *   [3] P-256 公钥点验证回调（不可为 NULL）。
 *   [4] 输出长效配置结构体指针（不可为 NULL）。
 * 返回值：
 *   0  - 帧头、保留字节与全部业务/密码字段校验通过并已写入输出；
 *   -1 - 参数无效、魔数/版本/长度不符、保留字节非零或字段校验失败。
 * 安全约束：
 *   先在栈上临时结构体中完成解包与全量验证，全部通过后才整体赋值到输出，失败不污染调用方结构体。
 */
int tl_long_config_decode(const unsigned char *,size_t,tl_config_point_validator,tl_long_config *);
#endif
