/*
 * 文件职责：Jagonzn L3B 受保护配置存储层 —— AT32F415 片内 Flash 三分区双页端口适配器接口。
 *
 * 所属层次与片内 Flash 地址规划（每分区固定 2 页 x 1024B = 2KB，与业务页及 sLib 严格隔离）：
 * - 0x08017000..0x08017800（第 92~93 页）：受保护长效配置信封双页（运行时通常以只读初始化）。
 * - 0x08017800..0x08018000（第 94~95 页）：启动早期离线来源缓冲双页。
 * - 0x08018000..0x08018800（第 96~97 页）：加密随机种子演进状态双页。
 *
 * 安全隔离约束：
 * - 不接受外部传入任意 Flash 基址，底层仅允许白名单内的上述三个固定基址，彻底阻断越界访问。
 * - 写使能显式受控（0 只读 / 1 允许擦写），默认应保持只读；写使能不构成业务命令远程改写授权。
 */
#ifndef TL_CONFIG_FLASH_H
#define TL_CONFIG_FLASH_H
#include "jagonzn_config_store.h"
/* 候选预留区两页；尚未授权烧录，不与既有八页业务存储重叠。
 * 对应 AT32F415 主 Flash 第 92~93 页（2KB），存放 836 字节加密长效配置信封。 */
#define TL_CONFIG_FLASH_BASE 0x08017000u
#define TL_CONFIG_FLASH_END  0x08017800u
/* 独立早期来源候选页，仍须由统一迁移审查证明为空及独占。
 * 对应 AT32F415 主 Flash 第 94~95 页（2KB），存放 944 字节早期未联网来源队列快照。 */
#define TL_EARLY_FLASH_BASE 0x08017800u
#define TL_EARLY_FLASH_END 0x08018000u
/* 加密随机种子演进双页区，对应 AT32F415 主 Flash 第 96~97 页（2KB），存放 108 字节加密种子信封。 */
#define TL_SEED_FLASH_BASE 0x08018000u
#define TL_SEED_FLASH_END 0x08018800u
/*
 * 片内 Flash 双页端口上下文结构（必须由下方对应 *_init 函数初始化，严禁手工伪造）：
 * - initialized   : 初始化魔数（0x43464750u），每次读写擦操作均核验以防误用未初始化上下文；
 * - write_enabled : 写权限开关（0 = 仅读，1 = 允许擦除与半字编程）；
 * - base          : 分区物理基址（白名单限定为 TL_CONFIG/EARLY/SEED_FLASH_BASE 三者之一）。
 */
typedef struct { unsigned initialized,write_enabled; uint32_t base; } tl_config_flash_context;
/* 默认只读；非0仅用于已审查的配置写入流程，不是业务指令资格。 */
/*
 * 功能：初始化长效配置双页 Flash 端口（绑定 TL_CONFIG_FLASH_BASE = 0x08017000u）。
 * 参数：
 *   [1] 待初始化的 Flash 端口上下文指针（不可为 NULL，须在端口生命周期内保持有效）。
 *   [2] 写使能标志：0 表示只读模式（启动加载推荐值），1 表示允许擦写；大于 1 直接拒绝。
 *   [3] 输出双页存储端口回调表 tl_config_storage 指针（不可为 NULL）。
 * 返回值：
 *   0  - 初始化成功；
 *   -1 - 参数为空或 allow_write 超过 1。
 * 安全约束：
 *   生成的端口读写范围严格锁定在 [0x08017000, 0x08017800)，且写操作要求半字对齐。
 */
int tl_config_flash_init(tl_config_flash_context *,unsigned allow_write,tl_config_storage *);
/*
 * 功能：初始化早期来源双页 Flash 端口（绑定 TL_EARLY_FLASH_BASE = 0x08017800u）。
 * 参数：
 *   [1] 待初始化的 Flash 端口上下文指针（不可为 NULL）。
 *   [2] 写使能标志：0 表示只读，1 表示允许擦写；大于 1 拒绝。
 *   [3] 输出双页存储端口回调表指针（不可为 NULL）。
 * 返回值：
 *   0  - 初始化成功；
 *   -1 - 参数为空或 allow_write 非法。
 * 安全约束：
 *   读写范围严格锁定在 [0x08017800, 0x08018000)，不得与配置页或主业务日志页交叉。
 */
int tl_early_flash_init(tl_config_flash_context *,unsigned allow_write,tl_config_storage *);
/*
 * 功能：初始化加密随机种子双页 Flash 端口（绑定 TL_SEED_FLASH_BASE = 0x08018000u）。
 * 参数：
 *   [1] 待初始化的 Flash 端口上下文指针（不可为 NULL）。
 *   [2] 写使能标志：0 表示只读，1 表示允许擦写；大于 1 拒绝。
 *   [3] 输出双页存储端口回调表指针（不可为 NULL）。
 * 返回值：
 *   0  - 初始化成功；
 *   -1 - 参数为空或 allow_write 非法。
 * 安全约束：
 *   读写范围严格锁定在 [0x08018000, 0x08018800)，与紧邻的种子计数器区（0x08018800 起）物理隔离。
 */
int tl_seed_flash_init(tl_config_flash_context *,unsigned allow_write,tl_config_storage *);
#endif
