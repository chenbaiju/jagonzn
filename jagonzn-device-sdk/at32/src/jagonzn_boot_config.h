/*
 * 文件职责：L3A 自主启动受保护长效配置读写接口头文件。
 * 所属层级：L3A 自主启动配置适配层，桥接双页 Flash 载荷存储原语（jagonzn_config_store.h）
 *           与认证加密配置封装层（jagonzn_config_envelope.h）。
 * 依赖说明：依赖 jagonzn_config_store.h（双页 1KB 原子提交）与 jagonzn_config_envelope.h（836 字节 AEAD 封装）。
 * 安全边界：本模块不持有持久化密钥，也不提供 nonce 计数器；密钥由独立受保护供应器按设备身份临时提供，
 *           使用完毕立即从栈中擦除，认证加密通过后才对外发布明文长效配置与身份。
 */
#ifndef TL_BOOT_CONFIG_H
#define TL_BOOT_CONFIG_H
#include "jagonzn_config_store.h"
#include "jagonzn_config_envelope.h"

/*
 * 回调类型：tl_config_key_provider
 * 功能：根据 32 字节设备身份临时取回 32 字节配置封装密钥。
 * 参数：
 *   1. 第 1 参数（void *）：调用方绑定的密钥供应上下文（如 tl_slib_context *）。
 *   2. 第 2 参数（const unsigned char [32]）：期望匹配的 32 字节设备身份。
 *   3. 第 3 参数（unsigned char [32]）：输出 32 字节对称加密密钥缓冲区。
 * 返回值：0 表示成功取得密钥；非 0 表示拒绝或读取失败。
 * 安全约束：返回0成功；密钥供应器必须独立保护材料并绑定身份，不能从UID推导。
 */
typedef int (*tl_config_key_provider)(void *,const unsigned char identity[32],unsigned char key[32]);

/*
 * 结构体：tl_boot_config_source
 * 用途：描述一个受保护长效配置读写源所需的底层存储接口、身份绑定、密钥供应回调及外部工作缓冲区。
 * 字段说明：
 *   - storage     ：双页 Flash 存储端口指针（读取时可只读，保存时须允许擦写）。
 *   - identity    ：32 字节设备身份摘要，同时绑定双页存储页头与 AEAD 认证关联数据。
 *   - key         ：临时密钥供应回调，加载/保存前调用并在返回前擦除所得密钥。
 *   - key_context ：透传给 key 回调的上下文指针。
 *   - page        ：调用方独占提供的 1024 字节整页工作区，避免在深层调用栈中分配 1KB 缓冲。
 *   - envelope    ：仅 tl_boot_config_save 使用的 836 字节密文封装缓冲区，须由调用方独占且不得与 page 重叠。
 */
typedef struct {
 const tl_config_storage *storage;
 unsigned char identity[32];
 tl_config_key_provider key;void *key_context;
 unsigned char *page; /* 调用方独占1024字节；无需增加深层调用栈。 */
 unsigned char *envelope; /* 保存时独占836字节，与page不重叠。 */
} tl_boot_config_source;

/*
 * 功能：从双页配置存储读出最新有效页，核验载荷长度（固定 836 字节）并调用受保护密钥解封认证长效配置。
 * 参数：
 *   1. 第 1 参数（void *）：指向已配置的 tl_boot_config_source 结构体（与 tl_boot_ports.load 签名兼容）。
 *   2. 第 2 参数（tl_long_config *）：输出解封并验证通过的明文长效配置结构体。
 *   3. 第 3 参数（unsigned char [32]）：输出已验证匹配的 32 字节设备身份。
 * 返回值：0 表示存储校验与 AEAD 认证解封全部成功；-1 表示参数无效、无有效配置页、长度不符、密钥获取失败或验签失败。
 * 调用前置：与tl_boot_ports.load签名兼容；认证成功后才发布配置和身份；调用方须保证 source->page 指向独占 1024B 缓冲。
 */
int tl_boot_config_load(void *,tl_long_config *,unsigned char identity[32]);

/*
 * 功能：将长效配置使用身份绑定密钥与唯一 12 字节 nonce 认证加密为 836 字节密文，再原子写入双页配置存储。
 * 参数：
 *   1. 第 1 参数（tl_boot_config_source *）：配置存储源句柄（storage 须可写，page 1024B 与 envelope 836B 均须非空且不重叠）。
 *   2. 第 2 参数（const tl_long_config *）：待保存的长效配置结构体指针。
 *   3. 第 3 参数（const unsigned char [12]）：本次密封专用的 12 字节随机数（同一密钥下严禁重复使用）。
 * 返回值：0 表示密封并原子提交至双页 Flash 成功；-1 表示参数非法、密钥失败、密封失败或 Flash 写入/回读校验失败。
 * 调用前置：仅限已审查的受控配置写入流程调用；常规自主启动运行期应以只读存储端口加载，不调用本函数。
 */
int tl_boot_config_save(tl_boot_config_source *,const tl_long_config *,const unsigned char nonce[12]);
#endif
