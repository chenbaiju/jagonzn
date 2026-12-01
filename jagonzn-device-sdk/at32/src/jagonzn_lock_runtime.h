/*
 * 文件职责：锁具核心运行时协调层接口定义，串联下行命令分派/持久幂等日志、锁控串口观测、
 *           持久化上行队列（含三银行维护与隔离证据上报）、平台业务回执确认与存储诊断日志。
 * 层级归属：L2B 锁具业务运行时层（上承 jagonzn_board_main.c 与 jagonzn_client，
 *           下接 jagonzn_lock_control / jagonzn_lock_journal / jagonzn_lock_outbox / jagonzn_quarantine）。
 * 分区与容量边界：
 *   - 依赖命令日志 2 页（最多 15 条）与上行主队列 2 页（最多 9 条）；在 8 页布局（owned_pages=TLP8）下
 *     额外挂载隔离归档 2 页与报警溢出 2 页（每银行最多 9 条）。
 *   - 承接 readDoorState 之外的 14 条下行命令，与上层 tl_command_dispatch 共同构成 15 条设备命令面。
 */
#ifndef JAGONZN_LOCK_RUNTIME_H
#define JAGONZN_LOCK_RUNTIME_H
#include "jagonzn_command.h"
#include "jagonzn_lock_journal.h"
#include "jagonzn_lock_outbox.h"

/* RAM 功能资格配置块就绪魔数（ASCII "TLF1"）。 */
#define TL_RUNTIME_FEATURE_READY 0x544C4631u
/* 本机 PC 辅助确认邮箱就绪魔数（ASCII "TLC1"）。 */
#define TL_RUNTIME_CONFIRM_READY 0x544C4331u

/*
 * 本机 PC 辅助来源确认邮箱（非 MQTT 确认接口）。
 * 协议约定：外部调试器/PC 写者先写入 seq、generation、source_id 并读回核验，最后写 ready=TL_RUNTIME_CONFIRM_READY；
 * seq 必须非零且不复用；generation 绑定写者读取的 Flash 快照代际，防止误删新代际数据；
 * 固件消费时先清 ready，再写入 result，最后写 completed_seq=seq 标志本次交互结束。
 */
typedef struct {
    volatile uint32_t ready, seq, generation; /* 就绪魔数、单调请求序号、目标主队列期望代际号。 */
    volatile unsigned char source_id[16];     /* 待确认删除的 16 字节二进制来源 ID。 */
    volatile int32_t result;                  /* 执行结果码（0 成功，负数如 TL_CTL_CONFLICT/TL_CTL_BUSY）。 */
    volatile uint32_t completed_seq;          /* 最近一次已完成处理的 seq，供写者轮询同步。 */
} tl_runtime_confirmation;

/*
 * 运行时启动资格与协议配置块（由本机辅助或自主启动加载器置备于 RAM）。
 * owned_pages 表示新固件独占 Flash 存储页签章：4 页布局为 0x544C5034("TLP4")，
 * PC 布局 3/4 的 8 页布局为 0x544C5038("TLP8")，置备前必须核对旧 128KB 备份及页用途。
 */
typedef struct {
    volatile uint32_t ready;         /* 配置就绪魔数，须等于 TL_RUNTIME_FEATURE_READY。 */
    uint32_t version, owned_pages;   /* 结构版本号（当前须为 1）、独占存储页签章（TLP4 或 TLP8）。 */
    char model_version[33];          /* 当前绑定的物模型版本字符串（以 '\0' 结尾）。 */
    int32_t lock_utc_offset_minutes; /* 锁控板本地时区相对 UTC 的分钟偏移（合法范围 -720 ～ +840）。 */
    tl_lock_protocol protocol;       /* 锁控协议参数合同（初始化时会默认开启 JG-M01 已确认兼容位）。 */
    uint32_t clock_uncertainty_ms;   /* 设备时钟不确定度容差（毫秒，上限 1000ms）。 */
} tl_runtime_features;

/* 锁具运行时主上下文（单实例静态驻留，无动态内存分配）。 */
typedef struct {
    tl_lock_control control;       /* 串口下行命令执行与回包观测状态机。 */
    tl_lock_journal journal;       /* 持久化命令幂等与终态日志（2 页，15 槽）。 */
    tl_lock_outbox outbox;         /* 持久化上行来源队列（含可选 archive/overflow 备用银行）。 */
    tl_lock_batch batch;           /* 当前正在发送的上行消息批次；messages[2].json 在空闲时复用保存隔离待确认原件。 */
    tl_runtime_features features;  /* 启动时复制冻结的运行时特征与协议配置。 */
    tl_uart_heartbeat heartbeat;   /* 最近一帧有效锁控心跳解析结果。 */
    tl_lock_clock clock;           /* 获取当前 UTC 毫秒与单调毫秒 tick 的回调。 */
    tl_lock_emit emit;             /* 向锁控 UART 发送原始帧的回调。 */
    void *context;                 /* 透传给 clock/emit 回调的板级上下文。 */
    /* 运行状态与发送游标：initialized=就绪；heartbeat_known=已收心跳；published(0空闲/1待PUBACK/2待业务回执查验)；
     * batch_index=批内消息下标；outbox_cursor=主队列扫描下标；unresolved_open=存在未决开锁命令拦截新开锁；status_dirty=状态快照待补报。 */
    unsigned initialized, heartbeat_known, published, batch_index, outbox_cursor, unresolved_open, status_dirty;
#ifdef TL_TEST_OPEN_OVERRIDE
    /* 仅实验构建启用：允许存在唯一 1 条未决 OPEN 时放行 1 次新 ID 开锁，写入第 2 条后重启自动失效。 */
    unsigned test_open_override_used, journal_open_count;
#endif
    uint32_t heartbeat_tick, replay_at, maintenance_at; /* 最近心跳 tick、主队列 30s 重放定时点、三银行 1s 维护定时点。 */
    /* 主队列逐槽位业务回执位图：bit 0..2 已收到业务回执；bit 8..10 本批预期消息掩码；bit 16..18 对应消息类型(0属性/1事件)。 */
    uint32_t receipt_masks[TL_OUTBOX_LIMIT];
    unsigned quarantine_state,quarantine_cursor; /* 隔离证据发送状态(0空闲/1已报待查/2已查待回执)与 27 槽轮询游标。 */
    uint32_t quarantine_due;                     /* 下一次允许推进隔离证据通道的 tick 时刻。 */
    unsigned door_known, door_open;              /* 最近传入的消抖门磁已知标志与逻辑门态(0关/1开)。 */
#ifdef TL_DOOR_CONFIRMATION
    /* 命令下发瞬间的门磁基线；仅用于同一次待决 OPEN/CLOSE 的唯一方向跃迁确认。 */
    unsigned door_baseline_known, door_baseline_open;
#endif
    char sealed_request_id[37];                  /* 密文用户指令处理期间暂存的客户端 requestId，供 reserve 双写防重放。 */
    volatile uint32_t errors, records_seen, records_repeated, queue_full; /* 诊断计数器：累计错误、新入队记录、去重命中、队满次数。 */
#ifdef TL_STORAGE_DIAGNOSTICS
    unsigned char diagnostic_boot[16];           /* 本次启动的 UUIDv4 诊断标识（不依赖设备时钟）。 */
    uint32_t diagnostic_sequence, diagnostic_due; /* 存储诊断日志递增序号与下次上报 tick（首报 10s，周期 60s）。 */
#endif
} tl_lock_runtime;

/*
 * 功能：校验运行时配置与系统时钟，打开命令日志和主上行队列，绑定模型版本与设备密钥域身份，
 *       并从命令日志恢复跨重启的未决污染位与 unresolved_open 拦截状态。
 * 参数：
 *   1. r       ：待初始化的运行时上下文。
 *   2. features：已就绪的运行时配置块（须校验 ready/version/owned_pages/model_version/时区偏移/不确定度）。
 *   3. storage ：命令日志（journal）双页 Flash 存储接口。
 *   4. outbox  ：主上行队列（outbox）双页 Flash 存储接口。
 *   5. clock   ：读取当前可信 UTC 毫秒及单调 tick 的回调（不可为 NULL）。
 *   6. write   ：向锁控 UART 发送帧的回调（不可为 NULL）。
 *   7. context ：透传给 clock/write 的用户上下文。
 * 返回值：0 初始化成功；-1 任意参数非法、时钟超出 2024～2099、存储打开/校验/身份绑定失败。
 * 调用前置：须在 tl_client_init 完成后调用（依赖设备密钥 HMAC 与随机源）；8 页布局调用后需再挂载 reserves。
 */
int tl_lock_runtime_init(tl_lock_runtime *, const tl_runtime_features *,
    const tl_journal_storage *, const tl_journal_storage *, tl_lock_clock, tl_lock_emit, void *);

/*
 * 功能：下行平台命令分派回调（适配 tl_command_handler 签名），处理 readFirmwareVersion 与 13 条锁控 UART 命令。
 *       完整执行参数键白名单校验、密文解封、耐久幂等查询、未决开锁/门态/容量前置检查及受控下发，并在退出时清零敏感缓冲。
 * 参数：
 *   1. context ：指向已初始化的 tl_lock_runtime 实例。
 *   2. id      ：平台下发的命令 UUIDv7（commandId）。
 *   3. key     ：命令标识名（readFirmwareVersion / openLock / closeLock / ... / restoreFactory）。
 *   4. input   ：已解析的只读下行入参字段视图。
 *   5. output  ：事实终态 JSON 输出缓冲区（返回 1 时有效）。
 *   6. capacity：output 缓冲区字节容量。
 *   7. error   ：输出错误码字符串指针（返回 -1 时填入受限 ASCII 错误码，如 COMMAND_EXPIRED / EXECUTION_RESULT_UNKNOWN）。
 * 返回值：1 立即获得事实终态 SUCCESS；0 已受理或已发串口等待异步确认（回 ACK）；-1 拒绝或结果未知（回 FAILED）。
 * 调用前置：r->initialized == 1；应注册到 tl_client_set_command_handler。
 */
int tl_lock_runtime_command(void *, const char *, const char *, const tl_command_input *,
    char *, size_t, const char **);

/*
 * 功能：处理来自锁控板 UART 的单帧完整消息（心跳帧 cmd=1 或回复帧 0xA2/0x09/0x0A）。
 *       对心跳帧执行状态变化检测、旧协议远程开锁因果关联、防拆/开锁/试错/异常开门去重与可靠持久化，
 *       保证来源先落盘再触发命令终态回复。
 * 参数：
 *   1. r    ：已初始化的运行时上下文。
 *   2. frame：已通过协议校验和的完整 UART 帧。
 *   3. ticks：当前单调毫秒 tick。
 *   4. known：消抖门磁当前是否已知（0 或 1）。
 *   5. door ：消抖逻辑门态（0=关，1=开）。
 * 返回值：1 新业务来源已入队；0 非心跳帧、空闲心跳、重复来源或忽略路径；
 *         负数表示参数非法、心跳无效、计数倒退或入队失败（同步更新统计计数）。
 * 调用前置：在主循环每收到一帧有效锁控 UART 报文时调用。
 */
int tl_lock_runtime_frame(tl_lock_runtime *, const tl_uart_frame *, uint32_t, unsigned, unsigned);

/*
 * 功能：运行时主周期轮询函数，依次推进：
 *       1) 消抖门磁变化持久化及 TL_DOOR_CONFIRMATION 门态跃迁命令完成；
 *       2) 在途串口命令超时保守终止（转 UNKNOWN 并置污染位）；
 *       3) 隔离证据上报/回执查验/删除状态机（与正常批次互斥）；
 *       4) 每 1s 执行三银行后台搬移维护；
 *       5) 按业务回执位图自动删除已全部确认的主队列来源；
 *       6) 驱动单在途 MQTT 上行批次发送、业务回执主动补查与 30s 周期重放；
 *       7) 可选每 60s 上报一次存储/栈水位/命令/UART 诊断日志（TL_STORAGE_DIAGNOSTICS）。
 * 参数：
 *   1. r    ：已初始化的运行时上下文。
 *   2. ticks：当前单调毫秒 tick。
 *   3. known：消抖门磁是否已知（0 或 1）。
 *   4. door ：消抖逻辑门态（0=关，1=开）。
 * 返回值：无。
 * 调用前置：主循环持续周期调用；调用前门磁状态应已由去抖模块刷新。
 */
void tl_lock_runtime_poll(tl_lock_runtime *, uint32_t, unsigned, unsigned);

/*
 * 功能：在无在途批次且未处于发布态时，从主队列删除指定 source_id，并同步平移 receipt_masks 与重置扫描游标。
 * 参数：
 *   1. r ：已初始化的运行时上下文。
 *   2. id：已证实全部消息入库的 16 字节二进制 source_id。
 * 返回值：0 删除成功；TL_CTL_BUSY(-6) 未初始化或当前存在在途批次/发布中；
 *         其他负数来自 tl_lock_outbox_confirm（TL_LOCK_INVALID / TL_JOURNAL_IO）。
 * 调用前置：仅在平台业务回执全部齐备或经 PC 辅助核验历史 API 确认后调用。
 */
int tl_lock_runtime_confirm(tl_lock_runtime *, const unsigned char [16]);

/*
 * 功能：轮询并消费本机 PC 辅助确认邮箱（tl_runtime_confirmation），核对 seq 与主队列代际号后调用确认删除。
 * 参数：
 *   1. r  ：已初始化的运行时上下文。
 *   2. box：位于共享 RAM 的易失确认邮箱指针（非就绪或重复 seq 时直接忽略）。
 * 返回值：无（处理结果写入 box->result 与 box->completed_seq）。
 * 调用前置：在主循环空闲处调用，供本机调试/对账工具触发人工确认。
 */
void tl_lock_runtime_maintain(tl_lock_runtime *, volatile tl_runtime_confirmation *);

/*
 * 功能：处理平台下行的普通上行消息业务入库回执，精确匹配条目归属模型、messageId 及消息类别后置位 receipt_masks。
 *       全部预期消息位均置位后，将在下一次空闲轮询中自动触发原件删除。
 * 参数：
 *   1. context：指向已初始化的 tl_lock_runtime 实例。
 *   2. message：回执中的消息 UUIDv7 文本。
 *   3. version：回执中的物模型版本字符串。
 *   4. kind   ：消息类别（0=属性，1=事件）。
 * 返回值：0 匹配并记录回执位成功；-1 参数非法、未就绪、模型/类别不匹配或未命中任何在队消息。
 * 调用前置：注册到 tl_client_set_receipt_handler。
 */
int tl_lock_runtime_receipt(void *, const char *, const char *, unsigned);

/*
 * 功能：处理平台下行的专用隔离证据持久化回执，仅当完整匹配当前待确认隔离原件的来源/模型/身份/SHA256 时置 acked=1。
 * 参数：
 *   1. context：指向已初始化的 tl_lock_runtime 实例。
 *   2. body   ：平台下行的隔离回执原始 JSON 报文体。
 *   3. size   ：body 字节长度。
 * 返回值：0 精确匹配并标记待删除；-1 未处于隔离等待态或校验不匹配。
 * 调用前置：注册到 tl_client_set_quarantine_handler；真实删页动作延迟至 quarantine_poll 空闲阶段执行。
 */
int tl_lock_runtime_quarantine_receipt(void *,const char *,size_t);
#endif
