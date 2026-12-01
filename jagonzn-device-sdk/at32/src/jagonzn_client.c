/*
 * ============================================================================
 * 文件名称: jagonzn_client.c
 * 所属层级: L1 平台协议与安全核心层
 * 实现概述:
 *   实现 Jagonzn AT32 设备端单实例非阻塞 TLS 1.2 + MQTT 3.1.1 客户端引擎。
 *
 *   1. SRAM 复用布局(tls_storage union):
 *      - 冷启动阶段(initialized == 0)允许通过 tl_client_startup_workspace() 借用
 *        tls_storage 存放自主引导临时材料；
 *      - 进入 tl_client_init() 后先检查 config 指针绝不与 tls_storage 重叠，
 *        随即将整块 tls_storage 清零并永久转为在线 TLS/DRBG/MQTT 收发缓冲，
 *        以零堆分配满足 AT32 小 SRAM 约束。
 *
 *   2. MQTT 会话状态机(mqtt_phase):
 *      - 0: TLS 已就绪，待排队发送 CONNECT 认证报文
 *      - 1: 已发 CONNECT，等待 CONNACK (0x20, rc=0)，超时 30s 断开
 *      - 2: 认证成功，待排队发送 SUBSCRIBE ("tc/v1/<p>/<d>/down/#", pid=2, QoS 1)
 *      - 3: 已发 SUBSCRIBE，等待 SUBACK (0x90, pid=2, granted=1)，超时 30s 断开
 *      - 4: 订阅完成(tl_client_is_online() 变为 1)，立即发送首条在途/回复/状态上报
 *      - 5: 单在途 QoS 1 PUBLISH 已发送，等待对应 report_id 的 PUBACK (0x40)，超时 30s
 *      - 6: 空闲在线；监听命令回复队列、业务提交(report_size)、30s 周期状态快照
 *           及 10s I/O 空闲 PINGREQ (0xC0) / PINGRESP (0xD0, 超时 10s)
 *
 *   3. 安全与可靠性不变量:
 *      - 秘密擦除: 所有含凭据/熵/HMAC 密钥/明文报文的缓冲均由 volatile 指针
 *        clear_secret() 逐字节清零，防止编译器死存储消除优化(DSE)；
 *      - DUP 重发保真: 断线重连后 report[] 保留原 Packet ID、messageId、时间与
 *        JSON 载荷，重新发送时仅置位固定报头 DUP bit3 (tx[0] |= 8)；
 *      - 防回绕单调时钟: 统一用无符号差值 (uint32_t)(ticks - clock_last) 累加，
 *        同时提供非推进读取 tl_client_time() 避免慢速 I/O 后外层旧 tick 误算回绕；
 *      - 下行流控与新鲜采样: 下行仅接受 QoS 1 非 retained PUBLISH，最多排队 8 个
 *        待回 PUBACK；解析命令前优先通过 door_reader 现读最新消抖门态。
 * ============================================================================
 */
#include "jagonzn_client.h"
#include "jagonzn_bearssl_profile.h"
#include "jagonzn_mqtt.h"
#include "jagonzn_command.h"
#include "jagonzn_format.h"
#include <stdio.h>
#include <string.h>

/*
 * 在线态静态存储打包结构体:
 *   启动材料只在 TLS 初始化前通过 tl_client_startup_workspace() 临时占用此区；
 *   tl_client_init() 时立即清零并永久交给在线态，不再对外出借。
 * 成员说明:
 *   - client        : BearSSL TLS 1.2 客户端引擎状态上下文
 *   - certificates  : BearSSL X.509 最小证书链校验器上下文
 *   - random_source : 基于 SHA-256 的 HMAC-DRBG 密码学伪随机源(供 TLS/UUIDv7/UUIDv4 共用)
 *   - anchor        : 运行期组装的单根 P-256 CA 信任锚点
 *   - tls_buffer    : 2048 字节半双工 TLS 记录层收发共享缓冲(bidi=0 节省 RAM)
 *   - tx            : 768 字节当前单帧 MQTT 发送暂存缓冲(发送完成后立即 volatile 清零)
 *   - rx            : 512 字节解密后 MQTT 下行流定界重组缓冲
 *   - report        : 768 字节单在途 QoS 1 PUBLISH 持久化副本(断线重连时原样置 DUP 重发)
 */
typedef struct {
 br_ssl_client_context client; br_x509_minimal_context certificates;
 br_hmac_drbg_context random_source; br_x509_trust_anchor anchor;
 unsigned char tls_buffer[2048],tx[768],rx[512],report[768];
} tl_live_storage;
/* 通过联合 uint64_t 强制保证共享存储区满足 8 字节对齐要求 */
static union {tl_live_storage live;uint64_t alignment;} tls_storage;
/* 便捷访问宏：将原有顶层符号透明映射到 tls_storage.live 对应成员 */
#define client (tls_storage.live.client)
#define certificates (tls_storage.live.certificates)
#define random_source (tls_storage.live.random_source)
#define anchor (tls_storage.live.anchor)
#define tls_buffer (tls_storage.live.tls_buffer)
#define tx (tls_storage.live.tx)
#define rx (tls_storage.live.rx)
#define report (tls_storage.live.report)

/* 指向调用方常驻独立 RAM 区的已校验运行配置(只读引用，不在 tls_storage 内) */
static tl_test_config *config;
/* 传输与在途缓冲有效长度/偏移：tx_size/tx_offset 跟踪当前帧发往 BearSSL 的进度，rx_size 为未消费字节数，report_size 为单在途报文长度 */
static size_t tx_size, tx_offset, rx_size, report_size;
/* 32 位单调毫秒时间基准：上次推进点、最近 TLS 收发点、上次 PUBACK 点、当前阶段起点、PINGREQ 发出点 */
static uint32_t clock_last, last_io, last_report, stage_start, ping_start;
/* 自 tl_client_init() 起累计流逝的 64 位毫秒数(不受 32 位 tick 回绕限制) */
static uint64_t elapsed_ms;
/* 会话与状态标志：MQTT 阶段(0..6)、是否已初始化、是否等待 PINGRESP、在途 report 是否已发过一次(决定 DUP)、是否有业务提交在途 */
static unsigned mqtt_phase, initialized, waiting_ping, report_sent, lock_pending;
/* 当前单在途 QoS 1 PUBLISH 的 Packet ID(从 10 起始自增，回绕 0 时跳回 10，避开 0 与 SUBSCRIBE 固定值 2) */
static uint16_t report_id;
/* 本次启动周期的 RAM 下行命令回复去重缓存 */
static tl_command_cache commands;
/* 门磁与锁控心跳快照状态：诊断通道开关、门态可信/开合、锁控心跳可信/蓝牙连接态 */
static unsigned diagnostic_enabled, door_known, door_open;
static unsigned heartbeat_known, ble_connected;
/* 最近一帧有效锁控心跳报告的累计开锁次数 */
static uint32_t unlock_count;
/* 可选实时回调钩子：实时消抖门磁读取、实时单调 tick 读取、外部业务命令执行器 */
static tl_door_reader door_reader;
static tl_tick_reader tick_reader;
static tl_command_handler command_handler;
/* 显式绑定的物模型语义版本号(空串表示兼容旧模式省略 modelVersion) */
static char model_version[33];
/* 透传给外部命令执行器(command_handler)的上下文指针 */
static void *command_context;
/* 待发送的命令回复缓存槽位下标 FIFO 队列及其当前待发数量 */
static unsigned reply_queue[TL_COMMAND_CACHE_LIMIT], reply_count;
/* 待回复给 Broker 的下行 QoS 1 PUBLISH Packet ID 队列(最多 8 项)及其计数 */
static uint16_t inbound_ack[8];
static unsigned ack_count;
/* 下行持久化回执回调(普通业务回执 + 隔离原件回执)及其共用的运行时上下文指针 */
static tl_uplink_receipt_handler receipt_handler;
static tl_quarantine_receipt_handler quarantine_handler;
static void *receipt_context;
/* 对外导出的只读诊断状态结构(仅阶段/错误/计数，不含凭据和报文) */
volatile tl_status tl_diagnostics;

/*
 * 静态辅助函数: clear_secret
 * 功能: 使用 volatile 字节指针强制将敏感内存清零，防止编译器优化(DSE)将栈尾清零删除。
 */
static void clear_secret(void *data, size_t size)
{
    volatile unsigned char *p = data;
    while (size--) *p++ = 0;
}

/*
 * 静态辅助函数: unix_ms
 * 功能: 推进内部单调毫秒基准(clock_last 与 elapsed_ms)，返回最新可信 Unix 毫秒时间戳。
 * 防回绕说明: (uint32_t)(ticks - clock_last) 在两次推进间隔 < 2^32 ms (~49.7 天)内精确无误。
 */
static uint64_t unix_ms(uint32_t ticks)
{
    elapsed_ms += (uint32_t)(ticks - clock_last); clock_last = ticks;
    return (uint64_t)config->utc * 1000 + config->utc_millis + elapsed_ms;
}

/*
 * 功能说明:
 *   非推进读取当前 Unix 毫秒时间，不修改 clock_last 与 elapsed_ms，防止慢速 I/O 后
 *   获取的新 tick 导致后续外层仍携带旧入口 tick 的调用被误判为 32 位回绕。
 */
uint64_t tl_client_time(uint32_t ticks)
{
    if (!initialized) return 0;
    return (uint64_t)config->utc*1000 + config->utc_millis + elapsed_ms + (uint32_t)(ticks-clock_last);
}

/* 功能说明: 显式推进内部单调毫秒基准时钟，适用于离线主循环定期喂时防回绕 */
void tl_client_update_clock(uint32_t ticks) { if (initialized) (void)unix_ms(ticks); }

/* 功能说明: 注册实时单调 tick 读取回调，供 UUIDv7 签发与命令时间戳即时采样 */
int tl_client_set_tick_reader(tl_tick_reader reader)
{
    if (!initialized || !reader) return -1;
    tick_reader = reader; return 0;
}

/*
 * 功能说明:
 *   绑定周期属性上报携带的物模型语义版本号；仅在无在途报文时允许设置，
 *   已绑定后允许幂等重设相同版本，禁止运行期切换到不同版本。
 */
int tl_client_set_model_version(const char *version)
{
    if (!initialized || !tl_mqtt_model_version_valid(version) || report_size) return -1;
    if (model_version[0] && strcmp(model_version,version)) return -1;
    strcpy(model_version,version); return 0;
}

/*
 * 功能说明:
 *   基于当前设备密钥(config->token)计算域隔离 HMAC-SHA256 摘要，输入拼装顺序为：
 *   固定域前缀 "Jagonzn/JG-M01/command/v1" || project(含'\0') || device(含'\0') || bytes。
 *   计算完成后立刻通过 clear_secret() 擦除栈上的密钥与 HMAC 上下文，绝不泄露密钥材料。
 */
int tl_client_journal_digest(void *unused, const unsigned char *bytes, size_t size, unsigned char out[32])
{
    br_hmac_key_context key;
    br_hmac_context hmac;
    (void)unused;
    if (!initialized || !bytes || !out) return -1;
    br_hmac_key_init(&key, &br_sha256_vtable, config->token, strlen(config->token));
    br_hmac_init(&hmac, &key, 32);
    /* 固定域分隔符 + 带 NUL 终止的 project/device，消除不同项目/设备拼接边界歧义 */
    br_hmac_update(&hmac, "Jagonzn/JG-M01/command/v1", sizeof("Jagonzn/JG-M01/command/v1")-1);
    br_hmac_update(&hmac, config->project, strlen(config->project)+1);
    br_hmac_update(&hmac, config->device, strlen(config->device)+1);
    br_hmac_update(&hmac, bytes, size); br_hmac_out(&hmac, out);
    clear_secret(&key, sizeof(key)); clear_secret(&hmac, sizeof(hmac)); return 0;
}

/* 静态辅助函数: 检查定长字符数组 text[0..size-1] 内是否包含 NUL 终结符 */
static int terminated(const char *text, size_t size)
{
    return memchr(text, 0, size) != NULL;
}

/*
 * 功能说明:
 *   在客户端初始化之前将 tls_storage 整块清零并出借给引导模块作临时工作区；
 *   一旦 tl_client_init() 执行成功(initialized==1)，后续任何申请一律返回 -1。
 */
int tl_client_startup_workspace(size_t required,void **out){
 if(!out||initialized||!required||required>sizeof(tls_storage))return -1;
 memset(&tls_storage,0,sizeof(tls_storage));*out=&tls_storage;return 0;
}

/*
 * 功能说明:
 *   全量校验运行期配置结构体并完成客户端静态状态初始化。
 * 关键步骤:
 *   1. 核验 ready 魔数、版本(1/2)、UTC 范围(2024..2099)、端口、CA DN 与 0x04 未压缩点、
 *      各字符串 NUL 终结及 32 字节 entropy 非全零；
 *   2. 核验 value 指针区间与 tls_storage 绝无字节重叠，防止随后清零 tls_storage 破坏配置；
 *   3. 清零 tls_storage，先试编码 CONNECT 核验凭据格式(随后立即擦除 tx)；
 *   4. 初始化 SHA-256 HMAC-DRBG 随机源并立即 volatile 擦除 value->entropy；
 *   5. 组装 P-256 CA 信任锚点，复位所有会话/命令/回执状态，将诊断阶段置为 1。
 */
int tl_client_init(tl_test_config *value, uint32_t ticks)
{
    size_t i;
    unsigned entropy_nonzero = 0;
    /* 1. 严格校验结构体魔数、版本、合法 UTC(2024-01-01..2099-12-31)、CA 与字符串终结 */
    if (!value || value->ready != TL_TEST_CONFIG_READY || (value->version != 1 && value->version != 2) ||
        value->utc_millis > 999 || (value->version == 1 && value->utc_millis) ||
        value->utc < 1704067200u || value->utc > 4102444799u || !value->port ||
        !value->dn_size || value->dn_size > sizeof(value->ca_dn) ||
        value->ca_point[0] != 4 || !value->hostname[0] ||
        !terminated(value->hostname, 65) || !terminated(value->project, 65) ||
        !terminated(value->device, 65) || !terminated(value->client_id, 65) ||
        !terminated(value->token, 65)) return -1;
    /* 拒绝全零随机熵 */
    for (i = 0; i < sizeof(value->entropy); ++i) entropy_nonzero |= value->entropy[i];
    if (!entropy_nonzero) return -1;
    /* 2. ready 配置必须位于独立 RAM 区，不能与即将被清零的启动/TLS 共享存储区重叠。 */
    {uintptr_t a=(uintptr_t)value,b=(uintptr_t)&tls_storage;
     if(a>=b?a-b<sizeof(tls_storage):b-a<sizeof(*value))return -1;}
    memset(&tls_storage,0,sizeof(tls_storage));
    /* 3. 先验证身份报文(含 project/device/client_id/64位十六进制 token)，失败不启动网络，不残留密钥。 */
    if (tl_mqtt_connect(tx, sizeof(tx), value->project, value->device,
                        value->client_id, value->token) < 0) return -1;
    clear_secret(tx, sizeof(tx));
    /* 4. 绑定时钟起点与随机源，立即擦除输入配置中的明文初始熵 */
    config = value; clock_last = ticks; elapsed_ms = 0;
    br_hmac_drbg_init(&random_source, &br_sha256_vtable,
                     value->entropy, sizeof(value->entropy));
    clear_secret(value->entropy, sizeof(value->entropy));
    /* 5. 组装 BearSSL P-256 (secp256r1) 根 CA 信任锚点 */
    memset(&anchor, 0, sizeof(anchor));
    anchor.dn.data = value->ca_dn; anchor.dn.len = value->dn_size;
    anchor.flags = BR_X509_TA_CA; anchor.pkey.key_type = BR_KEYTYPE_EC;
    anchor.pkey.key.ec.curve = BR_EC_secp256r1;
    anchor.pkey.key.ec.q = value->ca_point; anchor.pkey.key.ec.qlen = 65;
    /* 6. 复位会话、上报、门磁/心跳快照、回调及命令缓存状态 */
    initialized = 1; report_id = 10; report_size = report_sent = 0;
    mqtt_phase = waiting_ping = 0;
    lock_pending = 0; command_handler = NULL; command_context = NULL; tick_reader = NULL; model_version[0]=0;
    diagnostic_enabled = door_known = door_open = heartbeat_known = ble_connected = 0;
    unlock_count = 0;
    reply_count = ack_count = 0; receipt_handler=NULL; receipt_context=NULL;quarantine_handler=NULL;
    door_reader = NULL;
    tl_command_init(&commands);
    tl_diagnostics.phase = 1; return 0;
}

/*
 * 功能说明:
 *   TCP 连接建立后启动 BearSSL TLS 1.2 握手：
 *   - 装配最小 TLS 安全剖面(tl_bearssl_profile)；
 *   - 按 BearSSL 公元 0 年起算天数偏移(1970-01-01 = 719528 天)设置 X.509 校验时钟；
 *   - 绑定 2048 字节半双工记录缓冲(bidi = 0)，注入 32 字节新鲜 DRBG 熵后立刻擦除临时种子；
 *   - 按 config->hostname 启动 SNI 握手，重置传输缓冲与阶段计时器(诊断阶段置 2)。
 */
int tl_client_connected(uint32_t ticks)
{
    unsigned char seed[32];
    uint64_t utc;
    if (!initialized) return -1;
    utc = unix_ms(ticks) / 1000;
    tl_bearssl_profile(&client, &certificates, &anchor, 1);
    /* BearSSL X.509 校验日期从公元 0 年 1 月 1 日起算，Unix 纪元 1970-01-01 对应 719528 天 */
    br_x509_minimal_set_time(&certificates, (uint32_t)(utc / 86400 + 719528),
                            (uint32_t)(utc % 86400));
    /* bidi=0 启用半双工单向共享缓冲模式，以 2048B 最小 RAM 完成 TLS 收发 */
    br_ssl_engine_set_buffer(&client.eng, tls_buffer, sizeof(tls_buffer), 0);
    br_hmac_drbg_generate(&random_source, seed, sizeof(seed));
    br_ssl_engine_inject_entropy(&client.eng, seed, sizeof(seed)); clear_secret(seed, sizeof(seed));
    if (!br_ssl_client_reset(&client, config->hostname, 0)) return -1;
    tx_size = tx_offset = rx_size = mqtt_phase = waiting_ping = 0;
    ack_count = 0;
    stage_start = last_io = ticks; tl_diagnostics.phase = 2; return 0;
}

/*
 * 功能说明:
 *   处理底层 TCP/TLS 断开：清零收发缓冲与 TLS 缓冲内的潜在凭据/明文，重置 MQTT 阶段，
 *   保留未确认的单在途 report 副本(重连后仅置 DUP 位续传)，诊断阶段退回 1 并计重连次数。
 */
void tl_client_disconnected(void)
{
    tx_size = tx_offset = rx_size = 0;
    mqtt_phase = waiting_ping = 0;
    clear_secret(tx, sizeof(tx)); clear_secret(tls_buffer, sizeof(tls_buffer));
    /* 单个业务尝试保留原上报 Packet ID / 业务 messageId / 时间 / 负载，重连仅设置 DUP。 */
    tl_diagnostics.phase = 1; ++tl_diagnostics.reconnects;
}

/* 静态辅助函数: 确认编码长度有效(>0)并将 tx[] 标记为待发送帧 */
static int queue(int length)
{
    if (length <= 0) return -1;
    tx_size = (size_t)length; tx_offset = 0; return 0;
}

/*
 * 静态辅助函数: format_utc
 * 功能: 将 Unix 秒级时间戳转换为固定 20 字符 ISO-8601 UTC 字符串 "YYYY-MM-DDTHH:MM:SSZ"
 *       并追加 NUL(共写入 21 字节)，按格里高利历精确计算闰年与月份天数。
 */
static void format_utc(uint64_t seconds, char out[21])
{
    unsigned year = 1970, month = 1, day, days, leap, count, i;
    unsigned values[6];
    static const unsigned char positions[] = {0,5,8,11,14,17};
    static const unsigned char months[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    days = (unsigned)(seconds / 86400);
    for (;;) {
        leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
        count = 365 + leap;
        if (days < count) break;
        days -= count; ++year;
    }
    for (;;) {
        count = months[month-1] + (month == 2 && leap);
        if (days < count) break;
        days -= count; ++month;
    }
    day = days + 1; seconds %= 86400;
    memcpy(out, "0000-00-00T00:00:00Z", 21);
    values[0] = year; values[1] = month; values[2] = day;
    values[3] = (unsigned)(seconds / 3600);
    values[4] = (unsigned)(seconds / 60 % 60); values[5] = (unsigned)(seconds % 60);
    for (i = 0; i < 6; ++i) {
        out[positions[i] + (i ? 0 : 2)] = (char)('0' + values[i] / 10 % 10);
        out[positions[i] + (i ? 1 : 3)] = (char)('0' + values[i] % 10);
    }
    out[0] = (char)('0' + year / 1000 % 10); out[1] = (char)('0' + year / 100 % 10);
}

/*
 * 功能说明:
 *   使用 HMAC-DRBG 生成 16 字节 RFC 4122 UUIDv4(第 6 字节高 4 位置 0x4，第 8 字节高 2 位置 10)
 *   作为纯随机启动诊断身份，不依赖设备时间。
 */
int tl_client_boot_id(unsigned char id[16])
{
    if(!initialized || !id) return -1;
    br_hmac_drbg_generate(&random_source,id,16);
    id[6]=(id[6]&15)|0x40; id[8]=(id[8]&63)|0x80; return 0;
}

/*
 * 功能说明:
 *   生成 RFC 9562 UUIDv7 规范小写文本(36 字符 + NUL)：
 *   - 使用非推进时钟读取当前 Unix 毫秒时间戳(优先读 tick_reader)，大端写入前 6 字节；
 *   - 其余随机位取自 HMAC-DRBG；
 *   - 设置版本号 bit(uuid[6] 高 4 位 = 0x7)与 RFC 4122 变体位(uuid[8] 高 2 位 = 10)。
 */
int tl_client_next_id(void *unused, char id[37])
{
    unsigned char uuid[16];
    uint64_t timestamp;
    unsigned i;
    (void)unused;
    if (!initialized || !id) return -1;
    timestamp = tl_client_time(tick_reader ? tick_reader() : clock_last);
    br_hmac_drbg_generate(&random_source, uuid, sizeof(uuid));
    /* UUIDv7 高 48 位为大端 Unix 毫秒时间戳，随后设置 version=7 与 variant=10xx */
    for (i = 0; i < 6; ++i) uuid[i] = (unsigned char)(timestamp >> (40 - i*8));
    uuid[6] = (uuid[6] & 15) | 0x70; uuid[8] = (uuid[8] & 63) | 0x80;
    tl_uuid_format(uuid, id); return 0;
}

/*
 * 功能说明:
 *   将单条业务上行消息编码写入单在途 report[] 缓冲并标记 lock_pending=1。
 *   若单在途槽位非空(report_size != 0)立即返回 0 实施单在途背压；Packet ID 自增回绕跳过 0..9。
 */
int tl_client_submit_lock(const tl_lock_message *message)
{
    int length;
    uint16_t next;
    if (!initialized || !message) return -1;
    if (report_size) return 0;
    next = (uint16_t)(report_id + 1); if (!next) next = 10;
    length = tl_lock_message_encode(message, report, sizeof(report), config->project,
                                    config->device, next, 0);
    if (length < 0) return -1;
    report_id = next; report_size = (size_t)length; report_sent = 0; lock_pending = 1; return 1;
}

/*
 * 功能说明:
 *   构造并提交一条上行持久化回执补查请求(TL_MQTT_RECEIPT_QUERY)至单在途槽位；
 *   严格核验 UUIDv7、语义版本号与 kind(0=PROPERTY, 1=EVENT)。
 */
int tl_client_query_receipt(const char *id, const char *version, unsigned kind)
{
    unsigned char uuid[16]; char body[160]; int length; uint16_t next;
    if(!initialized || kind>1 || tl_uuid7_parse(id,uuid,NULL) || !tl_mqtt_model_version_valid(version)) return -1;
    if(report_size) return 0;
    next=(uint16_t)(report_id+1); if(!next) next=10;
    length=snprintf(body,sizeof(body),"{\"messageId\":\"%s\",\"modelVersion\":\"%s\",\"kind\":\"%s\"}",id,version,kind?"EVENT":"PROPERTY");
    if(length<0 || (size_t)length>=sizeof(body)) return -1;
    length=tl_mqtt_publish(report,sizeof(report),config->project,config->device,TL_MQTT_RECEIPT_QUERY,body,(size_t)length,next,0);
    if(length<0) return -1;
    report_id=next; report_size=(size_t)length; report_sent=0; lock_pending=1; return 1;
}

/* 功能说明: 显式开启下行诊断/命令处理开关(不操作 UART) */
int tl_client_enable_door_diagnostic(void)
{
    if (!initialized) return -1;
    diagnostic_enabled = 1; return 0;
}

/* 功能说明: 更新已消抖门磁快照；known=0 时清除快照以防空状态覆盖云端最后可信值 */
int tl_client_set_door_state(unsigned known, unsigned door)
{
    if (!initialized || !diagnostic_enabled || known > 1 || door > 1) return -1;
    if (known) { door_known = 1; door_open = door; }
    else {
        /* 未知不是门态变化；保留云端最后一次可信状态，避免空快照覆盖它。 */
        door_known = 0; door_open = 0;
    }
    return 0;
}

/* 功能说明: 原子校验并更新周期状态快照的门磁及最近有效锁控心跳观测值 */
int tl_client_set_lock_status(unsigned known, unsigned door, unsigned has_heartbeat,
                              uint32_t count, unsigned ble)
{
    if (!initialized || known > 1 || door > 1 || has_heartbeat > 1 || ble > 1 ||
        (!known && door) || (!has_heartbeat && (count || ble))) return -1;
    heartbeat_known = has_heartbeat;
    if (has_heartbeat) { unlock_count = count; ble_connected = ble; }
    door_known = known; door_open = known ? door : 0;
    return 0;
}

/* 功能说明: 注册实时消抖门磁读取回调，供下行命令即时采样 */
int tl_client_set_door_reader(tl_door_reader reader)
{
    if (!initialized || !diagnostic_enabled || !reader) return -1;
    door_reader = reader; return 0;
}

/* 功能说明: 仅当初始化完成且 MQTT 已通过认证并完成下行订阅(mqtt_phase >= 4)时返回 1 */
int tl_client_is_online(void) { return initialized && mqtt_phase >= 4; }

/* 功能说明: 查询单在途槽位是否正承载外部提交的业务消息或补查请求 */
int tl_client_lock_pending(void) { return initialized && lock_pending; }

/* 功能说明: 注册外部业务命令执行器并自动启用下行命令处理通道 */
int tl_client_set_command_handler(tl_command_handler handler, void *context)
{
    if (!initialized || !handler) return -1;
    command_handler = handler; command_context = context; diagnostic_enabled = 1; return 0;
}

/* 静态辅助函数: 将命令缓存槽位下标去重压入待发送 FIFO 队列 reply_queue[] */
static void queue_reply(unsigned index)
{
    unsigned i;
    for (i = 0; i < reply_count; ++i) if (reply_queue[i] == index) return;
    if (reply_count < TL_COMMAND_CACHE_LIMIT) reply_queue[reply_count++] = index;
}

/* 功能说明: 异步命令成功后更新缓存槽为 SUCCESS 并将对应槽位排队发送回复 */
int tl_client_complete_command(const char *id, const char *output, uint32_t ticks)
{
    char utc[21];
    int result;
    if (!initialized || !command_handler) return -1;
    format_utc(tl_client_time(ticks)/1000, utc);
    result = tl_command_complete(&commands, id, output, utc, tl_client_next_id, NULL);
    if (result > 0) queue_reply((unsigned)result-1);
    return result;
}

/* 功能说明: 异步命令结果未知时更新缓存槽为 FAILED/EXECUTION_RESULT_UNKNOWN 并排队发送回复 */
int tl_client_unknown_command(const char *id, uint32_t ticks)
{
    char utc[21]; int result;
    if (!initialized || !command_handler) return -1;
    format_utc(tl_client_time(ticks)/1000,utc);
    result=tl_command_unknown(&commands,id,utc,tl_client_next_id,NULL);
    if(result>0) queue_reply((unsigned)result-1);
    return result;
}

/*
 * 静态辅助函数: online
 * 功能: 将当前在途 report[] 装入发送缓冲 tx[]；
 *   - 若 report_size != 0(已有待发业务/回复/重连续传报文)：原样拷贝至 tx[]，
 *     若此前已发过(report_sent != 0)仅将首字节 bit3 (0x08) 置位为 DUP，不改业务负载；
 *   - 若 report_size == 0：生成一条新的周期在线属性快照(含已确认门态与心跳字段)
 *     存入 report[] 并立即拷贝至 tx[] 准备首次发送。
 */
static int online(uint32_t ticks)
{
    char id[37], utc[21];
    int length;
    if (report_size) {
        /* 重传不变量：仅置位 MQTT PUBLISH 固定报头 DUP 位(bit3 = 0x08)，保持原 ID/时间/负载 */
        memcpy(tx, report, report_size); if (report_sent) tx[0] |= 8;
        report_sent = 1;
        return queue((int)report_size);
    }
    if (tl_client_next_id(NULL, id)) return -1;
    format_utc(unix_ms(ticks) / 1000, utc);
    if (++report_id == 0) report_id = 10;
    length = tl_mqtt_status_version(report, sizeof(report), config->project, config->device,
                                id, utc, model_version[0] ? model_version : NULL,
                                door_known, door_open, unlock_count, ble_connected,
                                heartbeat_known, report_id, 0);
    if (length < 0) return -1;
    report_size = (size_t)length; report_sent = 1;
    memcpy(tx, report, report_size); return queue(length);
}

/*
 * 静态辅助函数: packet
 * 功能: 解析并分派单帧已定界的下行 MQTT 3.1.1 控制包。
 * 支持包类型与状态迁移:
 *   - 0x20 CONNACK  (phase 1 -> 2): 必须长 4B 且 SessionPresent==0、ReturnCode==0；
 *   - 0x90 SUBACK   (phase 3 -> 4): 必须长 5B、Packet ID==2 且授权 QoS==1；
 *   - 0x40 PUBACK   (phase 5 -> 6): 必须长 4B 且匹配当前在途 report_id，清空在途槽并置诊断 phase=4；
 *   - 0xD0 PINGRESP (waiting_ping): 必须长 2B，清除 waiting_ping 心跳等待标志；
 *   - 0x3x PUBLISH  (phase >= 4 && diagnostic_enabled):
 *     限定 QoS 1 非 retained ((data[0] & 7) == 2)，提取 topic 与非零 Packet ID 入 inbound_ack 队列；
 *     按主题依次路由至:
 *       1) down/uplink/receipt     -> 经 tl_uplink_receipt_parse() 校验后通知 receipt_handler；
 *       2) down/quarantine/receipt -> 原文交给 quarantine_handler 精确匹配；
 *       3) down/command/<uuid7>    -> 实时刷新 door_reader，空闲满槽时先回收旧命令，
 *                                     委托 tl_command_dispatch() 生成回复并压入 reply_queue。
 * 返回值:
 *   0 处理完成(无效业务命令静默丢弃不伪造成功)；-1 协议违规/状态不匹配/ACK 队列溢出(触发断链)。
 */
static int packet(const unsigned char *data, size_t size, uint32_t ticks)
{
    size_t header = 2;
    /* 跳过固定报头(1B)与 1..4 字节变长 Remaining Length，定位可变报头起始位置 */
    while (header <= size && (data[header-1] & 128)) ++header;
    if (header > size) return -1;
    /* 1. CONNACK: 仅在等待认证(phase==1)时接受，要求返回码为 0(Accepted) */
    if (data[0] == 0x20 && mqtt_phase == 1) {
        if (size != 4 || data[2] || data[3]) return -1;
        mqtt_phase = 2; stage_start = ticks; return 0;
    }
    /* 2. SUBACK: 仅在等待订阅确认(phase==3)时接受，核对固定 Packet ID=2 且授予 QoS=1 */
    if (data[0] == 0x90 && mqtt_phase == 3) {
        if (size != 5 || data[2] || data[3] != 2 || data[4] != 1) return -1;
        mqtt_phase = 4; stage_start = ticks; return 0;
    }
    /* 3. PUBACK: 仅在单在途等待(phase==5)时接受，精确核对当前在途 report_id */
    if (data[0] == 0x40 && mqtt_phase == 5) {
        if (size != 4 || ((unsigned)data[2] << 8 | data[3]) != report_id) return -1;
        report_size = report_sent = lock_pending = 0; mqtt_phase = 6; last_report = ticks;
        ++tl_diagnostics.reports_acked; tl_diagnostics.phase = 4; return 0;
    }
    /* 4. PINGRESP: 清除保活心跳等待标志 */
    if (data[0] == 0xD0 && size == 2 && waiting_ping) { waiting_ping = 0; return 0; }
    /* 5. 下行 PUBLISH (高 4 位类型为 3): 仅在订阅就绪且开启诊断/命令通道后处理 */
    if ((data[0] >> 4) == 3 && diagnostic_enabled && mqtt_phase >= 4) {
        char topic[200], utc[21];
        size_t length, offset;
        uint16_t incoming;
        unsigned known = door_known, open = door_open;
        int result;
        /* 下行限定 QoS 1、非 retained ((data[0] & 7) == 2)；传输确认(PUBACK)与业务终态分开排队。 */
        if ((data[0] & 7) != 2 || size-header < 4 || ack_count == 8) return -1;
        length = (size_t)data[header] << 8 | data[header+1]; offset = header+2;
        if (!length || length >= sizeof(topic) || length+2 > size-offset || memchr(data+offset, 0, length)) return -1;
        memcpy(topic, data+offset, length); topic[length] = 0; offset += length;
        incoming = (uint16_t)((unsigned)data[offset] << 8 | data[offset+1]); offset += 2;
        if (!incoming) return -1;
        /* 先将下行 Packet ID 入队准备尽快回复 MQTT PUBACK，避免 Broker 重复投递 */
        inbound_ack[ack_count++] = incoming;
        /* 5a. 匹配普通业务上行已入库回执主题 */
        {
            char expected[180];
            int n=snprintf(expected,sizeof(expected),"tc/v1/%s/%s/down/uplink/receipt",config->project,config->device);
            if(n>0 && (size_t)n<sizeof(expected) && !strcmp(topic,expected)) {
                char id[37], version[33]; unsigned kind;
                if(receipt_handler && !tl_uplink_receipt_parse((const char *)data+offset,size-offset,id,version,&kind))
                    receipt_handler(receipt_context,id,version,kind);
                return 0;
            }
        }
        /* 5b. 匹配隔离原件专用持久化回执主题(原文直传专用匹配器) */
        {
            char expected[180];int n=snprintf(expected,sizeof(expected),"tc/v1/%s/%s/down/quarantine/receipt",config->project,config->device);
            if(n>0&&(size_t)n<sizeof(expected)&&!strcmp(topic,expected)){
                if(quarantine_handler)quarantine_handler(receipt_context,(const char *)data+offset,size-offset);
                return 0;
            }
        }
        /* 5c. 命令通道：UART 收包和 TLS 解密可能已经跨过采样有效期，必须现读消抖门态，不能沿用轮询入口快照。 */
        if (door_reader) {
            known = open = 0;
            if (door_reader(&known, &open) || known > 1 || open > 1) known = open = 0;
        }
        format_utc(tl_client_time(tick_reader ? tick_reader() : ticks) / 1000, utc);
        /* 仅当无待发回复、无在途报文、无待刷 tx 且命令缓存已满时，惰性回收 20s 前旧槽位 */
        if (!reply_count && !report_size && !tx_size && commands.count==TL_COMMAND_CACHE_LIMIT)
            tl_command_collect(&commands,tl_client_time(tick_reader ? tick_reader() : ticks));
        result = tl_command_dispatch(&commands, config->project, config->device, topic,
            (const char *)data+offset, size-offset, known, open, utc, tl_client_next_id, command_context,
            command_handler ? tl_client_journal_digest : NULL, command_handler);
        /* 无可关联身份、错误目标、同 ID 冲突或满缓存背压均直接忽略，不伪造业务成功，也不踢断 MQTT 连接。 */
        if (result < 0) return 0;
        queue_reply((unsigned)result-1);
        return 0;
    }
    return -1;
}

/*
 * 功能说明:
 *   非阻塞推进 TLS 引擎与 MQTT 协议状态机的主轮询函数。
 * 轮询顺序:
 *   1. 推进单调时钟，检查 BR_SSL_CLOSED 及 30s 阶段超时 / 10s PINGRESP 超时；
 *   2. BR_SSL_SENDREC: 将 BearSSL 加密后的 TLS 记录经 transport->send 发出；
 *   3. BR_SSL_RECVREC: 从 transport->receive 读入网络密文喂给 BearSSL 解密；
 *   4. BR_SSL_RECVAPP: 取出解密明文追加至 rx[]，循环调用 tl_mqtt_frame() 定界并交 packet()；
 *   5. BR_SSL_SENDAPP: 若 tx[] 空闲，按严格优先级生成下一条待发 MQTT 控制包：
 *      (a) 下行 PUBACK (inbound_ack) -> (b) CONNECT -> (c) SUBSCRIBE ->
 *      (d) 命令回复 (reply_queue) -> (e) 首条/在途业务/30s 周期状态快照 -> (f) 10s 空闲 PINGREQ；
 *      随后分段写入 BearSSL 应用发送缓冲，单帧写完后立即 volatile 擦除 tx[] 并 flush。
 */
int tl_client_poll(const tl_transport *transport, uint32_t ticks)
{
    size_t size, frame;
    unsigned state;
    unsigned char *data;
    int count, parsed;
    /* 1. 推进主时钟并检测 TLS 异常关闭或协议阶段/心跳超时 */
    unix_ms(ticks);
    state = br_ssl_engine_current_state(&client.eng);
    if (state & BR_SSL_CLOSED) {
        tl_diagnostics.tls_error = br_ssl_engine_last_error(&client.eng); return -1;
    }
    if ((mqtt_phase < 6 && (uint32_t)(ticks-stage_start) > 30000) ||
        (waiting_ping && (uint32_t)(ticks-ping_start) > 10000)) return -1;
    /* 2. 密文出站：从 BearSSL 取待发 TLS 记录写入底层 TCP 传输 */
    if (state & BR_SSL_SENDREC) {
        data = br_ssl_engine_sendrec_buf(&client.eng, &size);
        count = transport->send(data, size);
        if (count < 0 || (size_t)count > size) return -1;
        if (count) { br_ssl_engine_sendrec_ack(&client.eng, (size_t)count); last_io = ticks; }
    }
    /* 3. 密文入站：从底层 TCP 传输读取密文填充 BearSSL 接收记录缓冲 */
    state = br_ssl_engine_current_state(&client.eng);
    if (state & BR_SSL_RECVREC) {
        data = br_ssl_engine_recvrec_buf(&client.eng, &size);
        count = transport->receive(data, size);
        if (count < 0 || (size_t)count > size) return -1;
        if (count) { br_ssl_engine_recvrec_ack(&client.eng, (size_t)count); last_io = ticks; }
    }
    /* 4. 明文入站：拷贝解密数据至 rx[]，循环定界并分派完整 MQTT 报文 */
    state = br_ssl_engine_current_state(&client.eng);
    if (state & BR_SSL_RECVAPP) {
        data = br_ssl_engine_recvapp_buf(&client.eng, &size);
        if (size > sizeof(rx)-rx_size) size = sizeof(rx)-rx_size;
        if (!size) return -1;
        memcpy(rx+rx_size, data, size); rx_size += size;
        br_ssl_engine_recvapp_ack(&client.eng, size);
        while ((parsed = tl_mqtt_frame(rx, rx_size, sizeof(rx), &frame)) == 1) {
            if (packet(rx, frame, ticks)) { ++tl_diagnostics.mqtt_error; return -1; }
            rx_size -= frame; memmove(rx, rx+frame, rx_size);
        }
        if (parsed < 0) { ++tl_diagnostics.mqtt_error; return -1; }
    }
    /* 5. 明文出站：按优先级构造下一条 MQTT 报文并分段送入 BearSSL 加密刷出 */
    state = br_ssl_engine_current_state(&client.eng);
    if (state & BR_SSL_SENDAPP) {
        if (!tx_size) {
            if (ack_count) {
                /* 优先级 1：立即回复下行 QoS 1 PUBLISH 的 MQTT PUBACK (0x40 0x02 <pid>) */
                tx[0] = 0x40; tx[1] = 2; tx[2] = (unsigned char)(inbound_ack[0] >> 8);
                tx[3] = (unsigned char)inbound_ack[0];
                --ack_count; memmove(inbound_ack, inbound_ack+1, ack_count*sizeof(inbound_ack[0])); queue(4);
            } else if (!mqtt_phase) {
                /* 优先级 2：TLS 握手初成，发送 MQTT CONNECT (phase 0 -> 1, 诊断 phase=3) */
                if (queue(tl_mqtt_connect(tx, sizeof(tx), config->project, config->device,
                                         config->client_id, config->token))) return -1;
                mqtt_phase = 1; tl_diagnostics.phase = 3; stage_start = ticks;
            } else if (mqtt_phase == 2) {
                /* 优先级 3：收到 CONNACK 后以固定 Packet ID=2 订阅下行通配主题 (phase 2 -> 3) */
                if (queue(tl_mqtt_subscribe(tx, sizeof(tx), config->project, config->device, 2))) return -1;
                mqtt_phase = 3; stage_start = ticks;
            } else if ((mqtt_phase == 4 || mqtt_phase == 6) && !report_size && reply_count) {
                /* 优先级 4：空闲且无在途上报时，取出 FIFO 队头命令回复编入 report[] 并发送 (phase -> 5) */
                int length;
                if (++report_id == 0) report_id = 10;
                length = tl_command_reply_encode(&commands.replies[reply_queue[0]], report, sizeof(report),
                    config->project, config->device, report_id, 0);
                if (length < 0) return -1;
                --reply_count; memmove(reply_queue, reply_queue+1, reply_count*sizeof(reply_queue[0]));
                report_size = (size_t)length; report_sent = 0;
                if (online(ticks)) return -1;
                mqtt_phase = 5; stage_start = ticks;
            } else if (mqtt_phase == 4 || (mqtt_phase == 6 &&
                       (report_size || (uint32_t)(ticks-last_report) >= 30000))) {
                /* 优先级 5：订阅初成首报、存在未发/重连待续传 report 或距上次上报满 30s 周期快照 */
                if (online(ticks)) return -1;
                mqtt_phase = 5; stage_start = ticks;
            } else if (!waiting_ping && (uint32_t)(ticks-last_io) >= 10000) {
                /* 优先级 6：连续 10s 无 TLS 收发活动时主动发 MQTT PINGREQ (0xC0 0x00) 保活 */
                tx[0] = 0xC0; tx[1] = 0; queue(2); waiting_ping = 1; ping_start = ticks;
            }
        }
        if (tx_size) {
            data = br_ssl_engine_sendapp_buf(&client.eng, &size);
            if (size > tx_size-tx_offset) size = tx_size-tx_offset;
            memcpy(data, tx+tx_offset, size); tx_offset += size;
            br_ssl_engine_sendapp_ack(&client.eng, size);
            /* 整帧提交给 BearSSL 后立即安全擦除 tx[](含 CONNECT token 等敏感明文)并触发 TLS flush */
            if (tx_offset == tx_size) {
                tx_size = tx_offset = 0; clear_secret(tx, sizeof(tx));
                br_ssl_engine_flush(&client.eng, 0);
            }
        }
    }
    return 0;
}

/* 功能说明: 注册普通业务上行持久化回执回调及其上下文(handler 为 NULL 时返回 -1) */
int tl_client_set_receipt_handler(tl_uplink_receipt_handler handler, void *context)
{ receipt_handler=handler; receipt_context=context; return handler ? 0 : -1; }

/* 功能说明: 注册隔离原件持久化回执回调；若已存在普通回执回调，强制要求二者共用同一 context */
int tl_client_set_quarantine_handler(tl_quarantine_receipt_handler handler,void *context)
{if(!handler||(receipt_handler&&receipt_context!=context))return -1;quarantine_handler=handler;receipt_context=context;return 0;}
