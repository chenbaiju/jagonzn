/*
 * ============================================================================
 * 文件名称: jagonzn_quarantine.h
 * 所属层级: L1 平台协议与安全核心层
 * 模块职责:
 *   负责无法走常规业务转换通道的隔离/异常/历史遗留原件(quarantine entry)
 *   的证据上报(quarantine/report)、持久化状态补查(quarantine/receipt/query)
 *   以及云端专用持久化回执的精确匹配，确保原始证据经平台原子落库后才允许
 *   从 Flash 发件箱/隔离库/溢出库删除。
 * 外部依赖:
 *   - jagonzn_lock_outbox.h (提供 tl_lock_outbox、tl_outbox_entry 与隔离扫描接口)
 * 可移植性与约束:
 *   - 纯内存编解码与摘要计算(实现层依赖 BearSSL SHA-256 及封闭 JSON 匹配器)，
 *     与具体硬件平台解耦；
 *   - 严格控制结构体尺寸：运行时直接借用 tl_lock_batch 中空闲的第 3 消息槽
 *     (<= TL_LOCK_JSON_LIMIT 字节)暂存 tl_quarantine_pending，不额外增加常驻 RAM 缓冲。
 * ============================================================================
 */
#ifndef JAGONZN_QUARANTINE_H
#define JAGONZN_QUARANTINE_H
#include "jagonzn_lock_outbox.h"

/*
 * 待确认隔离原件上下文结构体:
 *   运行时借用已存在批次(tl_lock_batch)的空闲消息槽保存，不增加永久原件缓冲
 *   (编译期由调用方静态断言 sizeof(tl_quarantine_pending) <= TL_LOCK_JSON_LIMIT)。
 * 字段说明:
 *   - entry        : 从 Flash 某银行读出的完整发件箱原件副本(96 字节逻辑内容)。
 *   - model[33]    : 该原件所属的物模型语义版本号(以 NUL 结尾，最长 32 字符)。
 *   - identity[32] : 当前发件箱绑定的 32 字节设备密钥域身份摘要(identity_digest)。
 *   - digest[32]   : 对 entry 按 96 字节跨端小端线协议编码后计算的 SHA-256 摘要。
 *   - bank         : 原件所在持久库编号(0=主发件箱，1=独立隔离库，2=报警溢出库)。
 *   - acked        : 是否已收到并通过云端专用持久化回执精确匹配(0=未确认，1=已确认)。
 */
typedef struct{tl_outbox_entry entry;char model[33];unsigned char identity[32],digest[32];unsigned bank,acked;}tl_quarantine_pending;

/*
 * 功能说明:
 *   从三库(主/隔离/溢出)中轮询挑选下一条待隔离上报的原件，填充待确认上下文
 *   并构造对应的 MQTT 上行 JSON 载荷(TL_MQTT_QUARANTINE_REPORT)。
 * 参数说明(按声明顺序):
 *   1. outbox  (tl_lock_outbox *)       : 已打开并挂载储备区的持久发件箱上下文指针。
 *   2. cursor  (unsigned *)             : 轮询扫描游标指针(0..26 跨三库循环推进)。
 *   3. pending (tl_quarantine_pending *): 输出待确认隔离原件上下文，入口会先清零。
 *   4. message (tl_lock_message *)      : 输出可直接提交给 tl_client_submit_lock() 的
 *                                         隔离上报消息(kind 设为 TL_MQTT_QUARANTINE_REPORT)。
 * 返回值:
 *   -  1 : 成功选中一条隔离原件，pending 与 message 均已就绪；
 *   -  0 : 当前三库均无可隔离上报原件；
 *   - <0 : 参数无效、JSON 缓冲区不足(-1)或底层 Flash 读取错误(如 TL_JOURNAL_IO)。
 */
int tl_quarantine_prepare(tl_lock_outbox *,unsigned *,tl_quarantine_pending *,tl_lock_message *);

/*
 * 功能说明:
 *   针对已处于待确认状态的隔离原件，构造云端持久化回执补查 JSON 消息
 *   (TL_MQTT_QUARANTINE_QUERY)，用于在重连或回执丢失后查询平台落库结果。
 * 参数说明(按声明顺序):
 *   1. pending (const tl_quarantine_pending *): 已由 tl_quarantine_prepare() 填充的待确认上下文。
 *   2. message (tl_lock_message *)            : 输出补查消息结构体(kind 设为 TL_MQTT_QUARANTINE_QUERY)。
 * 返回值:
 *   -  1 : 补查消息构造成功；
 *   - -1 : 指针参数为 NULL 或格式化超出 message->json 容量。
 */
int tl_quarantine_query(const tl_quarantine_pending *,tl_lock_message *);

/*
 * 功能说明:
 *   校验云端下发的隔离原件持久化回执 JSON 是否与当前待确认原件完全匹配。
 *   必须同时匹配协议版本(1)、sourceRecordId、modelVersion、identityDigest、
 *   entrySha256 以及 status="PERSISTED"，全部命中才允许上层标记 acked 并执行删除。
 * 参数说明(按声明顺序):
 *   1. pending (const tl_quarantine_pending *): 当前在途的待确认隔离原件上下文。
 *   2. body    (const char *)                 : 下行 MQTT 隔离回执原始 JSON 字节指针。
 *   3. size    (size_t)                       : 下行 JSON 字节长度。
 * 返回值:
 *   -  0 : 回执 JSON 语法封闭合法且 6 个校验字段与 pending 100% 精确一致；
 *   - -1 : pending 为 NULL、JSON 非法或任意字段不匹配。
 */
int tl_quarantine_match(const tl_quarantine_pending *,const char *,size_t);
#endif
