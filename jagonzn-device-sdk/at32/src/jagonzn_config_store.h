/*
 * 文件职责：Jagonzn L3B 受保护配置存储层 —— 双页 Flash 乒乓原子提交存储原语接口。
 *
 * 所属层次与前置依赖：
 * - 属于 L3B 安全存储通用双页引擎，为三类相互物理隔离的分区提供统一的掉电原子读写能力：
 *   1. 受保护长效配置信封（836B，jagonzn_boot_config / jagonzn_config_envelope）；
 *   2. 早期未联网来源缓冲（944B，jagonzn_early_store）；
 *   3. 加密随机种子演进状态（108B，jagonzn_seed_store）。
 * - 依赖底层提供独占的 2 页 x 1024 字节存储端口（如 jagonzn_config_flash）。
 *
 * 安全隔离与完整性边界：
 * - CRC32 与双页提交字仅用于检测掉电中断与存储位翻转，不提供机密性或抗篡改密码认证；
 *   上层必须校验认证加密信封（AES-GCM）或独立身份域。
 * - 各业务分区必须使用独立物理页与独立身份域，严禁复用既有业务日志页编号。
 */
#ifndef TL_CONFIG_STORE_H
#define TL_CONFIG_STORE_H
#include <stdint.h>
#include <stddef.h>
/* 单个 Flash 逻辑页固定大小（1024 字节，匹配 AT32F415 主 Flash 页擦除粒度）。 */
#define TL_CONFIG_PAGE_BYTES 1024u
/* 单页允许封装的最大上层载荷字节数（1024 - 48B 头部 - 4B CRC32 - 4B 提交字 = 968B，上限取 960B）。 */
#define TL_CONFIG_PAYLOAD_MAX 960u
/* 独立双页端口；调用方须证明布局及保护边界，不复用业务页编号。
 * 回调字段约定（逻辑页编号 page 仅取 0 或 1，返回 0 表示成功，非 0 表示失败）：
 * - context : 底层 Flash/测试桩驱动上下文指针；
 * - read    : 从逻辑页 page 的 offset 处读取 size 字节到 out；
 * - erase   : 整页擦除逻辑页 page 为全 0xFF；
 * - program : 向已擦除逻辑页 page 的 offset 处编程 size 字节（Flash 驱动须保证半字对齐）。 */
typedef struct {
 void *context;
 int (*read)(void *, unsigned, unsigned, void *, size_t);
 int (*erase)(void *, unsigned);
 int (*program)(void *, unsigned, unsigned, const void *, size_t);
} tl_config_storage;
/* 双页载荷原语：配置调用方仅保存受保护长效封装，早期来源使用独立分区/身份域。
 * 不得原样持久化RAM配置、可信UTC锚点或随机种子。
 * CRC只检测损坏，不提供身份认证或凭据加密；上层必须验证封装。 */
/*
 * 功能：扫描双页存储，校验魔数/版本/身份域/尾部 0xFF/CRC32/提交字，按代际选出最新有效页。
 * 参数：
 *   [1] 双页存储端口指针（不可为 NULL，read/erase/program 回调须齐全）。
 *   [2] 预期绑定的 32 字节身份域摘要（不可为 NULL，不得与 page 缓冲重叠）。
 *   [3] 输出 1024 字节整页缓冲区（不可为 NULL，成功时 [12..15] 为小端载荷长度，[48..] 为载荷本体）。
 *   [4] 输出最新有效页所属槽位编号指针（不可为 NULL，写入 0 或 1）。
 * 返回值：
 *   1  - 找到并读出最新有效页，已写入 page 与 *slot；
 *   0  - 两页均无匹配该身份的有效记录（可能为空页、旧版或异域数据）；
 *   -1 - 参数非法、缓冲区重叠、底层读失败，或二次头部重读发现并发改写；
 *   -2 - 两页均有效但代际号冲突（代际相等或模 2^32 差值恰好为 0x80000000 无法比较先后）。
 * 安全约束：
 *   选出有效页后会二次重读前 48 字节头部比对，降低并发修改风险；调用方仍须保证底层独占访问。
 */
int tl_config_load(const tl_config_storage *, const unsigned char identity[32],
                   unsigned char page[1024], unsigned *slot);
/*
 * 功能：将上层载荷以双页乒乓与尾部提交字（COMMIT）方式原子持久化到另一页。
 * 参数：
 *   [1] 双页存储端口指针（不可为 NULL，且底层须已授权写使能）。
 *   [2] 绑定的 32 字节身份域摘要（不可为 NULL，不得与 scratch 重叠）。
 *   [3] 待持久化载荷指针（不可为 NULL，不得与 scratch 重叠）。
 *   [4] 待持久化载荷长度，合法范围 1..TL_CONFIG_PAYLOAD_MAX（1..960 字节）。
 *   [5] 调用方提供的 1024 字节临时组页与回读缓冲区（不可为 NULL）。
 * 返回值：
 *   1  - 新页擦除、编程、分段回读校验、提交字落盘及整页终验全部成功；
 *   -1 - 参数非法、缓冲区重叠、擦除/编程/读校验失败；
 *   -2 - 现有双页存在代际冲突（拒绝覆写以保留现场）；
 *   -3 - 两页均无有效记录但存在非 0xFF 字节（拒绝将非空未知存储当作首次初始化自动擦除）。
 * 安全约束：
 *   先擦写目标页 [0..1019] 并分块回读核对逐字节一致后，才最后单独编程 [1020..1023] 提交字；
 *   任一步骤掉电均不会破坏另一页上的上一代有效提交。
 */
int tl_config_save(const tl_config_storage *, const unsigned char identity[32],
                   const void *envelope, size_t size, unsigned char scratch[1024]);
#endif
