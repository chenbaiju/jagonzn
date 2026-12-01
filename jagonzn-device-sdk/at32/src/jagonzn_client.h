/*
 * ============================================================================
 * 文件名称: jagonzn_client.h
 * 所属层级: L1 平台协议与安全核心层
 * 模块职责:
 *   Jagonzn 设备端核心 TLS 1.2 + MQTT 3.1.1 客户端状态机对外接口。
 *   统一管理：
 *   - 运行期配置校验与可信单调毫秒时钟(防 32 位 tick 回绕)；
 *   - BearSSL TLS 1.2 单套件安全连接与 HMAC-DRBG(SHA-256) 密码学随机源；
 *   - MQTT 认证建连、下行通配订阅、单在途 QoS 1 业务/状态上报、重连 DUP 续传与保活；
 *   - 下行命令调度、异步命令终态回传、业务/隔离持久化回执路由及设备密钥域隔离 HMAC；
 *   - 启动阶段 SRAM 共享工作区复用(仅初始化前允许借用，初始化后永久归 TLS 在线态)。
 * 外部依赖:
 *   - <stdint.h>, <stddef.h>
 *   - jagonzn_lock_uplink.h (提供 tl_lock_message 定义)
 *   - jagonzn_command.h (提供 tl_command_handler 定义)
 * 可移植性与约束:
 *   - 通过 tl_transport 非阻塞收发回调与底层 TCP/芯片(如 CH395)完全解耦，
 *     无硬件寄存器访问，可直接移植到其他 MCU 或在宿主机跑回环/仿真测试；
 *   - 单实例、零动态内存分配、主循环轮询模型(非线程安全，禁止在中断内调用)；
 *   - 遵循 C89/C99 及 ARMCC 5.06 兼容规范。
 * ============================================================================
 */
#ifndef JAGONZN_AT32_CLIENT_H
#define JAGONZN_AT32_CLIENT_H
#include <stdint.h>
#include <stddef.h>
#include "jagonzn_lock_uplink.h"
#include "jagonzn_command.h"

/* tl_test_config.ready 就绪魔数：ASCII "TLC1" (0x544C4331) */
#define TL_TEST_CONFIG_READY 0x544C4331u

/*
 * 客户端运行期 RAM 置备配置结构体(ABI 固定 700 字节):
 *   用于台架/自主启动向 L1 客户端注入设备身份、TLS CA 锚点、初始可信 UTC 时间与
 *   一次性随机熵；结构体不写 Flash，每次复位必须重新置备可信时间和随机种子。
 *   安全要求：本结构体实例必须位于独立 RAM 区，不得与 tl_client_startup_workspace()
 *   返回的共享区重叠；初始化成功后 entropy 字段会被立刻 volatile 清零。
 */
typedef struct {
    volatile uint32_t ready;     /* 置备完成标志，必须等于 TL_TEST_CONFIG_READY 才允许初始化 */
    uint32_t version;            /* 配置结构体版本号：1=秒级时间(utc_millis 须为 0)，2=支持毫秒余数 */
    uint32_t utc;                /* 置备时刻可信 Unix 秒级时间戳，须落在 [1704067200, 4102444799] (2024..2099) */
    unsigned char ip[4];         /* 平台 MQTT Broker 目标 IPv4 地址(供板级 TCP 建连使用) */
    uint16_t port;               /* 平台 MQTT over TLS 目标端口号(须非 0，通常 8883) */
    uint16_t dn_size;            /* 受信任 CA 主题 DER 编码(ca_dn)有效字节数，须在 [1, 256] */
    char hostname[65];           /* TLS SNI 与证书域名校验目标主机名(NUL 结尾，非空) */
    char project[65];            /* Jagonzn 项目标识 projectKey(NUL 结尾，1..64 受限字符) */
    char device[65];             /* Jagonzn 设备标识 deviceKey(NUL 结尾，1..64 受限字符) */
    char client_id[65];          /* MQTT Client ID(NUL 结尾，1..64 可见非空白 ASCII) */
    char token[65];              /* 设备认证密钥(NUL 结尾，必须为 64 字符小写十六进制) */
    unsigned char entropy[32];   /* 32 字节初始密码学随机种子(禁止全 0，init 后立即擦除) */
    unsigned char ca_dn[256];    /* 受信任根 CA 的 X.509 Subject DN DER 原始字节 */
    unsigned char ca_point[65];  /* 受信任根 CA 的 P-256 未压缩公钥点(首字节须为 0x04) */
    uint16_t utc_millis;         /* 置备时刻毫秒余数(0..999)；v2 复用原 700 字节末尾 2 字节对齐空间，v1 必须为 0。 */
} tl_test_config;

/*
 * 底层非阻塞字节流传输抽象接口(由板级 TCP/CH395 或测试桩实现):
 *   - send(data, len)    : 尝试发送最多 len 字节密文；返回 >0 表示已复制字节数，0 表示发送忙等待，-1 表示连接断开/错误。
 *   - receive(data, len) : 尝试接收最多 len 字节密文；返回 >0 表示已读字节数，0 表示暂无数据等待，-1 表示连接断开/错误。
 */
typedef struct {
    /* 非阻塞：返回已复制字节数、0等待、-1断开。 */
    int (*send)(const unsigned char *, size_t);
    int (*receive)(unsigned char *, size_t);
} tl_transport;

/*
 * 客户端只读诊断状态快照结构体:
 *   状态只含阶段/错误码/统计计数，绝不包含任何密钥、凭据或报文内容，可安全供调试器观测。
 */
typedef struct {
    volatile uint32_t phase;         /* 客户端大阶段：0=未初始化，1=已初始化/离线，2=TLS 握手中，3=MQTT 建连/订阅中，4=在线且已完成上报确认 */
    volatile uint32_t tls_error;     /* 最近一次 BearSSL 引擎关闭错误码(br_ssl_engine_last_error) */
    volatile uint32_t reports_acked; /* 本次启动累计收到 PUBACK 确认的上行发布计数 */
    volatile uint32_t reconnects;    /* 本次启动累计断开重连次数(tl_client_disconnected 递增) */
    volatile uint32_t mqtt_error;    /* 本次启动累计 MQTT 帧定界或协议违规错误次数 */
} tl_status;

/* 全局客户端运行态诊断观测结构体 */
extern volatile tl_status tl_diagnostics;

/*
 * 功能说明:
 *   在客户端初始化前向冷启动/自主引导流程出借内部 TLS 静态存储区(tls_storage)作为临时工作区，
 *   以复用大块 SRAM 降低 AT32 峰值内存占用；每次申请会先清零整块区域。
 *   仅初始化前可申请，tl_client_init() 成功后永久拒绝；ready 配置结构体不能放入该区。
 * 参数说明(按声明顺序):
 *   1. required (size_t) : 请求的工作区字节数，须 > 0 且 <= 内部 tls_storage 总容量。
 *   2. out      (void **): 输出指向工作区首地址(8 字节对齐)的指针，不得为 NULL。
 * 返回值:
 *   -  0 : 申请成功，*out 已指向清零后的共享存储区；
 *   - -1 : 已初始化、参数无效或请求容量超过内部存储上限。
 */
int tl_client_startup_workspace(size_t required,void **out);

/*
 * 功能说明:
 *   校验运行期配置结构体并初始化客户端核心状态(HMAC-DRBG 随机源、P-256 CA 信任锚点、
 *   单调时钟起点及内部命令缓存)，同时彻底清零并接管 tls_storage，擦除配置中的原始 entropy。
 *   初始化阶段会预编码一次 CONNECT 报文校验凭据合法性并立刻擦除缓冲，失败不启动网络。
 * 参数说明(按声明顺序):
 *   1. value (tl_test_config *): 位于独立常驻 RAM 区的已就绪配置结构体指针(后续运行期间必须保持有效)。
 *   2. ticks (uint32_t)        : 初始化时刻的本机 32 位单调毫秒滴答值，作为时钟换算起点。
 * 返回值:
 *   -  0 : 初始化成功，tl_diagnostics.phase 置 1；
 *   - -1 : 配置字段/时间戳/CA 公钥/全零熵/凭据校验失败，或 value 与内部共享存储区内存重叠。
 */
int tl_client_init(tl_test_config *, uint32_t);

/*
 * 功能说明:
 *   通知客户端底层 TCP 连接已建立，重置 BearSSL TLS 1.2 客户端引擎、设置 X.509 校验时间、
 *   配置半双工 2048 字节 TLS 缓冲、从 DRBG 注入 32 字节新鲜熵并启动针对 hostname 的 TLS 握手。
 * 参数说明(按声明顺序):
 *   1. ticks (uint32_t): TCP 建连完成时刻的本机 32 位单调毫秒滴答值。
 * 返回值:
 *   -  0 : TLS 握手上下文启动成功，tl_diagnostics.phase 置 2；
 *   - -1 : 客户端尚未初始化或 BearSSL 客户端复位失败。
 */
int tl_client_connected(uint32_t);

/*
 * 功能说明:
 *   非阻塞主循环轮询驱动函数：推进单调时钟、检测阶段超时(30s)与心跳超时(10s)，
 *   依次驱动 BearSSL 密文发送(SENDREC)、密文接收(RECVREC)、明文收包定界与业务路由(RECVAPP)
 *   以及按优先级调度上行 MQTT 报文发送(SENDAPP：下行 PUBACK > CONNECT > SUBSCRIBE >
 *   命令回复 > 业务/周期状态上报 > 10s 空闲 PINGREQ)。
 * 参数说明(按声明顺序):
 *   1. transport (const tl_transport *): 非阻塞底层收发回调表指针(send/receive 均须有效)。
 *   2. ticks     (uint32_t)            : 当前本机 32 位单调毫秒滴答值。
 * 返回值:
 *   -  0 : 本轮推进正常，连接保持活跃；
 *   - -1 : TLS 关闭/出错、超时、底层传输断开或 MQTT 协议错误，调用方应断开 TCP 并调用
 *          tl_client_disconnected() 进入重连流程。
 */
int tl_client_poll(const tl_transport *, uint32_t);

/*
 * 功能说明:
 *   通知客户端底层 TCP/TLS 连接已断开，复位传输收发缓冲与 MQTT 会话阶段，
 *   安全擦除 tx 缓冲和 tls_buffer 中的明文/密文与凭据，并递增重连计数。
 *   重要不变量：已提交的单个在途业务报文(report)会完整保留原业务 ID、时间与负载，
 *   重连恢复在线后仅置位 DUP 标志续传，不重新生成业务消息。
 * 参数说明:
 *   无参数 (void)。
 * 返回值:
 *   无返回值 (void)。
 */
void tl_client_disconnected(void);

/*
 * 功能说明:
 *   向客户端提交一条已编码 JSON 的业务上行消息(如属性、门磁/开锁/告警事件、隔离上报或日志)，
 *   立即按当前 project/device 与新 Packet ID 打包入单在途 report 缓冲等待发送。
 *   注意：收到 PUBACK 仅表示 MQTT Broker 接收确认，不代表平台数据库已持久化落库。
 * 参数说明(按声明顺序):
 *   1. message (const tl_lock_message *): 待发送的业务消息结构体指针(含 kind、size、json)。
 * 返回值:
 *   -  1 : 消息已成功编码并复制到单在途发送槽，等待在线发送；
 *   -  0 : 单在途槽位忙(上一条上报尚未收到 PUBACK)，调用方应稍后重试；
 *   - -1 : 未初始化、message 为 NULL 或消息编码失败。
 */
int tl_client_submit_lock(const tl_lock_message *);

/*
 * 功能说明:
 *   生成一条规范 36 字符小写 UUIDv7 文本(以 NUL 结尾，共 37 字节)：
 *   前 48 位采用当前非推进可信 UTC 毫秒时间，后 74 位随机位由内部 HMAC-DRBG 生成，
 *   适用于转换器/命令模块作为 tl_lock_id_provider 回调，全程不写 Flash。
 * 参数说明(按声明顺序):
 *   1. unused (void *)  : 兼容 tl_lock_id_provider 签名的占位上下文指针(内部忽略)。
 *   2. id     (char [37]): 输出 37 字节 UUIDv7 文本缓冲区，不得为 NULL。
 * 返回值:
 *   -  0 : 生成成功；
 *   - -1 : 客户端未初始化或 id 为 NULL。
 */
int tl_client_next_id(void *, char [37]);

/*
 * 功能说明:
 *   使用已初始化的 HMAC-DRBG 随机源生成 16 字节 RFC 4122 UUIDv4 原始字节
 *   (version=4, variant=10xx)，用作本次启动的诊断身份标识，不从设备时间派生。
 * 参数说明(按声明顺序):
 *   1. id (unsigned char [16]): 输出 16 字节原始 UUIDv4 缓冲区，不得为 NULL。
 * 返回值:
 *   -  0 : 生成成功；
 *   - -1 : 客户端未初始化或 id 为 NULL。
 */
int tl_client_boot_id(unsigned char [16]);

/*
 * 功能说明:
 *   显式启用下行诊断与命令接收通道(最初用于 C01 只读门态诊断)；
 *   门态数据必须来自已核验消抖采样，未初始化前无法上报成功状态；本函数不调用 UART。
 * 参数说明:
 *   无参数 (void)。
 * 返回值:
 *   -  0 : 启用成功；
 *   - -1 : 客户端尚未初始化。
 */
int tl_client_enable_door_diagnostic(void);

/*
 * 功能说明:
 *   更新客户端缓存的已消抖门磁开关状态(用于周期状态快照与无 door_reader 时的回退)。
 *   当 known=0 时清空门态快照，周期上报将省略 doorOpen，避免用未知值覆盖云端最后可信状态。
 * 参数说明(按声明顺序):
 *   1. known (unsigned): 门磁状态是否可信(0=未知，1=已知)。
 *   2. door  (unsigned): 门开合态(0=关闭，1=打开)。
 * 返回值:
 *   -  0 : 更新成功；
 *   - -1 : 未初始化、未启用诊断通道或参数超出 0/1。
 */
int tl_client_set_door_state(unsigned, unsigned);

/*
 * 功能说明:
 *   一次性更新周期属性快照所需的门磁状态与最近一帧有效锁控心跳状态(开锁次数、蓝牙状态)。
 *   参数组合经过严格一致性检查：状态未知时对应的观测字段必须为 0。
 * 参数说明(按声明顺序):
 *   1. known         (unsigned): 消抖门磁状态是否可信(0 或 1)。
 *   2. door          (unsigned): 门开合态(0 或 1；known=0 时必须为 0)。
 *   3. has_heartbeat (unsigned): 锁控心跳是否有效(0 或 1)。
 *   4. count         (uint32_t): 累计开锁次数(has_heartbeat=0 时必须为 0)。
 *   5. ble           (unsigned): 蓝牙是否已连接(0 或 1；has_heartbeat=0 时必须为 0)。
 * 返回值:
 *   -  0 : 快照更新成功；
 *   - -1 : 未初始化、布尔参数越界或“未知状态却携带非零观测值”非法组合。
 */
int tl_client_set_lock_status(unsigned, unsigned, unsigned, uint32_t, unsigned);

/*
 * 实时门磁读取回调函数类型:
 *   在解析下行命令的瞬间重新读取最新消抖门磁状态，避免因慢速 UART/TLS 解密导致
 *   使用过期的轮询入口快照；若回调返回非 0 或输出非法值(>1)，客户端按未知状态处理。
 * 参数说明(按声明顺序):
 *   1. known (unsigned *): 输出门态是否可信(0 或 1)。
 *   2. open  (unsigned *): 输出逻辑门开合态(0 或 1)。
 * 返回值:
 *   0 表示读取有效；非 0 表示采样失效(按未知处理)。
 */
typedef int (*tl_door_reader)(unsigned *, unsigned *);

/*
 * 功能说明:
 *   注册实时门磁读取回调，供下行命令(尤其是 readDoorState)解析时按需现读消抖门态。
 * 参数说明(按声明顺序):
 *   1. reader (tl_door_reader): 非空门态读取回调函数指针。
 * 返回值:
 *   -  0 : 注册成功；
 *   - -1 : 未初始化、未启用诊断通道或 reader 为 NULL。
 */
int tl_client_set_door_reader(tl_door_reader);

/*
 * 功能说明:
 *   查询客户端是否已完成 MQTT 认证(CONNACK)且完成下行主题订阅(SUBACK)。
 *   TCP/TLS 握手建立本身不代表 MQTT 业务就绪，只有 mqtt_phase >= 4 时才返回 1。
 * 参数说明:
 *   无参数 (void)。
 * 返回值:
 *   - 1 : 已初始化且 MQTT 认证与订阅均已完成(在线就绪)；
 *   - 0 : 未初始化或尚未完成订阅。
 */
int tl_client_is_online(void);

/*
 * 功能说明:
 *   注册外部业务命令执行器回调及其上下文，同时自动启用下行命令接收通道(diagnostic_enabled=1)。
 * 参数说明(按声明顺序):
 *   1. handler (tl_command_handler): 非空业务命令执行回调函数。
 *   2. context (void *)            : 透传给 handler 的业务运行时上下文指针。
 * 返回值:
 *   -  0 : 注册成功；
 *   - -1 : 未初始化或 handler 为 NULL。
 */
int tl_client_set_command_handler(tl_command_handler, void *);

/*
 * 功能说明:
 *   为周期在线状态快照显式绑定物模型语义版本号(MAJOR.MINOR.PATCH)；
 *   绑定后周期状态上报均携带该 modelVersion，不再使用存量省略版本兼容模式。
 *   约束：仅允许在无在途上报(report_size==0)时设置，且一旦设定不得改为其他版本。
 * 参数说明(按声明顺序):
 *   1. version (const char *): 合法的三段式物模型语义版本号字符串。
 * 返回值:
 *   -  0 : 绑定成功(或重复绑定相同版本号)；
 *   - -1 : 未初始化、版本号不合法、存在在途报文或试图切换为不同版本。
 */
int tl_client_set_model_version(const char *);

/*
 * 实时单调毫秒滴答读取回调函数类型:
 *   用于在命令处理或 UUIDv7 生成等路径实时读取最新单调毫秒计数(如 tl_millis)，
 *   而不必等待下一次主循环入口传参。
 * 返回值:
 *   当前 32 位单调毫秒滴答值。
 */
typedef uint32_t (*tl_tick_reader)(void);

/*
 * 功能说明:
 *   注册实时单调毫秒滴答读取回调，提升命令时间戳与 UUIDv7 签发时间的即时精度。
 * 参数说明(按声明顺序):
 *   1. reader (tl_tick_reader): 非空滴答读取回调函数指针。
 * 返回值:
 *   -  0 : 注册成功；
 *   - -1 : 未初始化或 reader 为 NULL。
 */
int tl_client_set_tick_reader(tl_tick_reader);

/*
 * 功能说明:
 *   非推进读取当前可信 Unix 毫秒时间：基于最近一次推进点 clock_last 计算
 *   (uint32_t)(ticks - clock_last) 增量，不修改内部 clock_last/elapsed_ms 状态。
 *   设计用意：慢速 I/O 后实时读取当前 tick 时，不会把随后仍携带旧 tick 的外层轮询
 *   入口误算为 32 位大回绕。
 * 参数说明(按声明顺序):
 *   1. ticks (uint32_t): 当前 32 位单调毫秒滴答值(须不早于上次推进点)。
 * 返回值:
 *   - >0 : 当前估算的 Unix 毫秒时间戳；
 *   -  0 : 客户端尚未初始化。
 */
uint64_t tl_client_time(uint32_t);

/*
 * 功能说明:
 *   显式推进客户端内部单调毫秒基准时钟(clock_last 与 elapsed_ms)，
 *   适用于长周期离线阶段在主循环定期调用，确保两次推进间隔远小于 32 位回绕周期(~49.7 天)。
 * 参数说明(按声明顺序):
 *   1. ticks (uint32_t): 当前 32 位单调毫秒滴答值。
 * 返回值:
 *   无返回值 (void)。
 */
void tl_client_update_clock(uint32_t);

/*
 * 功能说明:
 *   将已异步受理(ACK)但缺失可关联完成事实的命令明确更新为终态
 *   FAILED / EXECUTION_RESULT_UNKNOWN 并入队等待发送回复，沿用标准 FAILED 协议。
 * 参数说明(按声明顺序):
 *   1. id    (const char *): 目标命令的 36 字符 UUIDv7 命令 ID。
 *   2. ticks (uint32_t)    : 判定结果未知时刻的单调毫秒滴答值(用于生成 occurredAt)。
 * 返回值:
 *   - >0 : 已更新缓存槽位下标 + 1 且已加入回复发送队列；
 *   -  0 : 命中命令但已非 ACK 状态；
 *   - -1 : 未初始化、未注册 command_handler 或命令不存在/编码失败。
 */
int tl_client_unknown_command(const char *, uint32_t);

/*
 * 功能说明:
 *   将已异步受理(ACK)且获得明确执行事实的命令更新为终态 SUCCESS 并入队等待发送回复。
 * 参数说明(按声明顺序):
 *   1. id     (const char *): 目标命令的 36 字符 UUIDv7 命令 ID。
 *   2. output (const char *): 终态输出 JSON 对象文本(如 "{}" 或 "{\"unlockCount\":5}")。
 *   3. ticks  (uint32_t)    : 完成时刻的单调毫秒滴答值(用于生成 occurredAt)。
 * 返回值:
 *   - >0 : 已更新缓存槽位下标 + 1 且已加入回复发送队列；
 *   -  0 : 命中命令但已非 ACK 状态；
 *   - -1 : 未初始化、未注册 command_handler 或参数/编码失败。
 */
int tl_client_complete_command(const char *, const char *, uint32_t);

/*
 * 功能说明:
 *   查询当前是否有一条通过 tl_client_submit_lock() 或 tl_client_query_receipt()
 *   提交的业务/查询报文正在单在途槽位等待 PUBACK。
 * 参数说明:
 *   无参数 (void)。
 * 返回值:
 *   - 1 : 已初始化且业务上行报文在途未确认；
 *   - 0 : 未初始化或当前无业务上行报文在途。
 */
int tl_client_lock_pending(void);

/*
 * 功能说明:
 *   向平台发送上行消息持久化状态补查请求(TL_MQTT_RECEIPT_QUERY，路由
 *   tc/v1/<project>/<device>/up/uplink/receipt/query)，用于重连后确认原消息是否已入库。
 *   注意：该查询报文的 PUBACK 仅代表 Broker 收到查询，本身绝不构成删除本地发件箱来源的依据。
 * 参数说明(按声明顺序):
 *   1. id      (const char *): 待补查原上行消息的 36 字符规范 UUIDv7 messageId。
 *   2. version (const char *): 原上行消息对应的物模型语义版本号(须通过格式校验)。
 *   3. kind    (unsigned)    : 原上行消息类别(0=PROPERTY，1=EVENT)。
 * 返回值:
 *   -  1 : 补查请求已打包入单在途发送槽；
 *   -  0 : 单在途发送槽忙，稍后重试；
 *   - -1 : 未初始化、参数/UUID/版本非法或编码失败。
 */
int tl_client_query_receipt(const char *, const char *, unsigned);

/*
 * 功能说明:
 *   使用当前已置备的设备密钥(config->token)计算域隔离的 HMAC-SHA256 摘要：
 *   HMAC(key=token, msg="Jagonzn/JG-M01/command/v1" || project\0 || device\0 || bytes)。
 *   仅供命令日志防篡改、输入指纹与发件箱身份域绑定使用，绝不导出或暴露原始设备密钥；
 *   计算完毕立即以 volatile 方式擦除栈上的密钥与 HMAC 上下文。
 * 参数说明(按声明顺序):
 *   1. unused (void *)               : 兼容回调签名的占位上下文指针(内部忽略)。
 *   2. bytes  (const unsigned char *): 待计算摘要的输入字节流指针，不得为 NULL。
 *   3. size   (size_t)               : 输入字节流长度。
 *   4. out    (unsigned char [32])   : 输出 32 字节 HMAC-SHA256 摘要缓冲区，不得为 NULL。
 * 返回值:
 *   -  0 : 计算成功；
 *   - -1 : 客户端未初始化或 bytes/out 为 NULL。
 */
int tl_client_journal_digest(void *, const unsigned char *, size_t, unsigned char [32]);

/*
 * 业务上行持久化回执回调函数类型:
 *   当收到并经 tl_uplink_receipt_parse() 校验通过的 down/uplink/receipt 消息时触发。
 * 参数说明(按声明顺序):
 *   1. context (void *)      : 注册时绑定的运行时上下文指针。
 *   2. id      (const char *): 已持久化确认的 36 字符 UUIDv7 messageId。
 *   3. version (const char *): 已持久化确认的物模型语义版本号。
 *   4. kind    (unsigned)    : 消息类型(0=PROPERTY，1=EVENT)。
 * 返回值:
 *   业务回调自行约定(客户端内部忽略返回值，仅保证下行 MQTT PUBACK 正常回复)。
 */
typedef int (*tl_uplink_receipt_handler)(void *, const char *, const char *, unsigned);

/*
 * 功能说明:
 *   注册业务上行持久化回执(down/uplink/receipt)处理回调及其上下文。
 * 参数说明(按声明顺序):
 *   1. handler (tl_uplink_receipt_handler): 业务回执处理回调(传 NULL 将清空回调并返回 -1)。
 *   2. context (void *)                   : 透传给回执处理回调的运行时上下文指针。
 * 返回值:
 *   -  0 : handler 非 NULL，注册成功；
 *   - -1 : handler 为 NULL。
 */
int tl_client_set_receipt_handler(tl_uplink_receipt_handler, void *);

/*
 * 隔离原件持久化回执回调函数类型:
 *   与普通业务回执共用同一个运行时上下文(receipt_context)，原始下行回执 JSON
 *   未经修改直接交给专用精确匹配器(tl_quarantine_match)核验。
 * 参数说明(按声明顺序):
 *   1. context (void *)      : 共用的运行时上下文指针。
 *   2. body    (const char *): 下行隔离回执原始 JSON 字节流指针。
 *   3. size    (size_t)      : 下行 JSON 字节长度。
 * 返回值:
 *   匹配器校验结果(客户端内部忽略返回值)。
 */
typedef int (*tl_quarantine_receipt_handler)(void *,const char *,size_t);

/*
 * 功能说明:
 *   注册隔离原件持久化回执(down/quarantine/receipt)回调；
 *   若此前已注册普通业务回执回调，要求二者必须绑定同一个 context 指针，防止上下文串扰。
 * 参数说明(按声明顺序):
 *   1. handler (tl_quarantine_receipt_handler): 非空隔离回执回调函数。
 *   2. context (void *)                       : 运行时上下文指针(须与已注册 receipt_context 一致)。
 * 返回值:
 *   -  0 : 注册成功；
 *   - -1 : handler 为 NULL，或 context 与已注册的 receipt_handler 上下文不一致。
 */
int tl_client_set_quarantine_handler(tl_quarantine_receipt_handler,void *);
#endif
