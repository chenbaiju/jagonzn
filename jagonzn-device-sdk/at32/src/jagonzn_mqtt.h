/*
 * ============================================================================
 * 文件名称: jagonzn_mqtt.h
 * 所属层级: L1 平台协议与安全核心层
 * 模块职责:
 *   提供 Jagonzn 平台 MQTT 3.1.1 协议报文的无状态编码器与定界解析器：
 *   - 设备认证建连(CONNECT)、下行通配订阅(SUBSCRIBE)；
 *   - 平台白名单上行路由发布(PUBLISH，统一 QoS 1、非 retained)、周期状态快照
 *     及下行命令回复报文编码；
 *   - 接收流定界(tl_mqtt_frame)以及物模型语义版本号、UTC 时间文本的严格校验。
 * 外部依赖:
 *   - <stddef.h>, <stdint.h>
 *   - 实现层仅依赖标准字符串库与 jagonzn_format.h
 * 可移植性与约束:
 *   - 纯内存无状态编解码，无全局状态、无堆分配、无网络/硬件依赖，可直接跨 MCU
 *     与宿主机测试复用；
 *   - 所有上行路由严格受限于平台协议白名单(tc/v1/<project>/<device>/...)，
 *     重发仅翻转固定报头 DUP 标志位，不改动业务 messageId、时间戳与载荷。
 * ============================================================================
 */
#ifndef JAGONZN_AT32_MQTT_H
#define JAGONZN_AT32_MQTT_H

#include <stddef.h>
#include <stdint.h>

/*
 * 允许的上行 PUBLISH 业务路由枚举(对应 tc/v1/<project>/<device>/up/<suffix>):
 *   - TL_MQTT_PROPERTY          (0): "property/report"         周期/事件属性上报
 *   - TL_MQTT_DOOR_CHANGED      (1): "event/doorChanged"       门磁开合状态变化事件
 *   - TL_MQTT_UNLOCK_RECORD     (2): "event/unlockRecord"      开锁记录事件
 *   - TL_MQTT_ABNORMAL_OPEN     (3): "event/abnormalOpen"      异常开门告警事件
 *   - TL_MQTT_PASSWORD_TRIAL    (4): "event/passwordTrialLimit"密码试错超限告警事件
 *   - TL_MQTT_TAMPER_NOTICE     (5): "event/tamperNotice"      防拆/撬锁告警事件
 *   - TL_MQTT_RECEIPT_QUERY     (6): "uplink/receipt/query"    上行消息落库回执补查
 *   - TL_MQTT_QUARANTINE_REPORT (7): "quarantine/report"       隔离原件证据上报
 *   - TL_MQTT_QUARANTINE_QUERY  (8): "quarantine/receipt/query"隔离原件回执补查
 *   - TL_MQTT_RUNTIME_LOG       (9): "log"                     运行态存储/诊断日志上报
 */
enum {
    TL_MQTT_PROPERTY = 0, TL_MQTT_DOOR_CHANGED, TL_MQTT_UNLOCK_RECORD,
    TL_MQTT_ABNORMAL_OPEN, TL_MQTT_PASSWORD_TRIAL, TL_MQTT_TAMPER_NOTICE, TL_MQTT_RECEIPT_QUERY,
    TL_MQTT_QUARANTINE_REPORT,TL_MQTT_QUARANTINE_QUERY,TL_MQTT_RUNTIME_LOG
};

/*
 * 功能说明:
 *   将业务层已构建好的 JSON 载荷封装为 MQTT 3.1.1 QoS 1 非 retained PUBLISH 报文。
 *   只允许上方枚举列举的 10 条白名单上行路由，拒绝任意自定义 topic。
 * 参数说明(按声明顺序):
 *   1. buffer    (unsigned char *): 输出 MQTT 报文缓冲区，不得为 NULL。
 *   2. capacity  (size_t)         : buffer 总字节容量。
 *   3. project   (const char *)   : 项目标识(projectKey，1..64 字节受限字母数字/_/-)。
 *   4. device    (const char *)   : 设备标识(deviceKey，1..64 字节受限字母数字/_/-)。
 *   5. kind      (unsigned)       : 上行路由类型枚举值(TL_MQTT_PROPERTY .. TL_MQTT_RUNTIME_LOG)。
 *   6. json      (const char *)   : JSON 载荷首地址，长度须在 [2, 511]，首尾须为 '{'/' }'，
 *                                   且不得包含内嵌 NUL 字节。
 *   7. length    (size_t)         : JSON 载荷字节数(不含结尾 NUL)。
 *   8. packet_id (uint16_t)       : MQTT Packet Identifier，必须非 0。
 *   9. duplicate (int)            : 重发标志(0=首次发送 0x32，非 0=置 DUP 位 0x3A)。
 * 返回值:
 *   - >0 : 编码后的完整 MQTT 报文总字节数；
 *   - -1 : 任意参数非法、路由越界、JSON 边界不合法或缓冲区容量不足。
 */
int tl_mqtt_publish(unsigned char *, size_t, const char *, const char *,
                     unsigned, const char *, size_t, uint16_t, int);

/*
 * 功能说明:
 *   编码 MQTT 3.1.1 CONNECT 建连报文(CleanSession=1, KeepAlive=30s, 启用用户名与密码)。
 *   用户名编码为 "<project>/<device>"，密码为 64 位小写十六进制设备密钥 token。
 *   (最初作为原板最小测试客户端的建连原语，现为整个设备端统一建连入口。)
 * 参数说明(按声明顺序):
 *   1. buffer    (unsigned char *): 输出 CONNECT 报文缓冲区。
 *   2. capacity  (size_t)         : buffer 总容量。
 *   3. project   (const char *)   : 合法项目标识(projectKey)。
 *   4. device    (const char *)   : 合法设备标识(deviceKey)。
 *   5. client_id (const char *)   : 客户端 ID(1..64 字节可见非空白 ASCII 0x21..0x7E)。
 *   6. token     (const char *)   : 设备密钥(必须严格为 64 字符小写十六进制，不接受截断)。
 * 返回值:
 *   - >0 : 编码后的 CONNECT 报文总字节数；
 *   - -1 : 参数非法、凭据格式不符或缓冲区不足。
 */
int tl_mqtt_connect(unsigned char *, size_t, const char *, const char *,
                    const char *, const char *);

/*
 * 功能说明:
 *   编码 MQTT 3.1.1 SUBSCRIBE 报文，订阅本设备全部下行通道
 *   "tc/v1/<project>/<device>/down/#"，请求 QoS 1。
 * 参数说明(按声明顺序):
 *   1. buffer    (unsigned char *): 输出 SUBSCRIBE 报文缓冲区。
 *   2. capacity  (size_t)         : buffer 总容量。
 *   3. project   (const char *)   : 合法项目标识(projectKey)。
 *   4. device    (const char *)   : 合法设备标识(deviceKey)。
 *   5. packet_id (uint16_t)       : MQTT Packet Identifier，必须非 0。
 * 返回值:
 *   - >0 : 编码后的 SUBSCRIBE 报文总字节数；
 *   - -1 : 参数非法或缓冲区不足。
 */
int tl_mqtt_subscribe(unsigned char *, size_t, const char *, const char *, uint16_t);

/*
 * 功能说明:
 *   编码不含 modelVersion 字段的旧兼容格式在线心跳属性上报 PUBLISH 报文
 *   (仅包含 {"online":true}，内部转发至 tl_mqtt_online_version(..., version=NULL, ...))。
 * 参数说明(按声明顺序):
 *   1. buffer     (unsigned char *): 输出报文缓冲区。
 *   2. capacity   (size_t)         : buffer 总容量。
 *   3. project    (const char *)   : 合法项目标识。
 *   4. device     (const char *)   : 合法设备标识。
 *   5. message_id (const char *)   : 规范小写 36 字符 UUIDv7 业务消息 ID。
 *   6. utc        (const char *)   : 规范 ISO-8601 UTC 秒级时间("YYYY-MM-DDTHH:MM:SSZ")。
 *   7. packet_id  (uint16_t)       : 非零 MQTT Packet ID。
 *   8. duplicate  (int)            : 重发 DUP 标志(0=首传，非 0=重传)。
 * 返回值:
 *   - >0 : 编码后的 PUBLISH 报文字节数；
 *   - -1 : 参数或时间/UUID 非法或缓冲区不足。
 */
int tl_mqtt_online(unsigned char *, size_t, const char *, const char *,
                   const char *, const char *, uint16_t, int);

/*
 * 功能说明:
 *   校验物模型版本号字符串是否符合严格三段式语义版本 "MAJOR.MINOR.PATCH"：
 *   每段为 0..65535 的十进制无符号整数，禁止前导零(如 "01")与多余字符。
 * 参数说明(按声明顺序):
 *   1. version (const char *): 待校验的版本号字符串指针。
 * 返回值:
 *   - 1 : 版本号格式合法；
 *   - 0 : 指针为 NULL 或格式不符合要求。
 */
int tl_mqtt_model_version_valid(const char *);

/*
 * 功能说明:
 *   编码带可选 modelVersion 字段的在线心跳属性上报 PUBLISH 报文
 *   (路由为 tc/v1/<project>/<device>/up/property/report，QoS 1 非 retained)。
 * 参数说明(按声明顺序):
 *   1. buffer     (unsigned char *): 输出报文缓冲区。
 *   2. capacity   (size_t)         : buffer 总容量。
 *   3. project    (const char *)   : 合法项目标识。
 *   4. device     (const char *)   : 合法设备标识。
 *   5. message_id (const char *)   : 规范小写 36 字符 UUIDv7 业务消息 ID。
 *   6. utc        (const char *)   : 规范 UTC 时间文本("YYYY-MM-DDTHH:MM:SSZ")。
 *   7. version    (const char *)   : 可选物模型版本号；传 NULL 时省略 modelVersion 字段，
 *                                    非 NULL 时须通过 tl_mqtt_model_version_valid() 校验。
 *   8. packet_id  (uint16_t)       : 非零 MQTT Packet ID。
 *   9. duplicate  (int)            : 重发 DUP 标志(仅改变固定报头 DUP 位，不改负载)。
 * 返回值:
 *   - >0 : 编码后的 PUBLISH 报文字节数；
 *   - -1 : 任意字段校验失败或缓冲区不足。
 */
int tl_mqtt_online_version(unsigned char *, size_t, const char *, const char *,
                          const char *, const char *, const char *, uint16_t, int);

/*
 * 功能说明:
 *   编码周期属性快照 PUBLISH 报文：始终携带 "online":true，且仅当门磁采样或
 *   锁控心跳已核验可信时才按需附加 doorOpen、unlockCount、bleConnected 字段，
 *   绝不输出未确认的伪造默认值。
 * 参数说明(按声明顺序):
 *   1.  buffer          (unsigned char *): 输出报文缓冲区。
 *   2.  capacity        (size_t)         : buffer 总容量。
 *   3.  project         (const char *)   : 合法项目标识。
 *   4.  device          (const char *)   : 合法设备标识。
 *   5.  message_id      (const char *)   : 规范 UUIDv7 业务消息 ID。
 *   6.  utc             (const char *)   : 规范 UTC 时间文本("YYYY-MM-DDTHH:MM:SSZ")。
 *   7.  version         (const char *)   : 可选物模型版本号(可为 NULL)。
 *   8.  door_known      (unsigned)       : 门磁状态是否可信(0 或 1；为 0 时 door_open 必须为 0)。
 *   9.  door_open       (unsigned)       : 逻辑门开合态(0=关，1=开；仅 door_known=1 时序列化)。
 *   10. unlock_count    (uint32_t)       : 锁控心跳报告的累计开锁次数(仅 heartbeat_known=1 时序列化)。
 *   11. ble_connected   (unsigned)       : 蓝牙连接状态(0 或 1；仅 heartbeat_known=1 时序列化)。
 *   12. heartbeat_known (unsigned)       : 锁控心跳快照是否有效(0 或 1)。
 *   13. packet_id       (uint16_t)       : 非零 MQTT Packet ID。
 *   14. duplicate       (int)            : 重发 DUP 标志(0=首传，非 0=重传)。
 * 返回值:
 *   - >0 : 编码后的 PUBLISH 报文字节数；
 *   - -1 : 布尔域越界、状态组合非法、身份/时间/版本非法或缓冲区不足。
 */
int tl_mqtt_status_version(unsigned char *, size_t, const char *, const char *,
                          const char *, const char *, const char *, unsigned,
                          unsigned, uint32_t, unsigned, unsigned, uint16_t, int);

/*
 * 功能说明:
 *   对 TCP/TLS 解密后的字节流进行 MQTT 3.1.1 报文定界，解析固定报头与变长
 *   Remaining Length 字段，并拒绝保留报文类型、非最短变长编码及超限帧。
 * 参数说明(按声明顺序):
 *   1. data   (const unsigned char *): 接收缓冲区首地址。
 *   2. length (size_t)               : 缓冲区当前已收到的有效字节数。
 *   3. limit  (size_t)               : 允许接受的单帧最大字节上限(通常为接收缓冲区大小，须 >= 2)。
 *   4. total  (size_t *)             : 输出参数，当确定帧长且合法时写入该帧完整字节数。
 * 返回值:
 *   -  1 : 缓冲区头部已包含至少 1 个完整合法帧，*total 为该帧精确总字节数；
 *   -  0 : 当前数据合法但尚未收齐完整帧，等待更多字节；
 *   - -1 : 参数非法、报文类型保留(0/15)、变长编码非最短或帧总长超过 limit。
 */
int tl_mqtt_frame(const unsigned char *, size_t, size_t, size_t *);

/*
 * 功能说明:
 *   编码下行命令标准回复 PUBLISH 报文(QoS 1 非 retained)，路由固定为
 *   "tc/v1/<project>/<device>/up/command/<command_id>/reply"。
 *   command_id 必须来自已校验的下行命令，json 载荷由命令模块生成。
 * 参数说明(按声明顺序):
 *   1. buffer     (unsigned char *): 输出报文缓冲区。
 *   2. capacity   (size_t)         : buffer 总容量。
 *   3. project    (const char *)   : 合法项目标识。
 *   4. device     (const char *)   : 合法设备标识。
 *   5. command_id (const char *)   : 已校验的 36 字符规范小写 UUIDv7 命令 ID。
 *   6. json       (const char *)   : 回复 JSON 正文(长度 2..511，首尾为 '{'/' }'，无内嵌 NUL)。
 *   7. length     (size_t)         : 回复 JSON 字节数。
 *   8. packet_id  (uint16_t)       : 非零 MQTT Packet ID。
 *   9. duplicate  (int)            : 重发 DUP 标志(0=首传，非 0=重传)。
 * 返回值:
 *   - >0 : 编码后的 PUBLISH 回复报文字节数；
 *   - -1 : 任意参数、UUIDv7、JSON 边界校验失败或缓冲区不足。
 */
int tl_mqtt_command_reply(unsigned char *, size_t, const char *, const char *,
                          const char *, const char *, size_t, uint16_t, int);

/*
 * 功能说明:
 *   严格校验 ISO-8601 UTC 秒级时间字符串格式 "YYYY-MM-DDTHH:MM:SSZ"
 *   (长度固定 20 字符，年份 >= 1970，且按公历闰年规则核验每月实际最大天数)。
 * 参数说明(按声明顺序):
 *   1. text (const char *): 待校验的时间字符串指针。
 * 返回值:
 *   - 1 : 时间格式及公历日期/时分秒合法；
 *   - 0 : 指针为 NULL、格式不符或日期时间越界(如 2 月 29 日非闰年)。
 */
int tl_mqtt_valid_utc(const char *);

#endif
