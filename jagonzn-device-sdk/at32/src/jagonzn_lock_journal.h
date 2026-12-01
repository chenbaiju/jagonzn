/*
 * 文件职责：L2A 层锁具控制命令持久化去重日志（Flash 双页乒乓日志）接口。
 * 模块关系：向下通过抽象存储接口（tl_journal_storage）独占两页 1KB AT32 内部 Flash
 * （标准布局下属于尾部独占存储页）及设备私钥 HMAC 摘要能力；向上服务于锁控状态机
 * （jagonzn_lock_control，作为 tl_lock_reserve 写前登记回调）和运行时层
 * （jagonzn_lock_runtime），保障命令跨掉电/重启不重复发往锁控板，且不向 Flash
 * 写入任何明文密码或卡号。
 * 掉电安全模型：采用双 1KB 页乒乓交替写入，每页先写数据与 CRC-32 并读回校验，
 * 最后写入 4 字节提交标记并二次读回校验，确保任意时刻掉电至少保留一页完整快照。
 */
#ifndef JAGONZN_LOCK_JOURNAL_H
#define JAGONZN_LOCK_JOURNAL_H
#include "jagonzn_lock_control.h"

/* 单个 Flash 日志页字节数（1KB，与 AT32 内部 Flash 页擦除粒度一致）。 */
#define TL_JOURNAL_PAGE_BYTES 1024
/* 日志最大有效条目容量（15 条 * 64B = 960B，与 16B 页头和 48B 页尾共占 1024B）。 */
#define TL_JOURNAL_LIMIT 15
/* 错误码：双页均损坏（非有效页且非全 0xFF 空白）或双页代次相等/半周歧义。 */
#define TL_JOURNAL_CORRUPT (-11)
/* 错误码：Flash 读/擦/写/回读比对失败，或 HMAC 摘要回调失败；写期失败会冻结日志。 */
#define TL_JOURNAL_IO (-12)

/*
 * 32 字节域隔离摘要回调原型（亦被密文解封模块复用为密钥派生回调）。
 * 安全约束：摘要必须用当前设备私钥材料作域隔离 HMAC，不保存密码计划或裸密码哈希。
 * 参数：
 * - 参数 1（context）：调用方注册的不透明上下文指针。
 * - 参数 2（data）：待计算摘要的输入字节序列指针。
 * - 参数 3（size）：输入字节长度。
 * - 参数 4（out）：输出 32 字节摘要/派生密钥缓冲区。
 * 返回值：0 表示成功，非 0 表示失败。
 */
typedef int (*tl_journal_digest)(void *, const unsigned char *, size_t, unsigned char [32]);

/*
 * 命令日志底层存储与摘要操作表。
 * 字段说明：
 * - read：读取指定逻辑页（页号 0 或 1）的完整 1024 字节，返回 0 表示成功。
 * - erase：擦除指定逻辑页（页号 0 或 1，擦除后呈全 0xFF），返回 0 表示成功。
 * - write：向指定逻辑页的字节偏移处写入给定长度数据，返回 0 表示成功。
 * - digest：计算命令计划 32 字节域隔离 HMAC 指纹的回调，不可为 NULL。
 * - context：透传给 read/erase/write/digest 回调的私有上下文指针。
 */
typedef struct {
    int (*read)(void *, unsigned, unsigned char [TL_JOURNAL_PAGE_BYTES]);
    int (*erase)(void *, unsigned);
    int (*write)(void *, unsigned, unsigned, const unsigned char *, size_t);
    tl_journal_digest digest;
    void *context;
} tl_journal_storage;

/*
 * 单条持久化命令日志条目（对应 Flash 页中每槽 64 字节的有效字段）。
 * 字段说明：
 * - id：命令 UUIDv7（或密文注册请求 requestId）的 16 字节原始二进制表示。
 * - digest：命令完整计划的 32 字节域隔离 HMAC 指纹，用于同 ID 冲突检测。
 * - state：命令持久状态（TL_CTL_PENDING / REPORTED / UNKNOWN / NOT_SENT / RECONCILED）。
 * - result：终态附加值（如开锁次数、延时秒数、TL_CTL_RECEIPT_ONLY 或对账计数）。
 * - operation：锁控操作类型枚举值（TL_CTL_OPEN .. TL_CTL_FACTORY）。
 */
typedef struct {
    unsigned char id[16], digest[32];
    uint32_t state, result, operation;
} tl_journal_entry;

/*
 * 命令日志运行时上下文（内存镜像 + 乒乓页元数据）。
 * 字段说明：
 * - storage：由 tl_lock_journal_open 保存的底层 Flash 与摘要接口表副本。
 * - entries：当前内存镜像中的全部有效日志条目数组（有效前 count 项）。
 * - generation：当前最新有效页的单调代次号（空白初始为 0，落盘后从 1 递增且跳过 0）。
 * - rejected_through_ms：已回收命令的持久时间下界（UTC 毫秒）；凡未在 entries 中命中
 *   且 UUIDv7 时间戳 <= 该下界的命令一律判 TL_CTL_EXPIRED，防止时钟回拨后重执行。
 * - count：当前有效日志条目数量（0..TL_JOURNAL_LIMIT）。
 * - active_page：当前活动有效页编号（0 或 1）；下次写入将切换至 active_page ^ 1。
 * - ready：日志就绪标志（1 正常可用；0 未打开或发生写期 I/O 异常后已熔断冻结）。
 */
typedef struct {
    tl_journal_storage storage;
    tl_journal_entry entries[TL_JOURNAL_LIMIT];
    uint32_t generation;
    uint64_t rejected_through_ms;
    unsigned count, active_page, ready;
} tl_lock_journal;

/*
 * 功能：只读打开双页命令日志，从两个独占 1KB 页中恢复最新有效快照。
 * 说明：两个独占 1KB 页、提交标记最后写；本函数严格只读打开，不初始化/擦除旧记录或旧配置。
 * 若两页均无效但全为 0xFF 空白，则视为首次干净状态并就绪（active_page=1 以便首写落页 0）；
 * 若两页均有效，则通过无符号回绕差值选择代次较新的页面。
 * 参数：
 * - 参数 1（journal）：待初始化的命令日志上下文指针，不可为 NULL。
 * - 参数 2（storage）：底层 Flash 读/擦/写与 HMAC 回调表指针，全部函数指针均须非 NULL。
 * 返回值：
 * - 0：打开并恢复成功（含双页全空干净态）；
 * - TL_LOCK_INVALID（-1）：参数或回调表指针为空；
 * - TL_JOURNAL_IO（-12）：读取任一日志页失败；
 * - TL_JOURNAL_CORRUPT（-11）：双页均损坏且非空白，或双页均有效但代次相等/相差 0x80000000。
 * 调用前置：须在启动阶段、任何锁控命令受理前调用，且设备私钥摘要能力已就绪。
 */
int tl_lock_journal_open(tl_lock_journal *, const tl_journal_storage *);

/*
 * 功能：无状态只读校验单个 1024 字节日志页的魔数、CRC-32、版本号及全部条目完整性。
 * 说明：无状态只读页校验；v2 候选固件可绑定同一 Boot 中的精确共享实现。
 * 参数：
 * - 参数 1（page）：指向长度至少为 TL_JOURNAL_PAGE_BYTES（1024）字节页缓冲区的指针。
 * 返回值：1 表示页面结构与全部条目完全合法；0 表示页头/提交标记/CRC/条目任一校验失败。
 * 调用前置：调用方须确保 page 非 NULL 且可读满 1024 字节。
 */
int tl_lock_journal_page_valid(const unsigned char *);

/*
 * 功能：在发送串口前将新命令（状态置为 TL_CTL_PENDING）持久化登记到命令日志。
 * 说明：签名匹配 tl_lock_reserve；新记录持久落盘并两次读回校验成功才返回 0；
 * 同 ID 同计划返回 1、同 ID 异计划返回冲突拒绝，确保跨重启不重复执行。
 * 参数：
 * - 参数 1（context）：指向已就绪 tl_lock_journal 的 void * 指针。
 * - 参数 2（id）：36 字符规范 UUIDv7 命令 ID（或密文注册请求 requestId）。
 * - 参数 3（plan）：待登记的完整锁控命令计划，仅存储其域隔离 HMAC 指纹与操作码。
 * 返回值：
 * - 0：新条目成功写入非活动页、通过两次回读校验并切换为当前活动页；
 * - 1：日志中已存在同 ID 且同计划的条目（幂等命中，不重复写入）；
 * - TL_CTL_CONFLICT（-9）：同 ID 已存在但计划指纹或操作类型冲突；
 * - TL_CTL_EXPIRED（-7）：未命中且该 ID 时间戳 <= rejected_through_ms；
 * - TL_LOCK_FULL（-2）：日志已达 TL_JOURNAL_LIMIT（15 条）上限；
 * - TL_LOCK_INVALID（-1）：日志未就绪、ID 或计划参数非法；
 * - TL_JOURNAL_IO（-12）：摘要计算或 Flash 擦/写/回读失败（日志将置 ready=0 熔断）。
 * 调用前置：日志已通过 tl_lock_journal_open 打开；调用方仅在返回 0 时才允许发往串口。
 */
int tl_lock_journal_reserve(void *, const char *, const tl_lock_plan *);

/*
 * 功能：将日志中已预留的 PENDING 命令单调推进到终态并持久化。
 * 说明：允许写入的终态为 TL_CTL_REPORTED、TL_CTL_UNKNOWN 或 TL_CTL_NOT_SENT；
 * 若原记录已是终态，则仅当目标状态与结果值完全一致时幂等返回 0，否则返回冲突。
 * 参数：
 * - 参数 1（journal）：已就绪的命令日志上下文指针。
 * - 参数 2（id）：36 字符规范 UUIDv7 命令 ID。
 * - 参数 3（state）：目标终态（不得超过 TL_CTL_NOT_SENT，且不可再次写为 TL_CTL_PENDING）。
 * - 参数 4（result）：终态结果值（如开锁次数、回锁秒数或 TL_CTL_RECEIPT_ONLY）。
 * 返回值：
 * - 0：终态落盘成功，或原已处于相同的终态与结果值；
 * - TL_LOCK_INVALID（-1）：日志未就绪、状态越界、ID 非法或日志中未找到该 ID；
 * - TL_CTL_CONFLICT（-9）：试图将 PENDING 保持为 PENDING，或与既有终态/结果不一致；
 * - TL_JOURNAL_IO（-12）：Flash 落盘或回读校验失败（日志熔断冻结）。
 * 调用前置：该命令须已通过 tl_lock_journal_reserve 登记。
 */
int tl_lock_journal_result(tl_lock_journal *, const char *, unsigned, uint32_t);

/*
 * 功能：将处于 UNKNOWN 状态的未决开锁命令显式转为人工已对账终态（TL_CTL_RECONCILED）。
 * 说明：仅 PC 显式人工对账调用；将 UNKNOWN OPEN 转为非成功的已对账终态，
 * 以便解除未决开锁阻塞，同时保留原 ID 永不重执行。
 * 参数：
 * - 参数 1（j）：已就绪的命令日志上下文指针。
 * - 参数 2（id）：目标开锁命令的 16 字节原始 UUIDv7 二进制标识。
 * - 参数 3（count）：人工对账确认关联的开锁计数值，保存在条目的 result 字段中。
 * 返回值：
 * - 0：对账状态更新并落盘成功；
 * - TL_LOCK_INVALID（-1）：日志未就绪、空指针或未找到该 16 字节 ID；
 * - TL_CTL_CONFLICT（-9）：命中条目不是 TL_CTL_OPEN 或当前状态不是 TL_CTL_UNKNOWN；
 * - TL_JOURNAL_IO（-12）：Flash 落盘或回读校验失败。
 * 调用前置：仅限经过授权的本机 PC 维护对账流程调用，不可由普通业务路径自动触发。
 */
int tl_lock_journal_reconcile_open(tl_lock_journal *, const unsigned char [16], uint32_t);

/*
 * 功能：按命令 ID 与计划指纹在日志中检索历史记录，并执行防冲突与时间下界检查。
 * 参数：
 * - 参数 1（journal）：已就绪的命令日志上下文指针。
 * - 参数 2（id）：36 字符规范 UUIDv7 命令 ID。
 * - 参数 3（plan）：待核验的锁控命令计划，用于计算 HMAC 指纹并与已存记录常量时间比对。
 * - 参数 4（state）：命中时输出已持久化的状态码指针，不可为 NULL。
 * - 参数 5（result）：命中时输出已持久化的结果值指针，不可为 NULL。
 * 返回值：
 * - 1：命中同 ID 且同计划的历史记录，state/result 已填充；
 * - 0：未命中且 ID 时间戳严格大于 rejected_through_ms（属于新命令）；
 * - TL_CTL_CONFLICT（-9）：命中同 ID，但计划指纹或操作类型不一致；
 * - TL_CTL_EXPIRED（-7）：未命中，且 ID 时间戳 <= rejected_through_ms（已过回收线）；
 * - TL_LOCK_INVALID（-1）：参数非法、ID 格式无效或日志未就绪；
 * - TL_JOURNAL_IO（-12）：HMAC 指纹回调失败。
 * 调用前置：日志已成功打开且处于 ready==1 状态。
 */
int tl_lock_journal_find(tl_lock_journal *, const char *, const tl_lock_plan *, unsigned *, uint32_t *);

/*
 * 功能：按当前可信 UTC 时间回收超过 20 秒的过期日志条目，并持久化推进拒绝下界。
 * 说明：超过 20 秒且不再可执行的身份可回收；未决 OPEN（PENDING/UNKNOWN）强制保留，
 * 耐久时间下界（rejected_through_ms）同步推进至 now - 20000，禁止时钟回拨后重执行。
 * 参数：
 * - 参数 1（journal）：已就绪的命令日志上下文指针。
 * - 参数 2（now）：当前可信 UTC 毫秒时间戳，须落在 [2024-01-01, 2099-12-31] 合法区间内。
 * 返回值：
 * - 0：无需回收（下界未前进或无条目被淘汰），或回收后落盘成功；
 * - TL_LOCK_INVALID（-1）：日志未就绪或 now 越界；
 * - TL_JOURNAL_IO（-12）：回收结果落盘失败（日志熔断冻结）。
 * 调用前置：须使用经过校验的可信当前时间调用；通常在日志接近容量上限前按需触发。
 */
int tl_lock_journal_collect(tl_lock_journal *,uint64_t);
#endif
