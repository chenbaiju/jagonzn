/*
 * 文件职责：Jagonzn L3B 加密随机种子存储层 —— 基于双页 Flash、AES-256-GCM 与一次性单调计数器的防重放种子存储接口。
 *
 * 所属层次与前置依赖：
 * - 位于 L3B 熵状态演进引擎（jagonzn_entropy_state）与片内 Flash 适配器之间，负责实现
 *   tl_entropy_storage 后端的认证加密持久化、单调计数防回滚及有限步掉电前向恢复；
 * - 依赖 jagonzn_slib_material 提供芯片硬件保护门控、配置根密钥与产线 factory_nonce；
 * - 依赖 jagonzn_config_store 挂载独立种子双页分区（TL_SEED_FLASH_BASE）；
 * - 依赖 tl_seed_counter 提供不可逆硬件单调计数（典型实现为 jagonzn_seed_counter）。
 *
 * 安全边界与防重放不变量：
 * - 每次推进先不可逆消耗单调计数器序号（burn），再以新序号构造唯一 AES-GCM Nonce 封装新种子落盘；
 * - 若烧写计数后、新密文写盘前掉电，下次读取可按计数差值（最多 8 步）从旧密文单向前向追赶恢复；
 * - 运行时绝不自动用 initial_seed 重新初始化或擦除计数器，防止攻击者诱导复位种子回放历史随机序列。
 */
#ifndef TL_SEED_STORE_H
#define TL_SEED_STORE_H
#include "jagonzn_slib_material.h"
#include "jagonzn_config_store.h"
#include "jagonzn_entropy_state.h"
/* counter不得提供擦除/倒退接口；硬件驱动仅允许顺序消耗已审查的空半字。
 * 依赖可信固件及已开启的硬件读保护，不声称抵抗恶意特权固件改写整个Flash。
 *
 * 单调防重放计数器抽象接口（返回 0 表示成功，非 0 表示失败）：
 * - context : 计数器底层驱动上下文（例如 tl_slib_context *）；
 * - read    : 读取当前已不可逆消耗的单调计数值到 *out；
 * - burn    : 核对当前计数值严格等于 expected 后不可逆消耗该槽位，使计数推进至 expected + 1。 */
typedef struct {void *context;int (*read)(void *,uint32_t *);int (*burn)(void *,uint32_t expected);} tl_seed_counter;
/*
 * 加密随机种子持久化存储运行时实例（由 tl_seed_store_init 初始化）：
 * - identity[32]  : 绑定的 32 字节设备配置身份摘要；
 * - page[1024]    : 双页存储读写复用缓冲（由调用方承载在启动工作区中，每次推进结束即强制擦除）；
 * - envelope[108] : 108 字节 "TLSS" 加密种子信封工作缓冲（每次推进结束即强制擦除）；
 * - storage       : 指向独立种子双页区（TL_SEED_FLASH_BASE）的双页存储端口；
 * - counter       : 指向不可逆一次性单调计数器的接口实例。
 */
typedef struct {
 unsigned char identity[32],page[1024],envelope[108];
 tl_config_storage storage;tl_seed_counter counter;
} tl_seed_store;
/*
 * 功能：初始化加密种子存储实例，并将其封装为标准 tl_entropy_storage 后端接口供 tl_entropy_next 调用。
 * 参数：
 *   [1] 待初始化的种子存储实例指针（不可为 NULL，须在熵状态生命周期内保持有效）。
 *   [2] 绑定的 32 字节设备配置身份摘要（不可为 NULL）。
 *   [3] 独立种子双页存储端口指针（不可为 NULL，须已使能写权限且仅指向 TL_SEED_FLASH_BASE）。
 *   [4] 一次性单调计数器接口指针（不可为 NULL，read 与 burn 回调均不可为空）。
 *   [5] 输出 tl_entropy_storage 回调表指针（不可为 NULL，将绑定内部 read_seed 与 advance_seed）。
 * 返回值：
 *   0  - 初始化与接口绑定成功；
 *   -1 - 任一参数或必需回调为空。
 * 安全约束：
 *   本函数仅建立内存绑定，不触碰 Flash 或自动初始化种子；实际读写时均实时复核 sLib 硬件保护状态。
 */
int tl_seed_store_init(tl_seed_store *,const unsigned char identity[32],const tl_config_storage *,const tl_seed_counter *,tl_entropy_storage *);
/* 显式安装辅助，只编码初始密文；运行时read/advance绝不自动初始化或擦counter。
 *
 * 功能：产线/受控安装阶段显式调用的辅助函数，使用 sLib 根材料将 initial_seed 封装为 seq = 0 的 108 字节初始加密种子信封。
 * 参数：
 *   [1] 已校验的 sLib 根安全材料指针（不可为 NULL，其 initial_seed 不得全零）。
 *   [2] 输出 108 字节初始 "TLSS" 加密种子信封缓冲区（不可为 NULL，供安装器写入全新空种子双页分区）。
 * 返回值：
 *   0  - 初始种子信封认证加密成功；
 *   -1 - 参数为空或 initial_seed 全零。
 * 安全约束：
 *   加密密钥由 HMAC-SHA256(config_key, "TL-SEED-ENVELOPE-v1" || identity) 域分离派生，与配置主密钥隔离；
 *   仅用于一次性置备，运行态固件严禁自动调用本函数重置已运行的种子分区。
 */
int tl_seed_initial(const tl_slib_material *,unsigned char out[108]);
#endif
