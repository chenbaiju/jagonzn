/*
 * ============================================================================
 * 文件名称: jagonzn_command.h
 * 所属层级: L1 平台协议与安全核心层
 * 模块职责:
 *   提供 Jagonzn 下行命令与下行持久化回执的封闭有界 JSON 解析、去重缓存、
 *   调度分发、异步完成/未知终态更新以及命令回复报文封装能力：
 *   - 内置只读诊断命令 readDoorState(直接基于已消抖门态响应)；
 *   - 外部业务命令通过 tl_command_handler 接入，采用"先缓存 ACK 再执行"
 *     机制防止重入与丢失状态，并基于域隔离 HMAC 指纹做同 ID 冲突检测；
 *   - 解析云端下发的上行持久化回执(down/uplink/receipt)与隔离原件精确回执
 *     (down/quarantine/receipt)。
 * 外部依赖:
 *   - jagonzn_lock_uplink.h (引入 tl_lock_id_provider 与 jagonzn_mqtt.h)
 * 可移植性与约束:
 *   - 纯标准 C 内存逻辑，零堆分配、无串口/网络硬件耦合，可直接跨 MCU 与宿主机复用；
 *   - 封闭 JSON 约束：仅接受未转义可见 ASCII(0x20..0x7E，禁用反斜杠转义)，
 *     拒绝重复键、非法嵌套(深度 > 8)、超 64 节点及尾随字符；
 *   - RAM 缓存仅服务于当前启动周期；具有物理副作用的命令必须另由执行器持久去重。
 * ============================================================================
 */
#ifndef JAGONZN_COMMAND_H
#define JAGONZN_COMMAND_H
#include "jagonzn_lock_uplink.h"

/* 本次启动内 RAM 命令回复缓存槽位上限(满时背压返回 -2，不静默覆盖未确认回复) */
#define TL_COMMAND_CACHE_LIMIT 16
/* 单条命令回复 JSON 文本最大缓冲区字节数(含结尾 NUL) */
#define TL_COMMAND_REPLY_LIMIT 256

/*
 * 单条命令缓存与回复槽位结构体:
 *   保存命令身份、输入指纹及最近一次生成的回复 JSON(ACK / SUCCESS / FAILED)，
 *   用于同 commandId 幂等重放与冲突检测。
 * 字段说明:
 *   - command_id[37]   : 已校验的 36 字符小写 UUIDv7 命令 ID(含 NUL)。
 *   - command_key[65]  : 命令标识名称(如 "readDoorState"、"openLock"，含 NUL)。
 *   - json[...]        : 已构造的命令回复 JSON 正文(以 NUL 结尾)。
 *   - size             : json 有效字节数(不含结尾 NUL，严格 < TL_COMMAND_REPLY_LIMIT)。
 *   - input_empty      : 原始 input 是否为空对象 "{}" (1=空对象，0=非空)，用于冲突核对。
 *   - input_digest[32] : 对原始 input JSON 切片计算的 32 字节域隔离 HMAC 指纹(无指纹回调时全 0)。
 */
typedef struct {
    char command_id[37], command_key[65];
    char json[TL_COMMAND_REPLY_LIMIT];
    size_t size;
    unsigned input_empty;
    unsigned char input_digest[32];
} tl_command_reply;

/*
 * 运行期命令回复缓存容器结构体:
 *   生命周期仅绑定单次启动；通过 rejected_through_ms 单调水位线阻止已回收旧命令重放。
 * 字段说明:
 *   - replies[...]        : 活跃命令回复槽位数组(有效范围为 [0, count))。
 *   - count               : 当前已占用槽位数(0..TL_COMMAND_CACHE_LIMIT)。
 *   - rejected_through_ms : 垃圾回收推进后的单调截止时间戳(Unix 毫秒)；任何 UUIDv7 时间戳
 *                           <= rejected_through_ms 的未命中旧命令均会被直接拒绝。
 */
typedef struct {
    tl_command_reply replies[TL_COMMAND_CACHE_LIMIT];
    unsigned count;
    uint64_t rejected_through_ms;
} tl_command_cache;

/*
 * 下行命令 input 单个字段的零拷贝切片视图结构体:
 *   下行输入只持有当前接收缓冲区视图(生命周期仅限于 handler 回调期间)；
 *   执行器不得保存密码明文或悬空保留本结构体指针。
 * 字段说明:
 *   - key      : 字段名起始指针(已去除首尾双引号，非 NUL 结尾)。
 *   - value    : 字段值起始指针(字符串类型已去除首尾双引号；数字/字面量指向原始切片，非 NUL 结尾)。
 *   - key_size : 字段名字节长度。
 *   - size     : 字段值字节长度。
 *   - type     : JSON 值类型标记：'"'=字符串，'N'=数字，'{'=对象，'['=数组，'t'/'f'/'n'=布尔/null。
 */
typedef struct { const char *key, *value; size_t key_size, size; char type; } tl_command_field;

/*
 * 下行命令 input 顶层对象解码视图结构体:
 * 字段说明:
 *   - fields[16] : 解析出的顶层键值对数组(最多支持 16 个字段)。
 *   - count      : 实际字段数量(0..16)。
 *   - object     : input 是否为合法且字段数 <= 16 的 JSON 对象(1=是，0=否/非对象/超 16 字段)。
 */
typedef struct { tl_command_field fields[16]; unsigned count, object; } tl_command_input;

/*
 * 输入指纹回调函数类型(通常绑定 tl_client_journal_digest):
 *   用于对下行命令原始 input JSON 字节计算域隔离 32 字节 HMAC-SHA256，避免将
 *   敏感输入明文留在 RAM 缓存中，同时能精确检测相同 commandId 携带不同输入的冲突。
 * 参数说明(按声明顺序):
 *   1. context (void *)               : 调用方上下文指针。
 *   2. data    (const unsigned char *): 待摘要的原始 input JSON 切片首地址。
 *   3. size    (size_t)               : 原始 input JSON 切片字节长度。
 *   4. out     (unsigned char [32])   : 输出 32 字节摘要缓冲区。
 * 返回值:
 *   0 表示计算成功；非 0 表示失败(调度器将拒绝该命令)。
 */
typedef int (*tl_command_fingerprint)(void *, const unsigned char *, size_t, unsigned char [32]);

/*
 * 业务命令执行器回调函数类型:
 *   返回值语义：0 为异步已受理(保持 ACK 等待后续 tl_command_complete/unknown)，
 *   >0 为同步事实完成(SUCCESS)，<0 为失败(FAILED，含专用结果未知错误码，
 *   不代表已证明物理动作失败)。
 *   output 与 *error 必须是受限可见 ASCII，且 output 为合法 JSON 对象文本(初始为 "{}")。
 * 参数说明(按声明顺序):
 *   1. context    (void *)                    : 注册时透传的业务运行时上下文指针。
 *   2. command_id (const char *)              : 已校验的 36 字符 UUIDv7 命令 ID。
 *   3. command_key(const char *)              : 命令名字符串(1..64 字符)。
 *   4. input      (const tl_command_input *)  : 命令 input 对象的只读零拷贝字段视图。
 *   5. output     (char *)                    : 输出 SUCCESS 时的 JSON 对象缓冲区(初始预填 "{}")。
 *   6. capacity   (size_t)                    : output 缓冲区容量(调用方当前传入 80 字节)。
 *   7. error      (const char **)             : 输出 FAILED 时的错误码常量字符串指针(可为 NULL，
 *                                               返回 <0 且未指定时默认使用 "INVALID_INPUT")。
 * 返回值:
 *   0=保持 ACK；>0=立即可用 SUCCESS；<0=立即 FAILED。
 */
typedef int (*tl_command_handler)(void *, const char *, const char *, const tl_command_input *,
                                  char *, size_t, const char **);

/*
 * 功能说明:
 *   从 tl_command_input 中提取指定键名的无符号 32 位十进制整数(拒绝负数、小数、科学计数法与溢出)。
 * 参数说明(按声明顺序):
 *   1. input (const tl_command_input *): 已解码的命令输入视图。
 *   2. key   (const char *)            : 待查找的字段名(NUL 结尾)。
 *   3. out   (uint32_t *)              : 输出解析结果，仅在返回 0 时更新。
 * 返回值:
 *   0 成功；-1 键不存在、值非纯数字、参数非法或超过 UINT32_MAX。
 */
int tl_command_field_uint(const tl_command_input *, const char *, uint32_t *);

/*
 * 功能说明:
 *   从 tl_command_input 中提取指定键名的字符串字段并拷贝为 NUL 结尾文本。
 * 参数说明(按声明顺序):
 *   1. input    (const tl_command_input *): 已解码的命令输入视图。
 *   2. key      (const char *)            : 待查找的字段名。
 *   3. out      (char *)                  : 输出字符缓冲区。
 *   4. capacity (size_t)                  : out 容量(须严格大于字段长度以容纳 NUL)。
 * 返回值:
 *   0 成功；-1 键不存在、字段非字符串类型或缓冲区容量不足。
 */
int tl_command_field_text(const tl_command_input *, const char *, char *, size_t);

/*
 * 功能说明:
 *   从 tl_command_input 中提取指定键名的定长十六进制字符串(大小写均可)并解码为原始字节。
 *   遇到非法十六进制字符时会立即清零 out 以防残留半截敏感字节。
 * 参数说明(按声明顺序):
 *   1. input (const tl_command_input *): 已解码的命令输入视图。
 *   2. key   (const char *)            : 待查找的字段名。
 *   3. out   (unsigned char *)         : 输出原始字节缓冲区。
 *   4. size  (size_t)                  : 期望解码出的字节数(JSON 字符串长度必须严格等于 size * 2)。
 * 返回值:
 *   0 成功；-1 键不存在、非字符串、长度不等于 size*2 或包含非十六进制字符。
 */
int tl_command_field_hex(const tl_command_input *, const char *, unsigned char *, size_t);

/*
 * 功能说明:
 *   封闭白名单校验：检查 input 对象中的所有键名是否都包含在逗号分隔的允许列表 keys 中，
 *   拒绝任何未知多余字段(空字符串 "" 表示要求 input 必须为空对象 "{}")。
 * 参数说明(按声明顺序):
 *   1. input (const tl_command_input *): 已解码的命令输入视图(必须为有效对象)。
 *   2. keys  (const char *)            : 逗号分隔的允许键名白名单(如 "requestId,sealed" 或 "")。
 * 返回值:
 *   0 全部键均在白名单内；-1 input 无效或出现未允许的多余字段。
 */
int tl_command_input_keys(const tl_command_input *, const char *);

/*
 * 功能说明:
 *   下行命令总调度入口：校验主题、UUIDv7 命令 ID、封闭顶层 JSON(targetDeviceKey /
 *   commandKey / input / 可选正整数 attempt)，完成幂等重放/冲突检测与时间水位线过滤；
 *   对内置命令 readDoorState 直接使用消抖门态构造回复，对其他命令先占位缓存 ACK
 *   再交由外部 handler 执行。
 * 参数说明(按声明顺序):
 *   1.  cache       (tl_command_cache *)    : 命令回复缓存上下文。
 *   2.  project     (const char *)          : 本机项目标识(用于前缀比对)。
 *   3.  device      (const char *)          : 本机设备标识(同时核对 topic 与 targetDeviceKey)。
 *   4.  topic       (const char *)          : 下行 MQTT 主题("tc/v1/<project>/<device>/down/command/<uuid7>")。
 *   5.  json        (const char *)          : 下行命令原始 JSON 载荷。
 *   6.  size        (size_t)                : JSON 字节长度(须在 [2, 511])。
 *   7.  known       (unsigned)              : 当前消抖门磁状态是否可信(0 或 1)。
 *   8.  door        (unsigned)              : 当前消抖逻辑门开合态(0=关，1=开)。
 *   9.  utc         (const char *)          : 当前规范 UTC 时间("YYYY-MM-DDTHH:MM:SSZ")。
 *   10. next_id     (tl_lock_id_provider)   : 回复报文 UUIDv7 生成器回调。
 *   11. context     (void *)                : 透传给 next_id / fingerprint / handler 的上下文指针。
 *   12. fingerprint (tl_command_fingerprint): input 摘要回调(当 handler 非 NULL 时必须提供)。
 *   13. handler     (tl_command_handler)    : 外部业务命令执行器回调(可为 NULL，此时仅支持 readDoorState)。
 * 返回值:
 *   - >0 : 回复所在缓存槽位下标 + 1(1..TL_COMMAND_CACHE_LIMIT)，供上层入队发送；
 *   - -1 : 主题/JSON/目标设备/UUID/参数非法、同 ID 输入冲突或命中已回收旧时间窗口；
 *   - -2 : 缓存已满(背压拒绝，不伪造成功也不覆盖旧槽位)。
 */
int tl_command_dispatch(tl_command_cache *, const char *, const char *, const char *,
    const char *, size_t, unsigned, unsigned, const char *, tl_lock_id_provider, void *,
    tl_command_fingerprint, tl_command_handler);

/*
 * 功能说明:
 *   将处于 ACK 状态的异步命令槽位更新为终态 SUCCESS 回复(分配新的 UUIDv7 messageId)，
 *   只原地更新缓存槽位，不修改已复制到 MQTT 在途发送缓冲区中的旧 ACK 报文。
 * 参数说明(按声明顺序):
 *   1. cache   (tl_command_cache *) : 命令回复缓存上下文。
 *   2. id      (const char *)       : 目标命令的 36 字符 UUIDv7 命令 ID。
 *   3. output  (const char *)       : 终态 JSON output 片段(如 "{}" 或 "{\"unlockCount\":3}")。
 *   4. utc     (const char *)       : 完成时刻规范 UTC 时间文本("YYYY-MM-DDTHH:MM:SSZ")。
 *   5. next_id (tl_lock_id_provider): 新回复消息 UUIDv7 生成回调。
 *   6. context (void *)             : 透传给 next_id 的上下文指针。
 * 返回值:
 *   - >0 : 已更新槽位下标 + 1，供调用方重新排队发送 SUCCESS 回复；
 *   -  0 : 命中该命令 ID 但当前已非 ACK 状态(已是终态，幂等忽略)；
 *   - -1 : 参数无效、未找到该命令 ID、新 ID 生成失败或 JSON 超过回复缓存上限。
 */
int tl_command_complete(tl_command_cache *, const char *, const char *, const char *,
                         tl_lock_id_provider, void *);

/*
 * 功能说明:
 *   初始化(清零)运行期命令回复缓存。
 *   缓存仅属于当前启动；满时返回背压 -2。具有物理副作用的命令另外必须由执行器持久去重。
 * 参数说明(按声明顺序):
 *   1. cache (tl_command_cache *): 待初始化的命令缓存结构体指针(传 NULL 时安全忽略)。
 * 返回值:
 *   无返回值 (void)。
 */
void tl_command_init(tl_command_cache *);

/*
 * 功能说明:
 *   在无在途/待排队回复的空闲窗口调用，回收 UUIDv7 时间戳早于 (now - 20000ms) 的
 *   RAM 命令槽位，并单调推进 rejected_through_ms 水位线；此后若再收到早于该水位线的
 *   旧命令 ID 只会被直接拒绝，不会重新触发门态采样或执行锁控动作。
 * 参数说明(按声明顺序):
 *   1. cache (tl_command_cache *): 命令回复缓存上下文。
 *   2. now   (uint64_t)          : 当前可信 Unix 毫秒时间(须落在 2024-01-01..2099-12-31)。
 * 返回值:
 *   无返回值 (void)。
 */
void tl_command_collect(tl_command_cache *,uint64_t);

/*
 * 功能说明:
 *   仅启用内置只读诊断命令 readDoorState 的简化调度入口(内部等价于
 *   tl_command_dispatch(..., fingerprint=NULL, handler=NULL))。
 *   known/door 只应接收经消抖核验后的可信门状态。
 * 参数说明(按声明顺序):
 *   1.  cache   (tl_command_cache *) : 命令回复缓存上下文。
 *   2.  project (const char *)       : 本机项目标识。
 *   3.  device  (const char *)       : 本机设备标识。
 *   4.  topic   (const char *)       : 下行命令 MQTT 主题。
 *   5.  json    (const char *)       : 下行命令 JSON 载荷。
 *   6.  size    (size_t)             : JSON 载荷字节数。
 *   7.  known   (unsigned)           : 门磁消抖状态是否已知(0 或 1)。
 *   8.  door    (unsigned)           : 门磁逻辑开合态(0=关，1=开)。
 *   9.  utc     (const char *)       : 当前规范 UTC 时间文本。
 *   10. next_id (tl_lock_id_provider): 回复消息 UUIDv7 生成回调。
 *   11. context (void *)             : 透传给 next_id 的上下文指针。
 * 返回值:
 *   - >0 : 缓存槽位下标 + 1；
 *   - -1 : 拒绝或冲突；
 *   - -2 : 缓存已满。
 */
int tl_command_read(tl_command_cache *, const char *, const char *, const char *,
                    const char *, size_t, unsigned, unsigned, const char *,
                    tl_lock_id_provider, void *);

/*
 * 功能说明:
 *   将已下发执行但缺少可关联完成事实的 ACK 命令槽位更新为终态
 *   FAILED / errorCode="EXECUTION_RESULT_UNKNOWN"，明确向云端报告结果未知，
 *   而不虚假声明物理执行失败或成功。
 * 参数说明(按声明顺序):
 *   1. cache   (tl_command_cache *) : 命令回复缓存上下文。
 *   2. id      (const char *)       : 目标命令 36 字符 UUIDv7 命令 ID。
 *   3. utc     (const char *)       : 上报时刻规范 UTC 时间文本。
 *   4. next_id (tl_lock_id_provider): 新回复消息 UUIDv7 生成回调。
 *   5. context (void *)             : 透传给 next_id 的上下文指针。
 * 返回值:
 *   - >0 : 已更新槽位下标 + 1，供上层排队发送；
 *   -  0 : 命中该命令 ID 但已非 ACK 状态；
 *   - -1 : 参数无效、未找到该命令或编码失败。
 */
int tl_command_unknown(tl_command_cache *, const char *, const char *, tl_lock_id_provider, void *);

/*
 * 功能说明:
 *   将单条已缓存的命令回复结构体封装为 MQTT QoS 1 非 retained PUBLISH 报文
 *   (转发至 tl_mqtt_command_reply)。
 * 参数说明(按声明顺序):
 *   1. reply     (const tl_command_reply *): 待发送的命令回复缓存条目。
 *   2. buffer    (unsigned char *)         : 输出 MQTT 报文缓冲区。
 *   3. size      (size_t)                  : buffer 总字节容量。
 *   4. project   (const char *)            : 本机项目标识。
 *   5. device    (const char *)            : 本机设备标识。
 *   6. packet_id (uint16_t)                : 非零 MQTT Packet Identifier。
 *   7. duplicate (int)                     : 重发 DUP 标志(0=首传，非 0=置 DUP 位)。
 * 返回值:
 *   - >0 : 编码后的 MQTT 报文字节总数；
 *   - -1 : reply 为 NULL、内部长度非法或 MQTT 编码失败。
 */
int tl_command_reply_encode(const tl_command_reply *, unsigned char *, size_t,
                            const char *, const char *, uint16_t, int);

/*
 * 功能说明:
 *   对平台下发的业务上行已入库回执(down/uplink/receipt)执行封闭有界 JSON 解析；
 *   本接口仅解析确认回执，不触发命令缓存或串口执行。
 *   要求顶层恰好包含 4 个字段：messageId(UUIDv7)、modelVersion(合法语义版本)、
 *   kind("PROPERTY"->0 / "EVENT"->1)、status(必须为 "PERSISTED")。
 * 参数说明(按声明顺序):
 *   1. json    (const char *): 下行回执 JSON 原始字节流(长度须在 [2, 256])。
 *   2. size    (size_t)      : JSON 字节长度。
 *   3. id      (char [37])   : 输出已校验的 36 字符 UUIDv7 messageId(以 NUL 结尾)。
 *   4. version (char [33])   : 输出已校验的语义版本号 modelVersion(以 NUL 结尾)。
 *   5. kind    (unsigned *)  : 输出消息类别(0=PROPERTY，1=EVENT)。
 * 返回值:
 *   -  0 : 回执合法且状态为 PERSISTED，输出参数已更新；
 *   - -1 : JSON 非法、字段增减/重复、状态非 PERSISTED 或 UUID/版本校验失败。
 */
int tl_uplink_receipt_parse(const char *, size_t, char [37], char [33], unsigned *);

/*
 * 功能说明:
 *   对平台下发的专用隔离原件持久化回执(down/quarantine/receipt)执行封闭有界 JSON
 *   校验与全字段精确匹配：要求顶层恰好 6 个字段(version=1、sourceRecordId、
 *   modelVersion、identityDigest、entrySha256、status="PERSISTED")且全部精确命中。
 * 参数说明(按声明顺序):
 *   1. json     (const char *): 下行隔离回执 JSON 原始字节流(长度须在 [2, 512])。
 *   2. size     (size_t)      : JSON 字节长度。
 *   3. id       (const char *): 期望匹配的 sourceRecordId 文本(36 字符 UUIDv7)。
 *   4. model    (const char *): 期望匹配的物模型版本号 modelVersion。
 *   5. identity (const char *): 期望匹配的 64 字符小写十六进制银行身份摘要 identityDigest。
 *   6. digest   (const char *): 期望匹配的 64 字符小写十六进制 96B 原件摘要 entrySha256。
 * 返回值:
 *   -  0 : JSON 封闭合法且 6 个字段全部精确匹配；
 *   - -1 : 参数无效、语法非法、缺少/多余字段或任一字段值不匹配。
 */
int tl_quarantine_receipt_match(const char *,size_t,const char *,const char *,const char *,const char *);
#endif
