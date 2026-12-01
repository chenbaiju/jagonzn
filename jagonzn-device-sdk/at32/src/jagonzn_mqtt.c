/*
 * ============================================================================
 * 文件名称: jagonzn_mqtt.c
 * 所属层级: L1 平台协议与安全核心层
 * 实现概述:
 *   实现 MQTT 3.1.1 协议的轻量、零堆分配、有界安全编码器与帧定界器。
 *   核心设计特点:
 *   1. 顺序写入 + 末尾前移封帧(writer + finish): 先将可变报头与载荷连续写入
 *      buffer[0..size-1]，封帧时再计算 1..4 字节 Remaining Length 并一次性
 *      memmove 腾出固定报头空间，避免二次编码或额外临时缓冲；
 *   2. 严格输入白名单: project/device 仅允许受限字符集且首字符必须为字母或数字，
 *      防止 MQTT topic 注入('+'/'#'/'/'/控制字符)；token 强制 64 位小写十六进制；
 *   3. DUP 重发不变量: PUBLISH 报头固定为 0x32(QoS 1, RETAIN=0, DUP=0) 或
 *      0x3A(DUP=1)，重发仅置位 DUP 标志，业务载荷/ID 完全不变；
 *   4. 规范定界校验: tl_mqtt_frame 拒绝 MQTT 保留类型(0/15)、拒绝非最短变长编码
 *      (如 0x80 0x00)并在乘法累加前做容量边界防溢出检查。
 * ============================================================================
 */
#include "jagonzn_mqtt.h"
#include <stdio.h>
#include <string.h>
#include "jagonzn_format.h"

/*
 * 内部 MQTT 报文顺序写入器结构体:
 *   - data     : 目标输出缓冲区首地址。
 *   - capacity : 缓冲区总字节数。
 *   - size     : 当前已写入可变报头 + 载荷的字节数。
 *   - failed   : 粘性溢出标志(一旦某次写入越界即置 1，后续写入静默忽略并在 finish 报错)。
 */
typedef struct {
    unsigned char *data;
    size_t capacity;
    size_t size;
    int failed;
} writer;

/*
 * 静态辅助函数: bounded_length
 * 功能: 在最多扫描 maximum + 1 字节的边界内计算 C 字符串长度，避免对未终结输入越界读取。
 * 返回值: 若在 [0, maximum] 内遇到 '\0' 返回实际长度；若 text 为 NULL 或超长返回 maximum + 1。
 */
static size_t bounded_length(const char *text, size_t maximum)
{
    size_t length;
    if (text == NULL) return maximum + 1;
    for (length = 0; length <= maximum; ++length)
        if (text[length] == '\0') return length;
    return maximum + 1;
}

/*
 * 静态辅助函数: valid_key
 * 功能: 校验 projectKey / deviceKey 标识合法性，防止 topic 注入或通配符污染。
 * 规则: 长度 1..64；首字符必须为 [A-Za-z0-9]，后续字符允许 [A-Za-z0-9_-]。
 * 返回值: 1 合法；0 非法。
 */
static int valid_key(const char *key)
{
    size_t i, length = bounded_length(key, 64);
    if (length == 0 || length > 64) return 0;
    for (i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)key[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9')) continue;
        if (i > 0 && (c == '_' || c == '-')) continue;
        return 0;
    }
    return 1;
}

/*
 * 静态辅助函数: valid_id
 * 功能: 校验规范 36 字符小写连字符 UUIDv7(版本号 '7'，变体位 '8'/'9'/'a'/'b')。
 * 返回值: 1 合法；0 非法。
 */
static int valid_id(const char *id)
{
    size_t i;
    if (bounded_length(id, 36) != 36 || id[14] != '7' ||
        !(id[19] == '8' || id[19] == '9' || id[19] == 'a' || id[19] == 'b'))
        return 0;
    for (i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (id[i] != '-') return 0;
        } else if (!((id[i] >= '0' && id[i] <= '9') ||
                     (id[i] >= 'a' && id[i] <= 'f'))) return 0;
    }
    return 1;
}

/*
 * 功能说明:
 *   严格校验 ISO-8601 UTC 秒级时间戳("YYYY-MM-DDTHH:MM:SSZ")的语法及公历日期合法性。
 * 返回值:
 *   1 合法(年份 >= 1970，含公历闰年 2 月 29 日检查)；0 非法。
 */
int tl_mqtt_valid_utc(const char *text)
{
    unsigned i, year, month, day, hour, minute, second, maximum;
    static const unsigned char days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    /* 长度严格 20 字节且分隔符位置固定 */
    if (bounded_length(text, 20) != 20 || text[4] != '-' || text[7] != '-' ||
        text[10] != 'T' || text[13] != ':' || text[16] != ':' || text[19] != 'Z')
        return 0;
    for (i = 0; i < 19; ++i) {
        if (i == 4 || i == 7 || i == 10 || i == 13 || i == 16) continue;
        if (text[i] < '0' || text[i] > '9') return 0;
    }
    year = (text[0]-'0')*1000+(text[1]-'0')*100+(text[2]-'0')*10+text[3]-'0';
    month = (text[5]-'0')*10+text[6]-'0';
    day = (text[8]-'0')*10+text[9]-'0';
    hour = (text[11]-'0')*10+text[12]-'0';
    minute = (text[14]-'0')*10+text[15]-'0';
    second = (text[17]-'0')*10+text[18]-'0';
    if (year < 1970 || month < 1 || month > 12 || hour > 23 || minute > 59 || second > 59)
        return 0;
    /* 按格里高利历闰年规则核验当月最大天数 */
    maximum = days[month-1];
    if (month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ++maximum;
    return day >= 1 && day <= maximum;
}

/* 静态辅助函数: 向写入器追加定长字节块；剩余空间不足时置 failed 粘性标志 */
static void bytes(writer *w, const void *data, size_t length)
{
    if (w->failed || length > w->capacity - w->size) { w->failed = 1; return; }
    memcpy(w->data + w->size, data, length);
    w->size += length;
}

/* 静态辅助函数: 按 MQTT 大端序写入 16 位无符号整数(用于长度前缀和 Packet ID) */
static void number(writer *w, uint16_t value)
{
    unsigned char data[2] = {(unsigned char)(value >> 8), (unsigned char)value};
    bytes(w, data, 2);
}

/* 静态辅助函数: 写入 MQTT UTF-8 长度前缀字符串(2 字节大端长度 + 字节内容) */
static void string(writer *w, const char *value)
{
    size_t length = strlen(value);
    number(w, (uint16_t)length);
    bytes(w, value, length);
}

/*
 * 静态辅助函数: finish
 * 功能: 计算 MQTT 变长 Remaining Length(1..4 字节)，将已写入的正文后移，
 *       并在开头填回 1 字节固定报头 header 与变长长度字段完成整帧封包。
 * 返回值: >0 整帧总字节数；-1 曾发生缓冲溢出、长度超 268435455 或总容量不足。
 */
static int finish(writer *w, unsigned char header)
{
    unsigned char encoded[4];
    size_t remaining, count = 0, value;
    if (w->failed) return -1;
    remaining = value = w->size;
    /* 按 MQTT 3.1.1 规范每字节编码 7 位，最高位 0x80 作为后续延续标志 */
    do {
        encoded[count] = (unsigned char)(value % 128);
        value /= 128;
        if (value) encoded[count] |= 0x80;
        ++count;
    } while (value && count < sizeof(encoded));
    if (value || remaining + count + 1 > w->capacity) return -1;
    /* 原地后移载荷，写入固定报头字节与剩余长度字段 */
    memmove(w->data + count + 1, w->data, remaining);
    w->data[0] = header;
    memcpy(w->data + 1, encoded, count);
    return (int)(remaining + count + 1);
}

/*
 * 功能说明:
 *   编码 MQTT 3.1.1 CONNECT 建连报文。
 *   可变报头 protocol 固定为:
 *     - 协议名 "MQTT"(长度 4), 协议级别 4 (MQTT 3.1.1)
 *     - 连接标志 0xC2 (UserName=1, Password=1, WillRetain=0, WillQoS=0, WillFlag=0, CleanSession=1)
 *     - 保活周期 KeepAlive = 30 秒 (0x00, 0x1E)
 * 返回值:
 *   >0 报文总长度；-1 参数或凭据校验失败或容量不足。
 */
int tl_mqtt_connect(unsigned char *buffer, size_t capacity, const char *project,
                    const char *device, const char *client_id, const char *token)
{
    writer w = {buffer, capacity, 0, 0};
    char username[130];
    static const unsigned char protocol[] = {0,4,'M','Q','T','T',4,0xC2,0,30};
    size_t length, i;
    if (buffer == NULL || !valid_key(project) || !valid_key(device)) return -1;
    length = bounded_length(client_id, 64);
    if (length == 0 || length > 64 || bounded_length(token, 64) != 64) return -1;
    /* 当前平台生成 64 位小写十六进制设备密钥；不接受截断、大写或隐式缩短。 */
    for (i = 0; i < 64; ++i)
        if (!((token[i] >= '0' && token[i] <= '9') ||
              (token[i] >= 'a' && token[i] <= 'f'))) return -1;
    /* client_id 仅允许可见非空白 ASCII 字符 (0x21..0x7E) */
    for (i = 0; i < length; ++i)
        if ((unsigned char)client_id[i] < 0x21 || (unsigned char)client_id[i] > 0x7E)
            return -1;
    snprintf(username, sizeof(username), "%s/%s", project, device);
    bytes(&w, protocol, sizeof(protocol));
    string(&w, client_id);
    string(&w, username);
    string(&w, token);
    /* 0x10 = MQTT CONNECT 固定报头 */
    return finish(&w, 0x10);
}

/*
 * 功能说明:
 *   编码 MQTT 3.1.1 SUBSCRIBE 报文，以 QoS 1 订阅设备全部下行主题 "tc/v1/<project>/<device>/down/#"。
 * 返回值:
 *   >0 报文总长度；-1 参数非法(含 packet_id==0)或容量不足。
 */
int tl_mqtt_subscribe(unsigned char *buffer, size_t capacity, const char *project,
                      const char *device, uint16_t packet_id)
{
    writer w = {buffer, capacity, 0, 0};
    char topic[147];
    unsigned char qos = 1;
    if (buffer == NULL || packet_id == 0 || !valid_key(project) || !valid_key(device))
        return -1;
    snprintf(topic, sizeof(topic), "tc/v1/%s/%s/down/#", project, device);
    number(&w, packet_id);
    string(&w, topic);
    bytes(&w, &qos, 1);
    /* 0x82 = MQTT SUBSCRIBE 固定报头(规范强制低 4 位为 0010) */
    return finish(&w, 0x82);
}

/*
 * 功能说明:
 *   不携带 modelVersion 的在线属性上报兼容包装，转发给 tl_mqtt_online_version(..., NULL, ...)。
 */
int tl_mqtt_online(unsigned char *buffer, size_t capacity, const char *project,
                   const char *device, const char *message_id, const char *utc,
                   uint16_t packet_id, int duplicate)
{ return tl_mqtt_online_version(buffer,capacity,project,device,message_id,utc,NULL,packet_id,duplicate); }

/*
 * 功能说明:
 *   严格校验三段式语义版本号 "MAJOR.MINOR.PATCH" (每段 0..65535，无前导零、无尾随字符)。
 * 返回值:
 *   1 合法；0 非法。
 */
int tl_mqtt_model_version_valid(const char *v)
{
    unsigned i=0,part;
    if (!v) return 0;
    for (part=0;part<3;++part) {
        unsigned start=i;
        uint32_t value=0;
        while (v[i]>='0' && v[i]<='9') {
            /* 最多 5 位十进制数字(上限 65535)，提前拦截防整数溢出 */
            if (i-start == 5) return 0;
            value=value*10+(unsigned)(v[i]-'0'); ++i;
        }
        /* 拒绝空段、超 65535 及多位数前导零(如 "01") */
        if (start==i || value>65535u || (i-start>1 && v[start]=='0')) return 0;
        if (part<2 && v[i++]!='.') return 0;
    }
    return !v[i];
}

/*
 * 功能说明:
 *   编码包含 {"online":true} 及可选 modelVersion 的属性上报 PUBLISH 报文(QoS 1, 非 retained)。
 * 安全不变量:
 *   重发时仅通过 duplicate 将报头由 0x32 切换为 0x3A(置位 DUP bit3)，绝不修改
 *   messageId、occurredAt 或 payload 内容。
 */
int tl_mqtt_online_version(unsigned char *buffer, size_t capacity, const char *project,
                   const char *device, const char *message_id, const char *utc,
                   const char *version,uint16_t packet_id,int duplicate)
{
    writer w = {buffer, capacity, 0, 0};
    char topic[161], payload[184];
    int length;
    if (buffer == NULL || packet_id == 0 || !valid_key(project) || !valid_key(device) ||
        !valid_id(message_id) || !tl_mqtt_valid_utc(utc) || (version && !tl_mqtt_model_version_valid(version))) return -1;
    snprintf(topic, sizeof(topic), "tc/v1/%s/%s/up/property/report", project, device);
    if (version) length = snprintf(payload,sizeof(payload),
        "{\"messageId\":\"%s\",\"modelVersion\":\"%s\",\"occurredAt\":\"%s\",\"payload\":{\"online\":true}}",message_id,version,utc);
    else length = snprintf(payload, sizeof(payload),
                      "{\"messageId\":\"%s\",\"occurredAt\":\"%s\",\"payload\":{\"online\":true}}",
                      message_id, utc);
    if (length < 0 || (size_t)length >= sizeof(payload)) return -1;
    string(&w, topic);
    number(&w, packet_id);
    bytes(&w, payload, (size_t)length);
    /* QoS1 且不 retained；重发只改变 DUP 位(0x32 -> 0x3A)，业务 ID 和负载由调用者保留。 */
    return finish(&w, duplicate ? 0x3A : 0x32);
}

/*
 * 功能说明:
 *   组装周期状态快照属性上报 JSON，并通过 tl_mqtt_publish(..., TL_MQTT_PROPERTY, ...)
 *   打包为 QoS 1 非 retained PUBLISH 报文。
 *   仅在 door_known==1 时追加 doorOpen，仅在 heartbeat_known==1 时追加
 *   unlockCount 和 bleConnected，避免在门磁未消抖或锁控心跳失效时向云端发送虚假状态。
 */
int tl_mqtt_status_version(unsigned char *buffer, size_t capacity, const char *project,
                           const char *device, const char *message_id, const char *utc,
                           const char *version, unsigned door_known, unsigned door_open,
                           uint32_t unlock_count, unsigned ble_connected, unsigned heartbeat_known,
                           uint16_t packet_id, int duplicate)
{
    char payload[256];
    int length;
    /* 核验布尔参数严格取 0/1，且门状态未知时 door_open 必须为 0 */
    if ((door_known | door_open | ble_connected | heartbeat_known) > 1 ||
        (!door_known && door_open) ||
        !valid_id(message_id) || !tl_mqtt_valid_utc(utc) ||
        (version && !tl_mqtt_model_version_valid(version))) return -1;
    length = snprintf(payload, sizeof(payload),
        "{\"messageId\":\"%s\",%s%s%s\"occurredAt\":\"%s\",\"payload\":{\"online\":true",
        message_id, version ? "\"modelVersion\":\"" : "", version ? version : "",
        version ? "\"," : "", utc);
    /* 已校验输入的固定上限保证中间片段小于缓冲区；最终长度统一核验。 */
    if (door_known)
        length += snprintf(payload + length, sizeof(payload) - (size_t)length,
                           ",\"doorOpen\":%s", door_open ? "true" : "false");
    if (heartbeat_known)
        length += snprintf(payload + length, sizeof(payload) - (size_t)length,
                           ",\"unlockCount\":%lu,\"bleConnected\":%s",
                           (unsigned long)unlock_count, ble_connected ? "true" : "false");
    if (length < 0 || (size_t)length + 3 > sizeof(payload)) return -1;
    payload[length++] = '}'; payload[length++] = '}';
    return tl_mqtt_publish(buffer, capacity, project, device, 0, payload,
                           (size_t)length, packet_id, duplicate);
}

/*
 * 功能说明:
 *   将上层业务 JSON 打包到白名单上行路由 "tc/v1/<project>/<device>/up/<suffix>" 的
 *   MQTT 3.1.1 QoS 1 非 retained PUBLISH 报文。
 * 约束检查:
 *   - kind 必须命中 suffixes[] 白名单(0..9)；
 *   - json 长度必须在 [2, 511]，首尾字符为 '{' / '}' 且中间不含 NUL 字节。
 */
int tl_mqtt_publish(unsigned char *buffer, size_t capacity, const char *project,
                     const char *device, unsigned kind, const char *json,
                     size_t length, uint16_t packet_id, int duplicate)
{
    /* 与 jagonzn_mqtt.h 中路由枚举值 0..9 一一对应的白名单主题后缀表 */
    static const char *const suffixes[] = {
        "property/report", "event/doorChanged", "event/unlockRecord",
        "event/abnormalOpen", "event/passwordTrialLimit", "event/tamperNotice", "uplink/receipt/query",
        "quarantine/report","quarantine/receipt/query","log"
    };
    writer w = {buffer, capacity, 0, 0};
    char topic[176];
    int size;
    if (!buffer || !json || !packet_id || kind >= sizeof(suffixes)/sizeof(suffixes[0]) ||
        length < 2 || length >= 512 || json[0] != '{' || json[length-1] != '}' ||
        memchr(json, 0, length) || !valid_key(project) || !valid_key(device)) return -1;
    size = snprintf(topic, sizeof(topic), "tc/v1/%s/%s/up/%s", project, device, suffixes[kind]);
    if (size < 0 || (size_t)size >= sizeof(topic)) return -1;
    string(&w, topic); number(&w, packet_id); bytes(&w, json, length);
    /* QoS 1, RETAIN=0；duplicate 非 0 仅置位 DUP(bit3) */
    return finish(&w, duplicate ? 0x3A : 0x32);
}

/*
 * 功能说明:
 *   编码下行命令回复 PUBLISH 报文，主题固定为 "tc/v1/<project>/<device>/up/command/<command_id>/reply"。
 *   command_id 须为合法小写 UUIDv7，JSON 载荷须闭合且无内嵌 NUL，QoS 1 非 retained。
 */
int tl_mqtt_command_reply(unsigned char *buffer, size_t capacity, const char *project,
                          const char *device, const char *command_id, const char *json,
                          size_t length, uint16_t packet_id, int duplicate)
{
    writer w = {buffer, capacity, 0, 0};
    char topic[200];
    int result;
    if (!buffer || !json || !packet_id || !valid_key(project) || !valid_key(device) ||
        !valid_id(command_id) || length < 2 || length >= 512 || json[0] != '{' ||
        json[length-1] != '}' || memchr(json, 0, length)) return -1;
    result = snprintf(topic, sizeof(topic), "tc/v1/%s/%s/up/command/%s/reply", project, device, command_id);
    if (result <= 0 || (size_t)result >= sizeof(topic)) return -1;
    string(&w, topic); number(&w, packet_id); bytes(&w, json, length);
    return finish(&w, duplicate ? 0x3A : 0x32);
}

/*
 * 功能说明:
 *   从解密后的字节流头部解析单个 MQTT 3.1.1 报文边界。
 * 关键安全检查:
 *   - 拒绝 MQTT 保留控制包类型 0 和 15；
 *   - 逐字节解码 1..4 字节 Remaining Length，每步检查 remaining 与总帧长不超过 limit；
 *   - 拒绝多字节变长编码末字节为 0 的非最短编码(overlong encoding)，防止解析歧义；
 *   - 若第 4 个长度字节仍置位延续位 0x80，按协议违规返回 -1。
 * 返回值:
 *   1 已收齐完整帧(*total 有效)；0 数据尚不完整需继续接收；-1 报文非法或超 limit。
 */
int tl_mqtt_frame(const unsigned char *data, size_t length, size_t limit, size_t *total)
{
    size_t position, remaining = 0, multiplier = 1;
    unsigned char digit;
    if (data == NULL || total == NULL || limit < 2) return -1;
    if (length < 2) return 0;
    /* 控制包类型位于首字节高 4 位，MQTT 3.1.1 规定 0 与 15 为保留非法值 */
    if ((data[0] >> 4) == 0 || (data[0] >> 4) == 15) return -1;
    for (position = 1; position <= 4; ++position) {
        if (position >= length) return 0;
        digit = data[position];
        remaining += (digit & 0x7F) * multiplier;
        /* 使用减法比较防止 position + 1 + remaining 溢出 */
        if (remaining > limit || position + 1 > limit - remaining) return -1;
        if (!(digit & 0x80)) {
            /* 拒绝非最短长度编码(多字节且末字节为 0)，避免同一帧有多种边界解释。 */
            if (position > 1 && digit == 0) return -1;
            *total = remaining + position + 1;
            return length >= *total ? 1 : 0;
        }
        /* MQTT Remaining Length 最多 4 字节，第 4 字节不允许再置位延续标志 */
        if (position == 4) return -1;
        multiplier *= 128;
    }
    return -1;
}
