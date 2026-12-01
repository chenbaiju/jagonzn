/*
 * 文件职责：L2A 层锁具控制命令计划生成、串行在途执行、幂等缓存与串口回包状态机接口。
 * 模块关系：向下依赖 jagonzn_lock_uart 完成网口->锁控线帧编解码与心跳/回复帧结构定义，
 * 并通过调用方注入的回调（tl_lock_reserve / tl_lock_emit / tl_lock_clock）与命令日志
 * （jagonzn_lock_journal，负责 Flash 持久登记）及硬件 UART 发送解耦；向上供锁控运行时
 * （jagonzn_lock_runtime）受理平台下行命令、观测串口回复与驱动超时收敛。
 * 核心安全语义：写前持久预留、严禁串口发送失败重试、单在途串行控制、无事务号回包 taint 隔离、
 * 15 秒命令新鲜度窗口，以及可选 JT808 式门磁跃迁确认窗口（TL_DOOR_CONFIRMATION）。
 */
#ifndef JAGONZN_LOCK_CONTROL_H
#define JAGONZN_LOCK_CONTROL_H
#include "jagonzn_lock_uart.h"

/*
 * 支持的锁控板下行操作类型枚举（对应封闭 UART 命令集合）：
 * - TL_CTL_OPEN（0）           ：远程开锁（命令 0x02，负载 2B：{1, 1}）
 * - TL_CTL_CLOSE（1）          ：远程关锁（命令 0x02，负载 2B：{1, 0}）
 * - TL_CTL_READ_DELAY（2）     ：读取自动回锁延时（命令 0x09，负载 3B：{0, 1, 0}；唯一只读不写日志操作）
 * - TL_CTL_SET_DELAY（3）      ：设置自动回锁延时秒数（命令 0x09，负载 3B：{1, 1, sec}）
 * - TL_CTL_CANCEL_ALARM（4）   ：取消锁控报警（命令 0x0A，负载 1B：{2}）
 * - TL_CTL_BUZZER（5）         ：蜂鸣器控制（命令 0x04，负载 1B：{op}）
 * - TL_CTL_VOICE（6）          ：语音播报（命令 0x07，负载 1B：{voiceId}）
 * - TL_CTL_PASSWORD（7）       ：注册密码用户（命令 0x11，负载 22B，类型 1，6 位 PIN 编为 24 位大端）
 * - TL_CTL_CARD（8）           ：注册刷卡用户（命令 0x11，负载 22B，类型 2，4 字节卡号）
 * - TL_CTL_REMOVE_PASSWORD（9）：删除密码用户（命令 0x12，负载 2B：{1, userId}）
 * - TL_CTL_REMOVE_CARD（10）   ：删除刷卡用户（命令 0x12，负载 2B：{2, userId}）
 * - TL_CTL_TIME（11）          ：锁控授时（命令 0x03，负载 6B：年[2000起]/月/日/时/分/秒）
 * - TL_CTL_FACTORY（12）       ：恢复出厂设置（命令 0x08，负载 1B：{1}）
 * - TL_CTL_OPERATION_COUNT（13）：操作总数边界哨兵，不代表具体命令。
 */
enum {
    TL_CTL_OPEN = 0, TL_CTL_CLOSE, TL_CTL_READ_DELAY, TL_CTL_SET_DELAY,
    TL_CTL_CANCEL_ALARM, TL_CTL_BUZZER, TL_CTL_VOICE, TL_CTL_PASSWORD,
    TL_CTL_CARD, TL_CTL_REMOVE_PASSWORD, TL_CTL_REMOVE_CARD, TL_CTL_TIME,
    TL_CTL_FACTORY, TL_CTL_OPERATION_COUNT
};

/* 锁控专用错误码（接续 jagonzn_lock_uplink.h 的 -1..-4）。 */
/* 保留的未核验操作错误码（当前命令默认开放，兼容历史接口定义）。 */
#define TL_CTL_UNVERIFIED (-5)
/* 锁控串行通道忙：当前已有另一条在途命令尚未终结，拒绝并发下发。 */
#define TL_CTL_BUSY (-6)
/* 命令过期或时钟异常：签发时间早于启动时刻、超前超过时钟不确定度或超出 15 秒窗口。 */
#define TL_CTL_EXPIRED (-7)
/* 发送前持久登记回调缺失或写 Flash 日志失败，严禁继续发送串口。 */
#define TL_CTL_PERSIST_FAILED (-8)
/* 相同 commandId 但对应的操作类型或计划负载与已登记记录不一致。 */
#define TL_CTL_CONFLICT (-9)
/* RAM 内存执行缓存最大槽位数（最多保存 8 条近期命令执行记录）。 */
#define TL_CTL_CACHE_SIZE 8

/*
 * 回复污染（taint）隔离位掩码：
 * 无事务号回包一旦存在未决前序（超时 UNKNOWN 或重启恢复未决历史），
 * 不用等待若干毫秒就假定歧义消失，而是在本启动周期持续屏蔽对应通道的回包采信：
 * - TL_CTL_TAINT_ACK（bit 0）   ：屏蔽 0xA2 通用 ACK（所有未决操作均触发）；
 * - TL_CTL_TAINT_DELAY（bit 1） ：屏蔽 0x09 延时读/写回复（仅 READ/SET_DELAY 未决触发）；
 * - TL_CTL_TAINT_CANCEL（bit 2）：屏蔽 0x0A 取消报警回复（仅 CANCEL_ALARM 未决触发）。
 */
#define TL_CTL_TAINT_ACK 1u
#define TL_CTL_TAINT_DELAY 2u
#define TL_CTL_TAINT_CANCEL 4u

/*
 * 仅接收回执结果标记（ASCII "TLR1"）：
 * UNKNOWN 结果附带接收事实，不代表动作成功；区分真正未决串口（result=0）与已接收但效果未知。
 */
#define TL_CTL_RECEIPT_ONLY 0x544C5231u
/* 旧锁控不返回远程Path时的显式兼容资格；不属于可下发操作，默认关闭。 */
#define TL_CTL_LEGACY_REMOTE_IDLE (1u<<13)
/* 本板Path8发生通知资格；不提供恢复状态语义。 */
#define TL_CTL_TAMPER_NOTICE (1u<<14)

/*
 * 锁控协议参数合同结构：
 * 保留布局兼容字段；命令默认开放，参数边界及编码成功均不等同真实动作完成。
 * 字段说明：
 * - verified_operations：操作与扩展资格位图（高位的 LEGACY_REMOTE_IDLE / TAMPER_NOTICE 由运行时读取）。
 * - delay_min / delay_max：历史保留的回锁延时范围兼容字段。
 * - buzzer_values：历史保留的蜂鸣器允许值位图兼容字段。
 * - voices：历史保留的语音编号白名单位图兼容字段。
 */
typedef struct {
    uint32_t verified_operations;
    unsigned delay_min, delay_max;
    uint32_t buzzer_values;
    unsigned char voices[32];
} tl_lock_protocol;

/*
 * 高层锁控命令请求输入结构（供 tl_lock_control_plan 映射为原始 UART 负载）。
 * 字段说明：
 * - operation：目标操作枚举（TL_CTL_OPEN .. TL_CTL_FACTORY）。
 * - argument：单字节标量参数（SET_DELAY 秒数、BUZZER 动作码、VOICE 语音编号，范围 0..255）。
 * - user_id：用户编号（密码/卡用户注册与删除，范围 0..255）。
 * - enabled：用户启用/权限字节（注册用户时使用，范围 0..255）。
 * - week_mask：周生效掩码字节（注册用户时使用，范围 0..255）。
 * - secret：6 位十进制 ASCII 密码字符（'0'..'9'，TL_CTL_PASSWORD 时使用）。
 * - card：4 字节卡号（TL_CTL_CARD 时使用）。
 * - week_time：4 字节周时段起止时间（注册用户时原样拷贝至负载偏移 8..11）。
 * - date_time：10 字节有效期起止日期时间（注册用户时原样拷贝至负载偏移 12..21）。
 * - calendar：6 字节锁控日历时间（年[2000为基点]/月/日/时/分/秒，TL_CTL_TIME 时使用）。
 */
typedef struct {
    unsigned operation, argument, user_id, enabled, week_mask;
    unsigned char secret[6], card[4], week_time[4], date_time[10], calendar[6];
} tl_lock_request;

/*
 * 已封口的锁控下行命令计划（与底层 UART 帧一一对应）。
 * 字段说明：
 * - operation：操作类型枚举（TL_CTL_OPEN .. TL_CTL_FACTORY）。
 * - command：锁控板 UART 命令码（如 0x02、0x03、0x09、0x11 等）。
 * - size：payload 有效字节长度（1..22）。
 * - payload：已编码的锁控板命令负载字节数组（密码用户负载含敏感编码，调用方用毕应擦除）。
 */
typedef struct {
    unsigned operation, command, size;
    unsigned char payload[22];
} tl_lock_plan;

/*
 * 功能：将高层锁控请求封闭映射为锁控板原 UART 下行计划（tl_lock_plan）。
 * 说明：封闭操作到原 UART 负载，不读取旧 Flash 配置，不执行旧同步重试函数。
 * 参数：
 * - 参数 1（protocol）：锁控协议参数合同指针，不可为 NULL（保留兼容性校验）。
 * - 参数 2（r）：已校验字段的高层请求结构指针，不可为 NULL。
 * - 参数 3（out）：输出计划结构指针，入口先清零，失败保持全 0，不可为 NULL。
 * 返回值：0 映射成功；TL_LOCK_INVALID（-1）空指针、操作码越界、单字节参数 >255 或密码非 6 位数字。
 * 调用前置：对于密码/卡注册，r 应来自 tl_lock_seal_open 解封；对于授时，calendar 须已按 2000 年基点换算。
 */
int tl_lock_control_plan(const tl_lock_protocol *, const tl_lock_request *, tl_lock_plan *);

/*
 * 命令执行与日志持久化生命周期状态枚举：
 * - TL_CTL_PENDING（0）   ：已持久登记（或刚占槽），等待串口确认或门磁跃迁，尚未终结；
 * - TL_CTL_REPORTED（1）  ：已观测到明确事实证据（如开锁计数增长/门磁跃迁/读回匹配），事实终态；
 * - TL_CTL_UNKNOWN（2）   ：超时、串口发送报错或仅收到接收回执而无法确认物理结果，未知终态；
 * - TL_CTL_NOT_SENT（3）  ：已在日志预留但落盘后二次新鲜度过期未发送串口，未发送终态（仅日志使用）；
 * - TL_CTL_RECEIVED（4）  ：RAM 中标记已收到无物理确认语义的正向回执（运行时将其落盘为 UNKNOWN+RECEIPT_ONLY）；
 * - TL_CTL_RECONCILED（5）：仅限 PC 人工对账将 UNKNOWN OPEN 转化的非成功已对账终态（仅日志使用）。
 */
enum { TL_CTL_PENDING = 0, TL_CTL_REPORTED = 1, TL_CTL_UNKNOWN = 2, TL_CTL_NOT_SENT = 3, TL_CTL_RECEIVED = 4,
       TL_CTL_RECONCILED = 5 };

/*
 * 单条命令在 RAM 缓存中的执行追踪槽。
 * 字段说明：
 * - command_id：36 字符规范 UUIDv7 命令标识（含结尾 '\0'）。
 * - plan：本条命令对应的完整下行计划，用于同 ID 回放时的冲突校验与回包匹配。
 * - baseline_count：命令下发瞬间锁控心跳的累计开锁次数基线，用于判定远程开锁计数增长。
 * - started_tick：命令占槽发送时的毫秒单调时基（ms），用于确认窗口超时计算。
 * - state：当前执行状态（TL_CTL_PENDING / REPORTED / UNKNOWN / RECEIVED）。
 * - controller_ack：ACK 进度（0 未收、1 已收正向 ACK、2 收到负 ACK 或关联失效、3 已触发延时读回）；
 *   ACK为0/1/2/3；OPEN兼容路径首次计数帧后保存该帧有效UTC（>=1704067200），避免新增每槽RAM。
 * - observation：复用观测联合体——未终态保存发送 UTC 秒（授时保存原命令目标 UTC 秒）；
 *   终态解释为事实结果值（如 OPEN 的 unlock_count、READ/SET_DELAY 的秒数）。
 */
typedef struct {
    char command_id[37];
    tl_lock_plan plan;
    uint32_t baseline_count, started_tick;
    /* ACK为0/1/2/3；OPEN兼容路径首次计数帧后保存该帧有效UTC，避免新增每槽RAM。 */
    unsigned state, controller_ack;
    /* 未终态保存发送UTC秒（授时为原命令目标UTC）；终态解释为事实结果。 */
    union { uint32_t started_utc, result_value; } observation;
} tl_lock_execution;

/*
 * 锁控命令调度器与串口回包状态机上下文。
 * 字段说明：
 * - entries：RAM 执行缓存数组（最多 TL_CTL_CACHE_SIZE = 8 条）。
 * - count：entries 中已占用的有效槽位数量（0..8）。
 * - active：当前在途命令的 1 基槽位索引（0 表示无在途命令，1..count 指向 entries[active - 1]）。
 * - boot_ms：本次启动可信时间下界（UTC 毫秒），所有命令签发时间必须严格晚于 boot_ms。
 * - clock_uncertainty_ms：允许的时钟同步不确定度（ms，上限 1000），容忍命令时间戳小幅超前。
 * - reply_taint：无事务号回复通道污染位图（TL_CTL_TAINT_ACK / DELAY / CANCEL 组合）。
 * - tx_frames / tx_bytes / tx_last（仅开启 TL_TX_DIAGNOSTICS 时存在）：
 *   仅诊断统计：命令 UART 写尝试次数、累计字节数及末次命令码[7:0]|帧长[15:8]|低16位tick[31:16]，不含载荷。
 */
typedef struct {
    tl_lock_execution entries[TL_CTL_CACHE_SIZE];
    unsigned count, active;
    uint64_t boot_ms;
    unsigned clock_uncertainty_ms;
    uint32_t reply_taint;
#ifdef TL_TX_DIAGNOSTICS
    /* 仅诊断：命令UART写尝试次数/字节及末次命令、长度、低16位tick；不含载荷。 */
    uint32_t tx_frames, tx_bytes, tx_last;
#endif
} tl_lock_control;

/*
 * 发送前持久化预留回调原型：
 * reserve 须在任何 UART 写之前持久登记命令 ID 和完整计划指纹；返回非 0 视为失败并禁止发送。
 * 参数：参数 1 context，参数 2 36 字符 commandId，参数 3 完整计划 plan；返回 0 成功。
 */
typedef int (*tl_lock_reserve)(void *, const char *, const tl_lock_plan *);
/*
 * 底层串口单次发送回调原型：
 * emit 失败（返回非 0）也不能重试，因串口可能已发出部分字节，状态机将直接标为 UNKNOWN。
 * 参数：参数 1 context，参数 2 已编码 UART 帧字节，参数 3 帧总长度；返回 0 成功。
 */
typedef int (*tl_lock_emit)(void *, const unsigned char *, size_t);
/*
 * 可选高精度时钟二次读取回调原型：
 * 用于 Flash 持久登记之后、UART 写入之前重新获取当前 UTC 毫秒并更新单调 ticks，防止擦写耗时导致过期发送。
 * 参数：参数 1 context，参数 2 输出当前单调毫秒 ticks；返回值：当前 UTC 毫秒时间戳。
 */
typedef uint64_t (*tl_lock_clock)(void *, uint32_t *);

/*
 * 功能：校验规范 UUIDv7 命令 ID 格式并提取其内置的 48 位 UTC 毫秒签发时间。
 * 参数：
 * - 参数 1（id）：待解析的 36 字符规范 UUIDv7 字符串。
 * - 参数 2（time）：输出提取到的 UTC 毫秒时间戳指针，不可为 NULL。
 * 返回值：0 解析成功；非 0（-1）表示 time 为 NULL 或 id 不是合法 UUIDv7。
 * 调用前置：无。
 */
int tl_lock_command_time(const char *, uint64_t *);

/*
 * 功能：初始化锁控命令调度器上下文并设定本次启动的 UTC 毫秒基准下界。
 * 参数：
 * - 参数 1（control）：待初始化的调度器指针（为 NULL 时安全无操作）。
 * - 参数 2（boot）：本次启动可信 UTC 毫秒下界（须 >= 2024-01-01，通常已叠加时钟不确定度）。
 * 返回值：无。
 * 调用前置：须在受理任何下行命令或注入重启历史污染前调用。
 */
void tl_lock_control_init(tl_lock_control *, uint64_t);

/*
 * 功能：按操作类型置位无事务号回复通道的污染隔离掩码（reply_taint）。
 * 说明：保留原执行 UNKNOWN，仅隔离不能关联的新旧回包；也用于重启装载耐久未决历史。
 * 参数：
 * - 参数 1（control）：锁控调度器指针（为 NULL 时安全无操作）。
 * - 参数 2（operation）：发生不确定状态的操作枚举值（全操作均污染 ACK；延时另污染 DELAY；
 *   取消报警另污染 CANCEL）。
 * 返回值：无。
 * 调用前置：调度器已初始化；通常由超时轮询或启动恢复扫描未决日志条目时调用。
 */
void tl_lock_control_uncertain(tl_lock_control *, unsigned);

/*
 * 功能：发起一条锁控命令执行（无落盘后二次时钟复核的简化入口，内部转调 begin_checked 且 clock=NULL）。
 * 说明：返回缓存下标 + 1；同 ID 同计划回放直接返回已有槽位，不再 reserve/emit。
 * ID 时间限定在启动时刻之后且距当前不超过 15 秒。
 * 参数：
 * - 参数 1（control）：锁控调度器上下文指针。
 * - 参数 2（id）：36 字符规范 UUIDv7 命令 ID。
 * - 参数 3（plan）：已由 tl_lock_control_plan 生成的命令计划。
 * - 参数 4（now）：当前可信 UTC 毫秒时间戳。
 * - 参数 5（ticks）：当前毫秒级单调时基（ms）。
 * - 参数 6（count）：当前锁控心跳的基线开锁计数（baseline_count）。
 * - 参数 7（reserve）：写串口前持久登记回调（除 TL_CTL_READ_DELAY 外必须非 NULL）。
 * - 参数 8（emit）：底层串口发送回调，必须非 NULL。
 * - 参数 9（context）：透传给 reserve/emit 的上下文指针。
 * 返回值：
 * - >=1：成功或幂等命中的缓存槽位 1 基下标（对应 control->entries[ret - 1]，须检查其 state 是否为 UNKNOWN）；
 * - TL_LOCK_INVALID（-1）：参数、计划或 UUIDv7 非法；
 * - TL_LOCK_FULL（-2）：RAM 执行缓存已满（8 槽）；
 * - TL_CTL_BUSY（-6）：已有其他在途命令尚未完成；
 * - TL_CTL_EXPIRED（-7）：时钟非法、早于 boot_ms 或超过 15 秒新鲜窗口；
 * - TL_CTL_PERSIST_FAILED（-8）：reserve 缺失或持久化登记失败（未发串口）；
 * - TL_CTL_CONFLICT（-9）：RAM 缓存中存在同 ID 但计划不同的记录。
 * 调用前置：control 已初始化；若存在长耗时 Flash 擦写，优先使用 tl_lock_control_begin_checked。
 */
int tl_lock_control_begin(tl_lock_control *, const char *, const tl_lock_plan *,
                          uint64_t, uint32_t, uint32_t, tl_lock_reserve, tl_lock_emit, void *);

/*
 * 功能：发起一条锁控命令执行，并在持久登记之后、写串口之前执行二次时钟新鲜度复核。
 * 说明：严格按“查 RAM 幂等/冲突 -> 首次新鲜度检查 -> 并发/满槽检查 -> UART 编码 ->
 * 写前持久 reserve -> 二次时钟新鲜度检查 -> 先占槽后 emit”顺序执行，防止 Flash 擦写耗时
 * 导致过期命令仍被发往锁控板。
 * 参数：
 * - 参数 1（control）：锁控调度器上下文指针。
 * - 参数 2（id）：36 字符规范 UUIDv7 命令 ID。
 * - 参数 3（plan）：已由 tl_lock_control_plan 生成的命令计划。
 * - 参数 4（now）：首次检查使用的当前可信 UTC 毫秒时间戳。
 * - 参数 5（ticks）：首次检查使用的当前单调毫秒时基（ms）。
 * - 参数 6（count）：当前锁控心跳的基线开锁计数（baseline_count）。
 * - 参数 7（reserve）：发送前持久登记回调（非只读命令必传）。
 * - 参数 8（emit）：底层串口发送回调，必传；若返回非 0 则将已占槽置为 TL_CTL_UNKNOWN 且不重试。
 * - 参数 9（clock）：可选的二次读取时钟回调（非 NULL 时在 reserve 成功后重新读取 now 与 ticks 复核 15 秒窗口）。
 * - 参数 10（context）：透传给 reserve/emit/clock 的上下文指针。
 * 返回值：与 tl_lock_control_begin 相同（>=1 为 1 基槽位下标，负数为具体拒绝错误码）。
 * 调用前置：control 已初始化且上层已完成 Flash 日志级去重与业务前置校验（如门态/发件箱余量）。
 */
int tl_lock_control_begin_checked(tl_lock_control *, const char *, const tl_lock_plan *,
    uint64_t, uint32_t, uint32_t, tl_lock_reserve, tl_lock_emit, tl_lock_clock, void *);

/*
 * 功能：向当前在途命令喂入一帧已校验的锁控板上行帧，推进命令确认状态机。
 * 说明：返回 1 为事实终态（TL_CTL_REPORTED），2 仅为接收回执（TL_CTL_RECEIVED），
 * 3 要求调用方发起一次只读延时读回（命令 0x09）；普通 0xA2 不直接生成 SUCCESS。
 * 授时等后续心跳 UTC 对齐，设延时等读回值匹配；其他指令的接收阶段结束时物理结果仍未知。
 * 若编译开启 TL_DOOR_CONFIRMATION，OPEN/CLOSE 仅用 0xA2 记录接收事实，由运行层门磁跃迁完结。
 * 参数：
 * - 参数 1（control）：锁控调度器上下文指针。
 * - 参数 2（frame）：已通过 tl_lock_uart_frame_byte 校验的上行帧指针。
 * - 参数 3（now）：当前毫秒级单调时基（ms），用于确认窗口超时判定与授时经过秒数换算。
 * 返回值：
 * - 1：在途命令达成明确事实终态，active 已清 0，结果保存在 entry->observation.result_value；
 * - 2：在途命令仅达成接收回执（state=TL_CTL_RECEIVED），active 已清 0，上层应按 UNKNOWN+RECEIPT_ONLY 落盘；
 * - 3：SET_DELAY 需要调用方发送一次只读 0x09 查询帧复核；
 * - 0：继续等待（无在途命令、通道被 taint 屏蔽、已超时转 UNKNOWN、或当前帧未使命令终结）。
 * 调用前置：每收到一帧锁控上行有效帧即由运行层按序喂入。
 */
int tl_lock_control_observe(tl_lock_control *, const tl_uart_frame *, uint32_t);

/*
 * 功能：旧锁控远程开锁兼容检测——在无 Path 1 回报的锁控板上，识别正向 ACK 后的两帧单次计数增长。
 * 说明：只识别成功 0xA2(0) 后的连续两帧空闲心跳（Path=0/Sta=0）且 unlock_count == baseline_count + 1
 * 并伴随 UTC 前进 1..2 秒；调用方须先耐久登记关联开锁来源再完成命令。
 * 参数：
 * - 参数 1（control）：锁控调度器上下文指针。
 * - 参数 2（h）：已解码的锁控心跳结构指针。
 * - 参数 3（now）：当前毫秒级单调时基（ms），用于核验是否仍在确认窗口内。
 * 返回值：
 * - 1：满足两帧单次计数递增关联条件，允许调用方生成关联远程开锁记录并完结命令；
 * - 0：未满足条件、仅观测到首帧（已借用 controller_ack 记下首帧 UTC）或因异常事件撤销关联资格。
 * 调用前置：仅在启用 TL_CTL_LEGACY_REMOTE_IDLE 资格且未置位 TL_CTL_TAINT_ACK 时调用。
 */
int tl_lock_control_legacy_remote(tl_lock_control *, const tl_uart_heartbeat *, uint32_t);

/*
 * 功能：周期性检查在途命令是否超出确认窗口，超时则保守终止为 UNKNOWN 并隔离回复通道。
 * 参数：
 * - 参数 1（control）：锁控调度器上下文指针。
 * - 参数 2（now）：当前毫秒级单调时基（ms）。
 * 返回值：无（若触发超时，原在途槽 state 置为 TL_CTL_UNKNOWN、reply_taint 置位且 active 清 0）。
 * 调用前置：须由主循环定时轮询；调用后运行层应检查原槽是否由 PENDING 变为 UNKNOWN 以落盘上报。
 */
void tl_lock_control_poll(tl_lock_control *, uint32_t);
#endif
