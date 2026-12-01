/*
 * 文件职责：锁具上行来源（门磁传感器与 16 字节锁控记录）到平台 MQTT 属性/事件 JSON 批次的编码器。
 * 层级归属：L2B 锁具业务上行编码层；纯 RAM 无动态分配、不直接操作 Flash，
 *           既可独立运行，也被 jagonzn_lock_outbox 用于按持久化原件确定性重建报文。
 * 容量与语义边界：
 *   - 单个原始来源最多展开 TL_LOCK_BATCH_LIMIT(3) 条消息（属性 + 门态变化事件 + 专项业务事件）。
 *   - 单条 JSON 上限 TL_LOCK_JSON_LIMIT(512) 字节；RAM 近期来源去重槽位数 TL_LOCK_SOURCE_LIMIT(1～8)。
 *   - 遵循严格因果语义：时钟未知绝不捏造当前时间，缓存满显式背压拒绝，不静默淘汰旧来源。
 */
#ifndef JAGONZN_LOCK_UPLINK_H
#define JAGONZN_LOCK_UPLINK_H
#include "jagonzn_mqtt.h"

/* 转换器内部近期来源去重槽数量（默认 8，受限构建可编译期缩减至 1 供单来源临时重建）。 */
#ifndef TL_LOCK_SOURCE_LIMIT
#define TL_LOCK_SOURCE_LIMIT 8
#endif
#if TL_LOCK_SOURCE_LIMIT < 1 || TL_LOCK_SOURCE_LIMIT > 8
#error "Invalid uplink scratch source capacity"
#endif
/* 单个来源最多生成的上行消息条数（1 属性 + 1 门态变化事件 + 1 专项开锁/告警事件）。 */
#define TL_LOCK_BATCH_LIMIT 3
/* 单条上行 JSON 缓冲最大字节数（含结尾 '\0'）。 */
#define TL_LOCK_JSON_LIMIT 512
/* 可选字段有效性位标：指示 16B 原记录中的 passwordIndex（raw[10]）经来源核验有效。 */
#define TL_LOCK_PASSWORD_VALID 1u
/* 可选字段有效性位标：指示 16B 原记录中的 4B 小端 cardUid（raw[11..14]）经来源核验有效。 */
#define TL_LOCK_CARD_VALID 2u
/* 仅用于显式标记的合成防拆来源（Path8 Sta1），不与密码/卡字段位标混用。 */
#define TL_LOCK_TAMPER_NOTICE 4u

/* 上行编码及持久化共用错误码。 */
#define TL_LOCK_INVALID (-1)      /* 参数非法、UUIDv7 格式错误、记录长度/CRC8 错误或 JSON 溢出。 */
#define TL_LOCK_FULL (-2)         /* 去重槽或持久化队列已满，触发显式背压拒绝。 */
#define TL_LOCK_TIME_UNKNOWN (-3) /* 发生 UTC 未知（0 或防拆时间戳超出 2024～2099），禁止伪造时间。 */
#define TL_LOCK_CONFLICT (-4)     /* 同 source_id 内容冲突、计数/时间乱序或 UUID 碰撞。 */

/*
 * 消息/来源 ID 生成器回调。
 * ID 由已置备随机源或持久化回放器提供；必须为规范小写独立 UUIDv7（36 字符 + '\0'），
 * 禁止用时间/计数拼接。参数依次为调用方 context 与 37 字节输出缓冲；返回 0 成功、非 0 失败。
 */
typedef int (*tl_lock_id_provider)(void *, char [37]);

/* 单条已生成的上行 JSON 消息。 */
typedef struct {
    unsigned kind;                /* MQTT 上行路由枚举（见 jagonzn_mqtt.h 中 TL_MQTT_*）。 */
    size_t size;                  /* json 有效字节数（不含结尾 '\0'）。 */
    char json[TL_LOCK_JSON_LIMIT]; /* 完整 UTF-8 JSON 正文（以 '\0' 结尾）。 */
} tl_lock_message;

/* 单个来源展开的消息批次；调用方保存整个批次直到确认，重发不得再次转换或重新分配 ID。 */
typedef struct {
    unsigned count;                                /* 本批有效消息条数（0 ～ TL_LOCK_BATCH_LIMIT）。 */
    tl_lock_message messages[TL_LOCK_BATCH_LIMIT]; /* 按顺序排列的属性/事件消息数组。 */
} tl_lock_batch;

/* 转换器内部缓存的单个近期来源状态（用于同源幂等与 UUID 冲突检测）。 */
typedef struct {
    unsigned char source_id[16], message_ids[4][16]; /* 16B 二进制来源 UUIDv7 及已分配的最多 4 个消息 UUIDv7。 */
    unsigned char raw[16];                           /* 已登记的 16B 原始锁控记录（含尾部 CRC8）。 */
    uint32_t utc;                                    /* 来源发生时间（UTC 秒）。 */
    unsigned used, sensor_seen, record_seen, door, valid_fields, id_count; /* 槽位占用、传感器/记录已处理标记、逻辑门态、有效字段掩码、已分配消息 ID 数。 */
} tl_lock_source;

/* 上行转换器上下文。 */
typedef struct {
    char model_version[33];                       /* 绑定的物模型版本字符串（以 '\0' 结尾）。 */
    tl_lock_id_provider next_id;                  /* 消息 UUIDv7 生成回调。 */
    void *id_context;                             /* 透传给 next_id 的上下文指针。 */
    unsigned door_known, door;                    /* 最近已确认门态基线（door_known=1 时 door 有效：0=关、1=开）。 */
    uint32_t door_utc;                            /* 最近门态基线对应的 UTC 秒（用于抑制乱序旧帧触发门态跃迁）。 */
    tl_lock_source sources[TL_LOCK_SOURCE_LIMIT]; /* 近期来源去重缓存表。 */
} tl_lock_uplink;

/*
 * 功能：初始化上行转换器上下文并绑定物模型版本及 UUIDv7 提供器。
 * 参数：
 *   1. ctx       ：待初始化的转换器指针。
 *   2. version   ：合法的物模型版本字符串（须通过 tl_mqtt_model_version_valid）。
 *   3. next      ：消息 UUIDv7 生成回调（不可为 NULL）。
 *   4. id_context：透传给 next 回调的用户上下文（可为 NULL）。
 * 返回值：0 成功；TL_LOCK_INVALID(-1) 参数非法或模型版本不合法。
 * 调用前置：在调用 sensor/record 转换前执行；如需衔接已有门态基线，调用后由调用方恢复 door_known/door/door_utc。
 */
int tl_lock_uplink_init(tl_lock_uplink *, const char *, tl_lock_id_provider, void *);

/*
 * 功能：将 32 位 UTC 秒转换为公历日期时间（精确处理 1970～2106 范围内 2100 非闰年）。
 *       供上行 ISO-8601 时间格式化和锁控板本地授时共用。
 * 参数：
 *   1. utc   ：自 1970-01-01T00:00:00Z 起的 UTC 秒数。
 *   2. values：6 字节输出数组，依次为 [年-1970, 月(1～12), 日(1～31), 时(0～23), 分(0～59), 秒(0～59)]。
 * 返回值：无。
 * 调用前置：values 必须指向至少 6 字节可写空间。
 */
void tl_lock_calendar(uint32_t, unsigned char [6]);

/*
 * 功能：将纯门磁状态来源转换为上行属性/门态变化事件批次。
 *       入口为已消抖的逻辑门状态；首次获知门态仅生成属性消息，相对基线非回退跃迁生成属性+doorChanged 事件；
 *       未知时钟返回 TL_LOCK_TIME_UNKNOWN，不替换发生时间。
 * 参数：
 *   1. ctx  ：已初始化的上行转换器。
 *   2. id   ：来源 UUIDv7 规范小写文本（36 字符 + '\0'）。
 *   3. utc  ：门磁变化发生时间（UTC 秒，0 视为未知时间）。
 *   4. door ：消抖后的逻辑门状态（0=关门，1=开门）。
 *   5. batch：输出批次结构（调用开始即清零；出错时 batch->count 置 0）。
 * 返回值：>0 生成的消息数（1 或 2）；0 同源已处理或门态未变无需上报；
 *         负数错误码（TL_LOCK_INVALID / TL_LOCK_TIME_UNKNOWN / TL_LOCK_FULL / TL_LOCK_CONFLICT）。
 * 调用前置：ctx 已通过 tl_lock_uplink_init 初始化，door 须来自消抖后的可信采样。
 */
int tl_lock_uplink_sensor(tl_lock_uplink *, const char *, uint32_t, unsigned, tl_lock_batch *);

/*
 * 功能：将 16 字节原始锁控记录（或合成防拆记录）转换为 1～3 条属性与业务事件消息。
 *       原记录必须为 16 字节且尾部 CRC8 有效；可选字段（密码序号/卡号）有效性由已核验的来源显式提供。
 * 参数：
 *   1. ctx  ：已初始化的上行转换器。
 *   2. id   ：来源 UUIDv7 规范小写文本（36 字符 + '\0'）。
 *   3. raw  ：16 字节原始记录缓冲（0..3 UTC、4..7 unlockCount、8..9 状态位字、10 密码序号、11..14 卡号、15 CRC8）。
 *   4. size ：raw 字节长度，必须严格等于 16。
 *   5. valid：字段有效掩码（0..3 为密码/卡位标组合；4 即 TL_LOCK_TAMPER_NOTICE 表示合成防拆来源，不可与其他位混用）。
 *   6. batch：输出批次结构（出错时 batch->count 置 0）。
 * 返回值：>0 生成的消息数（1～3）；0 同源且内容一致已处理（幂等）；
 *         负数失败（TL_LOCK_INVALID / TL_LOCK_TIME_UNKNOWN / TL_LOCK_FULL / TL_LOCK_CONFLICT；
 *         满缓存直接拒绝，禁止静默丢弃来源身份）。
 * 调用前置：ctx 已初始化；若为防拆通知，raw[8..14] 须全为 0 且 UTC 须落在 2024～2099 可信区间。
 */
int tl_lock_uplink_record(tl_lock_uplink *, const char *, const unsigned char *, size_t,
                          unsigned, tl_lock_batch *);

/*
 * 功能：将单条已生成的上行消息编码为 MQTT QoS1 非 retained PUBLISH 报文。
 * 参数：
 *   1. message  ：待发送的单条上行消息（kind 决定发布 Topic 路由，size < TL_LOCK_JSON_LIMIT）。
 *   2. buffer   ：MQTT 报文输出缓冲区。
 *   3. capacity ：output 缓冲区容量（字节）。
 *   4. project  ：平台项目标识（Topic 路径段）。
 *   5. device   ：平台设备标识（Topic 路径段）。
 *   6. packet_id：MQTT QoS1 报文标识符（非 0）。
 *   7. duplicate：MQTT DUP 重传标志（0=首次发送，非 0=重发）。
 * 返回值：>0 编码后的 MQTT 报文总字节数；TL_LOCK_INVALID(-1) 或 tl_mqtt_publish 返回的负数错误码。
 * 调用前置：message 须由 tl_lock_uplink_sensor / tl_lock_uplink_record 或 outbox 成功构建。
 */
int tl_lock_message_encode(const tl_lock_message *, unsigned char *, size_t,
                            const char *, const char *, uint16_t, int);
#endif
