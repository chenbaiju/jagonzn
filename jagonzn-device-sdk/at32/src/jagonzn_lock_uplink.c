/*
 * 实现概述：锁具上行业务编码器，负责将已消抖门磁状态或 16 字节原始锁控记录确定性转换为
 *           Jagonzn 平台 MQTT 属性（payload）与事件（params）JSON 批次，并提供 MQTT 发布封装。
 * 16 字节原始锁控记录二进制布局（raw[0..15]）：
 *   0..3   : 小端 uint32 发生时间 UTC 秒
 *   4..7   : 小端 uint32 累计开锁计数 unlockCount
 *   8..9   : 小端 uint16 状态位字：bit 0 = doorOpen，bit 1..4 = rawRecordType(0/10..15)，bit 9 = bleConnected
 *   10     : 密码用户序号 passwordIndex（仅 type=10/14 且 valid & TL_LOCK_PASSWORD_VALID 时输出）
 *   11..14 : 小端 uint32 卡片 UID（仅 type=12 且 valid & TL_LOCK_CARD_VALID 时格式化为 8 位大写十六进制）
 *   15     : 前 15 字节的 Dallas/Maxim CRC-8（反转多项式 0x8C，初值 0x00）
 * 合成防拆记录（valid == TL_LOCK_TAMPER_NOTICE = 4）：
 *   raw[0..3]=UTC（须在 2024～2099），raw[4..7]=unlockCount，raw[8..14] 须全 0，raw[15]=CRC8；
 *   属性仅报 tamperNotice=1（不报 doorOpen），事件报 TL_MQTT_TAMPER_NOTICE，且不更新门态基线。
 */
#include "jagonzn_lock_uplink.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "jagonzn_format.h"

/* 有界 JSON 拼接写入器：一旦发生截断或格式化错误，将 failed 置 1 并忽略后续追加。 */
typedef struct { char *data; size_t size; int failed; } json_writer;

/* 向 JSON 缓冲安全追加格式化片段；剩余空间不足（含 '\0'）时置 failed 标志防止半截 JSON 发出。 */
static void append(json_writer *w, const char *format, ...)
{
    va_list args;
    int length;
    if (w->failed) return;
    va_start(args, format);
    length = vsnprintf(w->data + w->size, TL_LOCK_JSON_LIMIT - w->size, format, args);
    va_end(args);
    if (length < 0 || (size_t)length >= TL_LOCK_JSON_LIMIT - w->size) w->failed = 1;
    else w->size += (size_t)length;
}

/* 按小端字节序解析 4 字节无符号整数。 */
static uint32_t little32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* 计算 16 字节锁控记录前 15 字节的 Dallas/Maxim CRC-8（LSB 优先，多项式 0x8C，初值 0x00）。 */
static unsigned char crc8(const unsigned char *p)
{
    unsigned i, bit;
    unsigned char crc = 0;
    for (i = 0; i < 15; ++i) {
        crc ^= p[i];
        for (bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0x8C : 0);
    }
    return crc;
}

/* 将 32 位 UTC 秒分解为公历 [年-1970, 月, 日, 时, 分, 秒]，供 ISO-8601 上行时间与锁控授时复用。 */
void tl_lock_calendar(uint32_t utc,unsigned char values[6])
{
    unsigned year = 1970, month = 1, days = utc / 86400, leap, n;
    static const unsigned char lengths[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    for (;;) {
        /* uint32 秒范围为 1970～2106，此区间唯一非闰的整百年为 2100。 */
        leap = year % 4 == 0 && year != 2100;
        n = 365 + leap;
        if (days < n) break;
        days -= n; ++year;
    }
    for (;;) {
        n = lengths[month-1] + (month == 2 && leap);
        if (days < n) break;
        days -= n; ++month;
    }
    values[0]=(unsigned char)(year-1970); values[1]=(unsigned char)month; values[2]=(unsigned char)(days+1);
    values[3]=(unsigned char)(utc/3600%24); values[4]=(unsigned char)(utc/60%60); values[5]=(unsigned char)(utc%60);
}

/* 将 UTC 秒格式化为定长 20 字符 ISO-8601 字符串 "YYYY-MM-DDTHH:MM:SSZ"（含结尾 '\0' 共 21 字节）。 */
static void format_time(uint32_t utc, char out[21])
{
    unsigned i,year;
    unsigned char values[6];
    static const unsigned char positions[] = {0,5,8,11,14,17};
    tl_lock_calendar(utc,values); year=1970u+values[0];
    memcpy(out, "0000-00-00T00:00:00Z", 21);
    for (i = 0; i < 6; ++i) {
        unsigned value=i ? values[i] : year;
        out[positions[i]+(i ? 0 : 2)] = (char)('0'+value/10%10);
        out[positions[i]+(i ? 1 : 3)] = (char)('0'+value%10);
    }
    out[0] = (char)('0'+year/1000%10); out[1] = (char)('0'+year/100%10);
}

/* 初始化上行转换器，校验物模型版本合法性并清空来源去重表与门态基线。 */
int tl_lock_uplink_init(tl_lock_uplink *ctx, const char *version,
                         tl_lock_id_provider next, void *id_context)
{
    if (!ctx || !next || !tl_mqtt_model_version_valid(version)) return TL_LOCK_INVALID;
    memset(ctx, 0, sizeof(*ctx)); strcpy(ctx->model_version, version);
    ctx->next_id = next; ctx->id_context = id_context; return 0;
}

/*
 * 在近期来源表中查找已有 source_id 的槽位或首个空闲槽位。
 * 缓存满时明确返回 TL_LOCK_FULL 背压；来源的结束/持久保存不能靠自动淘汰猜测。
 */
static int source_slot(tl_lock_uplink *ctx, const unsigned char id[16])
{
    unsigned i;
    int empty = TL_LOCK_FULL;
    for (i = 0; i < TL_LOCK_SOURCE_LIMIT; ++i) {
        if (ctx->sources[i].used && !memcmp(ctx->sources[i].source_id,id,16)) return (int)i;
        if (!ctx->sources[i].used && empty == TL_LOCK_FULL) empty = (int)i;
    }
    return empty;
}

/*
 * 在批次中开启一条新消息并写入公共 JSON 信封头：
 *   1) 调用 next_id 获取规范 UUIDv7，并对全局已占槽位与当前临时 source 执行防碰撞校验；
 *   2) 写入 messageId、modelVersion、occurredAt 及主体键（属性为 payload，事件为 params）；
 *   3) 事件消息自动附带 sourceRecordId 追溯原始来源；非防拆消息预先写入 doorOpen 字段。
 */
static int new_message(tl_lock_uplink *ctx, tl_lock_source *source,
                       tl_lock_batch *batch, unsigned kind, json_writer *w)
{
#if TL_LOCK_SOURCE_LIMIT > 1
    unsigned i;
#endif
    char id[37] = {0}, utc[21], source_id[37];
    unsigned char raw_id[16];
    tl_lock_message *message;
    if (batch->count >= TL_LOCK_BATCH_LIMIT || source->id_count >= 4 ||
        ctx->next_id(ctx->id_context, id) || tl_uuid7_parse(id,raw_id,NULL))
        return TL_LOCK_INVALID;
#if TL_LOCK_SOURCE_LIMIT > 1
    for (i = 0; i < TL_LOCK_SOURCE_LIMIT; ++i) {
        if (!ctx->sources[i].used) continue;
        if(tl_uuid_in(raw_id,&ctx->sources[i],ctx->sources[i].id_count+1)) return TL_LOCK_CONFLICT;
    }
#endif
    /* 单来源临时转换时（TL_LOCK_SOURCE_LIMIT==1），全局缓存是下方 source 的子集；不能省略本地冲突检查。 */
    if(tl_uuid_in(raw_id,source,source->id_count+1)) return TL_LOCK_CONFLICT;
    memcpy(source->message_ids[source->id_count++],raw_id,16);
    message = &batch->messages[batch->count++]; message->kind = kind;
    w->data = message->json; w->size = 0; w->failed = 0;
    format_time(source->utc, utc);
    append(w, "{\"messageId\":\"%s\",", id);
    append(w, "\"modelVersion\":\"%s\",", ctx->model_version);
    append(w, "\"occurredAt\":\"%s\",\"%s\":{", utc, kind == TL_MQTT_PROPERTY ? "payload" : "params");
    if (kind != TL_MQTT_PROPERTY) {
        tl_uuid_format(source->source_id,source_id);
        append(w,"\"sourceRecordId\":\"%s\",",source_id);
    }
    if (!(source->valid_fields&4)) append(w, "\"doorOpen\":%s", source->door ? "true" : "false");
    return 0;
}

/* 闭合 JSON 对象的双层大括号并回填消息长度；若拼接期间发生溢出则返回 TL_LOCK_INVALID。 */
static int finish_message(tl_lock_batch *batch, json_writer *w)
{
    append(w, "}}");
    if (w->failed) return TL_LOCK_INVALID;
    batch->messages[batch->count-1].size = w->size; return 0;
}

/* 追加锁控记录公共字段（unlockCount、bleConnected）；事件消息额外追加 rawRecordType。 */
static void record_params(json_writer *w, unsigned type, uint32_t count, unsigned ble, int event)
{
    append(w, ",\"unlockCount\":%lu,\"bleConnected\":%s", (unsigned long)count, ble ? "true" : "false");
    if (event) append(w, ",\"rawRecordType\":%u", type);
}

/*
 * 转换前置准备（写时复制临时 source 副本，待整批成功后再由 commit 原子提交到上下文）：
 *   - 校验 batch/ctx/UUIDv7/door 及非零 UTC；
 *   - 定位已有或空槽位；若同 source_id 已存在但时间戳或门态不一致，返回 TL_LOCK_CONFLICT。
 */
static int prepare(tl_lock_uplink *ctx, const char *id, uint32_t utc, unsigned door,
                     tl_lock_batch *batch, tl_lock_source *source)
{
    int slot;
    unsigned char raw_id[16];
    if (!batch) return TL_LOCK_INVALID;
    memset(batch, 0, sizeof(*batch));
    if (!ctx || !ctx->next_id || tl_uuid7_parse(id,raw_id,NULL) || door > 1) return TL_LOCK_INVALID;
    if (!utc) return TL_LOCK_TIME_UNKNOWN;
    slot = source_slot(ctx, raw_id);
    if (slot < 0) return slot;
    *source = ctx->sources[slot];
    if (source->used && (source->utc != utc || source->door != door)) return TL_LOCK_CONFLICT;
    if (!source->used) {
        memset(source, 0, sizeof(*source)); source->used = 1;
        memcpy(source->source_id,raw_id,16); source->utc = utc; source->door = door;
    }
    return slot;
}

/* 判断当前来源是否构成有效的门态跃迁：须已有前序门态基线、时间戳不回退且门态反转。 */
static int changed(const tl_lock_uplink *ctx, const tl_lock_source *source)
{
    return ctx->door_known && source->utc >= ctx->door_utc && ctx->door != source->door;
}

/* 将已成功构建批次的临时来源槽写回上下文，并在时间不回退时推进门态基线。 */
static void commit(tl_lock_uplink *ctx, const tl_lock_source *source, int slot)
{
    ctx->sources[slot] = *source;
    if (!ctx->door_known || source->utc >= ctx->door_utc) {
        ctx->door_known = 1; ctx->door = source->door; ctx->door_utc = source->utc;
    }
}

/*
 * 纯门磁传感器来源编码：
 *   - 同源已被 sensor 或 record 处理过时幂等返回 0；
 *   - 首次得知门态（!door_known）只生成 1 条属性消息；门态跃迁时生成属性 + TL_MQTT_DOOR_CHANGED 2 条消息；
 *   - 门态未变时返回 0，仍标记 sensor_seen 并刷新基线。
 */
int tl_lock_uplink_sensor(tl_lock_uplink *ctx, const char *id, uint32_t utc,
                           unsigned door, tl_lock_batch *batch)
{
    tl_lock_source source;
    json_writer w;
    int result = prepare(ctx, id, utc, door, batch, &source);
    int slot = result;
    if (result < 0) return result;
    if (source.sensor_seen || source.record_seen) return 0;
    if (!ctx->door_known || changed(ctx, &source)) {
        result = new_message(ctx, &source, batch, TL_MQTT_PROPERTY, &w);
        if (!result) result = finish_message(batch, &w);
        if (!result && changed(ctx, &source)) {
            result = new_message(ctx, &source, batch, TL_MQTT_DOOR_CHANGED, &w);
            if (!result) result = finish_message(batch, &w);
        }
    }
    if (result < 0) { batch->count = 0; return result; }
    source.sensor_seen = 1; commit(ctx, &source, slot); return (int)batch->count;
}

/*
 * 16 字节锁控记录（或合成防拆通知）上行编码主流程：
 *   1) 校验长度=16、valid<=4 与尾部 CRC8；防拆（valid==4）额外校验 raw[8..14]==0 及 UTC 属于 2024～2099；
 *   2) 提取 utc/unlockCount/type/door/ble，经 prepare 执行同源幂等与冲突判定；
 *   3) 必选第 1 条：TL_MQTT_PROPERTY 属性上报（防拆仅写 tamperNotice=1；普通记录附 unlockCount/ble 及可选告警位）；
 *   4) 可选第 2 条：非防拆且未由传感器先报告过、且门态跃迁时，生成 TL_MQTT_DOOR_CHANGED 事件；
 *   5) 可选第 3 条：按 valid/type 映射专项事件：
 *        - valid==4                -> TL_MQTT_TAMPER_NOTICE（rawPath=8, rawState=1, unlockCount）
 *        - type in {10,11,12,14}   -> TL_MQTT_UNLOCK_RECORD（附 method 及经 valid 核验的 passwordIndex/cardUid）
 *        - type==15 && door==1     -> TL_MQTT_ABNORMAL_OPEN
 *        - type==13                -> TL_MQTT_PASSWORD_TRIAL
 *   6) 防拆来源提交时不更新门态基线（因其不含门磁信息）；普通记录通过 commit 同步更新门态基线。
 */
int tl_lock_uplink_record(tl_lock_uplink *ctx, const char *id, const unsigned char *raw,
                           size_t size, unsigned valid, tl_lock_batch *batch)
{
    /* 原始记录类型 10..14 到平台开锁方式枚举的映射表（下标 3 即 type=13 属于密码试错告警，非开锁）。 */
    static const char *const methods[] = {"DYNAMIC_PASSWORD", "REMOTE", "MF_CARD", NULL, "LOCAL_PASSWORD"};
    tl_lock_source source;
    json_writer w;
    uint32_t utc, count;
    unsigned status, type, door, ble, kind = 0;
    int result, slot;
    if (batch) memset(batch, 0, sizeof(*batch));
    if (!raw || size != 16 || valid > 4 || crc8(raw) != raw[15])
        return TL_LOCK_INVALID;
    if (valid==4) {
        unsigned i;
        for(i=8;i<15;++i) if(raw[i]) return TL_LOCK_INVALID;
        if((uint32_t)(little32(raw)-1704067200u)>2398377599u) return TL_LOCK_TIME_UNKNOWN;
    }
    utc = little32(raw); count = little32(raw+4);
    status = (unsigned)raw[8] | (unsigned)raw[9] << 8;
    type = status >> 1 & 15; door = status & 1; ble = status >> 9 & 1;
    result = prepare(ctx, id, utc, door, batch, &source); slot = result;
    if (result < 0) return result;
    if (source.record_seen) {
        return !memcmp(source.raw, raw, 16) && source.valid_fields == valid ? 0 : TL_LOCK_CONFLICT;
    }
    memcpy(source.raw, raw, 16); source.record_seen = 1; source.valid_fields = valid;
    /* 消息 1：构造属性上报报文。 */
    result = new_message(ctx, &source, batch, TL_MQTT_PROPERTY, &w);
    if (!result) {
        if(valid==4) append(&w,"\"tamperNotice\":1");
        else record_params(&w, type, count, ble, 0);
        if (type == 15 && door) append(&w, ",\"abnormalOpenNotice\":1");
        if (type == 13) append(&w, ",\"passwordTrialNotice\":1");
        result = finish_message(batch, &w);
    }
    /* 消息 2（可选）：非防拆且本源未由纯门磁上报过、发生门态跃迁时补发 doorChanged 事件。 */
    if (!result && valid!=4 && !source.sensor_seen && changed(ctx, &source)) {
        result = new_message(ctx, &source, batch, TL_MQTT_DOOR_CHANGED, &w);
        if (!result) { record_params(&w, type, count, ble, 1); result = finish_message(batch, &w); }
    }
    /* 判定是否需要生成第 3 条专项业务事件。 */
    if (valid==4) kind=TL_MQTT_TAMPER_NOTICE;
    else if (type == 10 || type == 11 || type == 12 || type == 14) kind = TL_MQTT_UNLOCK_RECORD;
    else if (type == 15 && door) kind = TL_MQTT_ABNORMAL_OPEN;
    else if (type == 13) kind = TL_MQTT_PASSWORD_TRIAL;
    /* 消息 3（可选）：构造专项业务事件报文。 */
    if (!result && kind) {
        result = new_message(ctx, &source, batch, kind, &w);
        if (!result) {
            if(valid==4) append(&w,"\"rawPath\":8,\"rawState\":1,\"unlockCount\":%lu",(unsigned long)count);
            else record_params(&w, type, count, ble, 1);
            if (kind == TL_MQTT_UNLOCK_RECORD) {
                append(&w, ",\"method\":\"%s\"", methods[type-10]);
                if ((type == 10 || type == 14) && (valid & TL_LOCK_PASSWORD_VALID))
                    append(&w, ",\"passwordIndex\":%u", (unsigned)raw[10]);
                if (type == 12 && (valid & TL_LOCK_CARD_VALID))
                    append(&w, ",\"cardUid\":\"%08lX\"", (unsigned long)little32(raw+11));
            }
            result = finish_message(batch, &w);
        }
    }
    if (result < 0) { batch->count = 0; return result; }
    if(valid==4) ctx->sources[slot]=source;
    else commit(ctx, &source, slot);
    return (int)batch->count;
}

/* 校检消息正文长度未越界后，委托 tl_mqtt_publish 封包为 QoS1 非 retained MQTT PUBLISH 报文。 */
int tl_lock_message_encode(const tl_lock_message *message, unsigned char *buffer,
                            size_t capacity, const char *project, const char *device,
                            uint16_t packet_id, int duplicate)
{
    if (!message || message->size >= sizeof(message->json)) return TL_LOCK_INVALID;
    return tl_mqtt_publish(buffer, capacity, project, device, message->kind,
                           message->json, message->size, packet_id, duplicate);
}
