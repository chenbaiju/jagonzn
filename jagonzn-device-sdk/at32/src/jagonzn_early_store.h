/*
 * 文件职责：Jagonzn L3B 早期未联网来源缓冲层 —— 启动早期锁控事件耐久 FIFO 存储接口。
 *
 * 所属层次与前置依赖：
 * - 位于 L3B 受保护存储层，用于在设备上电后、完成联网与可信 UTC 授时之前，安全捕获并
 *   耐久保存锁控板经串口上报的“发生型”关键事件（开锁、试错、异常开门、防拆告警等），
 *   避免启动窗口内断电或延时导致事件丢失。
 * - 底层复用双页原子存储原语（jagonzn_config_store），但必须挂载独立早期分区
 *   （TL_EARLY_FLASH_BASE）并绑定“设备密钥摘要 + 物模型版本”派生的专属身份域。
 *
 * 安全与时间语义约束：
 * - 早期事件发生时可能缺少可信时钟或门磁状态，必须原样保留原始记录；未知发生时间保持未知，
 *   后续导入主队列时绑定的 import_ms 仅用于冻结 UUIDv7 排序时间戳，严禁覆写原始发生 UTC。
 * - 下游必须以完整 (identity, sequence) 幂等耐久接收后才允许确认删除，严禁失败丢弃。
 */
#ifndef TL_EARLY_STORE_H
#define TL_EARLY_STORE_H
#include "jagonzn_config_store.h"
#include "jagonzn_lock_uart.h"
/* 早期队列单页最大容量：29 条（16B 队列头 + 29 * 32B 记录槽 = 944B <= 960B 单页载荷上限）。 */
#define TL_EARLY_LIMIT 29u
/* 队列已满错误码（与通用 -1 区分，便于调用方识别背压而不静默覆盖历史来源）。 */
#define TL_EARLY_FULL (-4)
/* 独立分区及身份域，不能传入配置/业务页端口。身份域须绑定设备及模型。原始UTC不作为可信UTC。
 * 结构体成员说明：
 * - storage      : 绑定的独立双页 Flash 存储端口（TL_EARLY_FLASH_BASE）。
 * - identity[32] : 32 字节早期来源身份域摘要（由 tl_early_domain_parts 绑定设备与模型）。
 * - ready        : 句柄就绪标志（1 正常可用；持久化写入异常时自动清零熔断，避免内存与 Flash 脱节）。
 * - count        : 当前队列中已持久化且尚未确认删除的记录条数（0..TL_EARLY_LIMIT）。 */
typedef struct {
 tl_config_storage storage;
 unsigned char identity[32];
 unsigned ready,count;
} tl_early_store;
/*
 * 单条早期原始来源记录结构：
 * - sequence  : 队列内严格递增的非零 64 位单调序号（从 1 起），与 identity 组成全局幂等键。
 * - raw[16]   : 16 字节原始锁控事件记录（末尾字节 raw[15] 含 CRC-8 校验，原始 UTC 不作篡改）。
 * - sensor    : 来源类型与门态标志（0..4：0 常规事件门态已知，2 常规事件门态未知，4 防拆告警，bit0 门磁事件）。
 * - valid     : 可选扩展字段有效位掩码（0..3，对应 TL_LOCK_PASSWORD_VALID(1) | TL_LOCK_CARD_VALID(2)）。
 * - import_ms : 冻结的 48 位导入 UTC 毫秒时间戳（0 表示尚未绑定；仅用于生成幂等 UUIDv7，不是事件原发生时间）。
 */
typedef struct {uint64_t sequence;unsigned char raw[16];unsigned sensor,valid;uint64_t import_ms;} tl_early_record;
/*
 * 功能：打开或首次初始化早期来源双页耐久队列。
 * 参数：
 *   [1] 待初始化的早期队列句柄指针（不可为 NULL）。
 *   [2] 独立早期双页存储端口指针（不可为 NULL，须已使能写入权限且与配置/业务分区隔离）。
 *   [3] 32 字节早期来源身份域摘要（不可为 NULL，须绑定设备密钥摘要与当前物模型版本）。
 * 返回值：
 *   0  - 打开或首次格式化成功，句柄进入 ready = 1 状态；
 *   -1 - 参数非法、双页已有损坏/冲突数据、非空未知分区拒绝覆盖或首次初始化写入失败。
 * 安全约束：
 *   若双页完全为空（全 0xFF）则初始化 "TES1" 头与起始序号 1；若存在无法识别的非空内容则拒绝自动擦除。
 */
int tl_early_open(tl_early_store *,const tl_config_storage *,const unsigned char identity[32]);
/* 只捕获发生心跳；ACK不导入新启动的命令关联。
 *
 * 功能：解析并过滤启动早期收到的锁控 UART 帧，仅将“发生型”心跳事件（含防拆告警）编码入队。
 * 参数：
 *   [1] 已就绪的早期队列句柄指针（不可为 NULL）。
 *   [2] 已通过串口组帧校验的锁控 UART 帧指针（不可为 NULL）。
 *   [3] 门磁状态是否已知标志（0 未知，1 已知；仅允许 0 或 1）。
 *   [4] 当前已消抖逻辑门态（0 或 1；当 known == 0 时忽略并标注门态未知）。
 * 返回值：
 *   1              - 有效发生事件已编码并持久化入队；
 *   0              - 非心跳命令帧（如 ACK）、无事件发生或 Path 8 非防拆发生态，安全忽略；
 *   TL_EARLY_FULL  - 队列已达 29 条上限，拒绝写入；
 *   其他负数（-1） - 参数非法、心跳帧损坏、编码失败或 Flash 持久化失败。
 * 安全约束：
 *   Path 8 防拆事件仅捕获 occurred == 1 并以 sensor = 4 记录；非防拆事件在门态未知时以 sensor = 2 标记。
 */
int tl_early_frame(tl_early_store *,const tl_uart_frame *,unsigned known,unsigned door);
/*
 * 功能：将一条已编码且带有效 CRC-8 的 16 字节原始锁控事件分配单调序号并持久化追加到队尾。
 * 参数：
 *   [1] 已就绪的早期队列句柄指针（不可为 NULL）。
 *   [2] 16 字节原始事件记录（不可为 NULL，末字节必须通过 Dallas/Maxim CRC-8 校验）。
 *   [3] 可选字段有效位掩码（合法范围 0..3）。
 *   [4] 来源/传感器标记（合法范围 0..4）。
 * 返回值：
 *   1             - 原子持久化追加成功；
 *   TL_EARLY_FULL - 队列已满（29 条），拒绝覆盖；
 *   -1            - 参数非法、CRC-8 校验失败、序号溢出或 Flash 读写失败（失败后置 ready = 0）。
 * 安全约束：
 *   每次操作现从 Flash 读出快照并在栈上组包提交，不常驻 2KB 内存副本，避免内存与 Flash 状态偏离。
 */
int tl_early_push(tl_early_store *,const unsigned char raw[16],unsigned valid,unsigned sensor);
/*
 * 功能：只读查看当前队头（最早一条未确认）的早期原始来源记录。
 * 参数：
 *   [1] 已就绪的早期队列句柄指针（不可为 NULL）。
 *   [2] 输出记录结构体指针（不可为 NULL）。
 * 返回值：
 *   1  - 成功读出队头记录；
 *   0  - 队列当前为空；
 *   -1 - 句柄未就绪、参数为空或底层存储读取/完整性校验失败。
 */
int tl_early_peek(const tl_early_store *,tl_early_record *);
/* 仅在下游按identity+sequence幂等耐久提交后确认；失败不得删除。 */
/* 先持久冻结ID时间戳；只是导入时间，不是原发生时间。
 *
 * 功能：为队头指定序号的记录一次性持久化冻结可信导入 UTC 毫秒时间戳（用于确定性 UUIDv7 生成）。
 * 参数：
 *   [1] 已就绪的早期队列句柄指针（不可为 NULL）。
 *   [2] 预期队头记录的 64 位单调序号（必须精确匹配当前队头）。
 *   [3] 可信 UTC 毫秒时间戳（范围 2024-01-01T00:00:00Z 至 2099-12-31T23:59:59.999Z）。
 * 返回值：
 *   1  - 首次冻结并原子落盘成功；
 *   0  - 该队头记录已冻结过导入时间戳（幂等保持原值，严禁二次改写）；
 *   -1 - 队列未就绪/为空、序号与队头不匹配、时间戳越界或持久化失败。
 * 安全约束：
 *   一旦写入非零 import_ms 即永久不可修改，确保掉电重试导入时派生出完全一致的 UUIDv7。
 */
int tl_early_bind_import(tl_early_store *,uint64_t sequence,uint64_t utc_ms);
/*
 * 功能：确认并原子移除队头指定序号的早期来源记录（严格 FIFO，仅允许确认当前队头）。
 * 参数：
 *   [1] 已就绪的早期队列句柄指针（不可为 NULL）。
 *   [2] 已由下游耐久提交的队头记录序号（必须等于当前队头 sequence）。
 * 返回值：
 *   1  - 已前移剩余队列并原子落盘删除成功；
 *   -1 - 句柄未就绪、队列为空、序号不匹配或 Flash 持久化失败。
 * 安全约束：
 *   调用方必须先确认下游已按 (identity, sequence) 幂等持久化，绝不可在发送前或失败后调用。
 */
int tl_early_confirm(tl_early_store *,uint64_t sequence);
/* 下游以完整身份域+序号幂等，返回1仅表示已耐久接收；0背压，负数失败。
 * 未知发生时间保持未知；不得用导入时钟覆盖原始UTC。
 * 参数：
 *   [1] 下游上下文指针；
 *   [2] 当前早期队列绑定的 32 字节完整身份域摘要；
 *   [3] 待转交的队头早期来源记录指针。 */
typedef int (*tl_early_sink)(void *,const unsigned char identity[32],const tl_early_record *);
/*
 * 功能：按“先查看 -> 下游幂等接收 -> 仅成功后确认删除”两步协议，单次最多排空一条队头记录。
 * 参数：
 *   [1] 已就绪的早期队列句柄指针（不可为 NULL）。
 *   [2] 下游耐久接收回调函数（不可为 NULL）。
 *   [3] 透传给回调的下游上下文指针。
 * 返回值：
 *   1  - 下游耐久接收成功且本地队列已原子确认删除一条记录；
 *   0  - 队列为空，或下游返回 0 表示背压（本地保留该记录待后续重试）；
 *   -1 - 参数为空、读取失败、下游返回负数错误或本地确认落盘失败。
 */
int tl_early_drain_one(tl_early_store *,tl_early_sink,void *);
/*
 * 功能：返回当前早期队列中已持久化且待转交的记录条数。
 * 参数：
 *   [1] 早期队列句柄指针（允许为 NULL）。
 * 返回值：
 *   句柄有效且处于 ready 状态时返回缓存条数（0..29）；否则返回 0。
 */
unsigned tl_early_count(const tl_early_store *);
#endif
