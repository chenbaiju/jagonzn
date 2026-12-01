/*
 * 文件职责：Jagonzn L3B 硬件保护材料层 —— AT32F415 FAP/sLib 硬件寄存器门控与只读根安全材料提取接口。
 *
 * 所属层次与硬件保护前置（AT32F415 128KB 主 Flash，每页 1KB）：
 * - sLib 指令区基址 0x0801CC00（第 115 页，1KB）：仅允许 CPU 取指执行，禁止总线读出；
 * - sLib 只读数据区基址 0x0801D000（第 116 页，1KB）：存放 288 字节 "TLSV" v2 根安全材料镜像，
 *   配合芯片低/高级读保护（FAP，FLASH->UOB bit1）与 sLib 激活态（FLASH->SLIB_CDR0 bit3）及
 *   精确页范围（start=115, data=116, end=116）防止 SWD/调试口或未保护芯片泄露根密钥。
 *
 * 密钥隔离约束：
 * - 不提供任意 Flash 地址读取接口，每次提取均实时核验芯片保护寄存器与镜像 CRC32；
 * - 公开适配回调 tl_slib_config_key 与 tl_slib_credential 严格按最小权限原则分别只导出
 *   配置主密钥或凭据记录，严禁将 initial_seed 直接暴露给运行时启动熵接口。
 */
#ifndef TL_SLIB_MATERIAL_H
#define TL_SLIB_MATERIAL_H
#include "jagonzn_config_security.h"
/* AT32F415 sLib 受保护指令区基址（主 Flash 第 115 页：0x08000000 + 115 * 1024 = 0x0801CC00）。 */
#define TL_SLIB_CODE_BASE 0x0801CC00u
/* AT32F415 sLib 受保护只读数据区基址（主 Flash 第 116 页：0x08000000 + 116 * 1024 = 0x0801D000）。 */
#define TL_SLIB_DATA_BASE 0x0801D000u
/* sLib 数据区头部存放的 "TLSV" v2 根材料镜像固定长度（288 字节，含尾部 4 字节 CRC-32）。 */
#define TL_SLIB_PROFILE_BYTES 288u
/* 不提供任意地址读取：安装后仍须同时通过RDP、sLib范围及配置身份核对。
 * 数据区只读，初始种子不能用作每次启动种子；须交给演进状态安装器。
 *
 * 结构体成员说明（调用方使用完毕后必须立即通过 volatile 擦除栈/堆副本）：
 * - credential              : 绑定的设备凭据记录（32B identity、"slot:..." reference、64 位十六进制 token）；
 * - config_key[32]          : 256 位长效配置 AES-GCM 主密钥（同时作为种子信封加密密钥的根派生密钥）；
 * - initial_seed[32]        : 256 位产线真随机初始种子（仅供 tl_seed_initial 封装 seq=0 初始密文，严禁直接复用）；
 * - factory_nonce[16]       : 16 字节产线随机 Nonce（前 4 字节参与构成种子信封唯一 AES-GCM Nonce 前缀）；
 * - lock_utc_offset_minutes : 锁控本地时区相对 UTC 偏移分钟数（合法范围 -720..+840）；
 * - owned_pages             : 已审查授权拥有的存储布局标识（固定魔数 0x544C5038u，ASCII "TLP8"）；
 * - clock_uncertainty_ms    : 静态时钟不确定度补偿上限（毫秒，合法范围 0..1000）。 */
typedef struct {
 tl_credential_record credential;
 unsigned char config_key[32],initial_seed[32],factory_nonce[16];
 int32_t lock_utc_offset_minutes;uint32_t owned_pages,clock_uncertainty_ms;
} tl_slib_material;
/*
 * sLib 受控查询适配上下文：保存启动阶段已核定的 32 字节预期设备配置身份，
 * 供 tl_slib_config_key、tl_slib_credential 及 tl_seed_counter_init 复用并执行身份绑定核验。
 */
typedef struct {unsigned char identity[32];} tl_slib_context;
/* 直接适配既有认证配置/凭据接口，不提供初始种子到每次启动熵接口。 */
/*
 * 功能：适配 tl_config_key_provider 回调，按身份核对并从受保护 sLib 数据区提取 32 字节配置主密钥。
 * 参数：
 *   [1] 指向 tl_slib_context 的上下文指针（不可为 NULL，其 identity 须与参数 [2] 一致）。
 *   [2] 预期绑定的 32 字节设备配置身份摘要（不可为 NULL，不得与 key 重叠）。
 *   [3] 输出 32 字节配置主密钥缓冲区（不可为 NULL，入口先行清零）。
 * 返回值：
 *   0  - 硬件保护门控、镜像校验与身份核对均通过，已输出 config_key；
 *   -1 - 参数为空、缓冲区重叠、身份失配或 sLib 保护/镜像验证失败。
 * 安全约束：
 *   仅复制 config_key，绝不导出 initial_seed 或 token；栈上临时完整材料始终立即擦除。
 */
int tl_slib_config_key(void *,const unsigned char identity[32],unsigned char key[32]);
/*
 * 功能：适配 tl_credential_lookup 回调，按凭据槽引用名从受保护 sLib 数据区检索设备凭据记录。
 * 参数：
 *   [1] 指向 tl_slib_context 的上下文指针（不可为 NULL，用于绑定设备身份）。
 *   [2] 待检索的凭据槽引用名字符串（不可为 NULL，65 字节内须含 NUL 且与镜像中 reference 完全一致）。
 *   [3] 输出 tl_credential_record 结构体指针（不可为 NULL，入口先行清零）。
 * 返回值：
 *   0  - 硬件保护、身份与槽引用名全部匹配，已输出凭据记录；
 *   -1 - 参数非法、硬件保护未开启、镜像损坏或槽引用名不匹配。
 * 安全约束：
 *   失败时输出保持全零，栈上临时完整材料始终立即擦除。
 */
int tl_slib_credential(void *,const char *reference,tl_credential_record *);
/*
 * 功能：无预先身份入参地读取并全量校验 sLib 硬件保护状态与 288 字节根安全材料镜像（用于冷启动初次发现根身份）。
 * 参数：
 *   [1] 输出 tl_slib_material 结构体指针（不可为 NULL，入口先行清零）。
 * 返回值：
 *   0  - FAP、sLib 激活态、页范围（115/116/116）、镜像头、字段约束与 CRC32 全部通过；
 *   -1 - 参数为空、芯片未开启必要硬件保护、sLib 范围不符或镜像任意字段/校验失败。
 * 安全约束：
 *   调用方提取完所需字段后须立即使用 volatile 擦除输出结构体，严禁长驻或原样落盘。
 */
int tl_slib_material_load(tl_slib_material *);
/*
 * 功能：在强绑定预期 32 字节设备配置身份的前提下，实时核验硬件保护并读取 288 字节 sLib 根安全材料。
 * 参数：
 *   [1] 预期绑定的 32 字节设备配置身份摘要（不可为 NULL，不得全 0x00 或全 0xFF，不得与输出重叠）。
 *   [2] 输出 tl_slib_material 结构体指针（不可为 NULL，入口先行清零）。
 * 返回值：
 *   0  - 硬件保护门控、身份比对与镜像全量校验均通过；
 *   -1 - 参数非法、缓冲区重叠、身份无效/失配或硬件保护/镜像校验失败。
 * 安全约束：
 *   供运行时密钥提取、种子解密与单调计数器烧写前门控复用；每次调用实时读取硬件状态寄存器。
 */
int tl_slib_material_read(const unsigned char identity[32],tl_slib_material *);
#endif
