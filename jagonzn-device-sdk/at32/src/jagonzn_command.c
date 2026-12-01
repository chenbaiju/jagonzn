/*
 * ============================================================================
 * 文件名称: jagonzn_command.c
 * 所属层级: L1 平台协议与安全核心层
 * 实现概述:
 *   实现面向受限 MCU 的封闭有界 JSON 递归下降解析器、下行命令幂等调度与
 *   缓存状态机，以及业务/隔离两类下行持久化回执的严格校验器。
 *
 *   关键设计与安全不变量:
 *   1. 封闭有界 JSON 解析(token[64] + 深度上限 8):
 *      - 零动态内存，所有节点按先序平铺到 nodes[64]，token.next 直接指向跳过
 *        该节点完整子树后的下一个节点下标，便于 O(N) 顺序遍历对象键值对；
 *      - 字符串严格限定为可见 ASCII (0x20..0x7E) 且禁用反斜杠转义，避免控制
 *        字符/Unicode 歧义及转义绕过；
 *      - 同一对象内强制检测重复键(same())；顶层解析后禁止任何尾随非空白字节。
 *   2. 命令去重与防重放:
 *      - 缓存命中同一 command_id 时，必须同时核验 command_key、input_empty 与
 *        32 字节 input_digest 一致才返回原回复槽位(幂等)；不一致返回 -1(冲突)；
 *      - 20 秒延迟回收(tl_command_collect)单调推进 rejected_through_ms，拒绝一切
 *        被回收时间点之前签发的 UUIDv7 旧命令重放。
 *   3. ACK 先落槽再执行:
 *      - 调用外部 handler(可能触发串口发锁指令)前，先构造 ACK 回复并写入缓存槽，
 *        确保无论执行器同步返回、异步挂起还是输出超长，缓存状态均保持一致安全。
 * ============================================================================
 */
#include "jagonzn_command.h"
#include <stdio.h>
#include <string.h>
#include "jagonzn_format.h"

/*
 * 封闭有界 JSON 子集语法树节点与解析器状态:
 *   字段名/身份均为未转义可见 ASCII；拒绝重复键、尾随字节及过深嵌套(>8)。
 * token 字段说明:
 *   - start, end : 该 JSON 值在源字节流中的起止偏移 [start, end)(字符串含双引号)。
 *   - next       : 跳过本节点整棵子树后的下一个节点下标(用于对象/数组兄弟节点跳转)。
 *   - children   : 直接子元素个数(对象为键值对数，数组为元素数)。
 *   - type       : 节点类型标记('"'/'{'/'['/'t'/'f'/'n'/'N')。
 * parser 字段说明:
 *   - data, size : 原始 JSON 字节流与总长度。
 *   - pos        : 当前扫描字节偏移。
 *   - count      : 已分配节点数(上限 64)。
 *   - nodes[64]  : 先序平铺的静态语法树节点池。
 */
typedef struct { size_t start, end; unsigned next, children; char type; } token;
typedef struct { const char *data; size_t size, pos; unsigned count; token nodes[64]; } parser;

/* 静态辅助函数: 跳过 JSON 规范允许的 4 种空白字符(空格/制表/回车/换行) */
static void space(parser *p)
{
    while (p->pos < p->size && (p->data[p->pos] == ' ' || p->data[p->pos] == '\t' ||
           p->data[p->pos] == '\r' || p->data[p->pos] == '\n')) ++p->pos;
}

/* 静态辅助函数: 比较两个节点在源串中的原始切片是否逐字节相等(用于对象键去重) */
static int same(parser *p, unsigned a, unsigned b)
{
    token *x = &p->nodes[a], *y = &p->nodes[b];
    return x->end-x->start == y->end-y->start &&
        !memcmp(p->data+x->start, p->data+y->start, x->end-x->start);
}

/*
 * 静态辅助函数: value
 * 功能: 递归下降解析单个 JSON 值，填充先序节点树并强制执行有界与安全约束。
 * 参数: p 解析器状态；depth 当前嵌套深度(最大允许 8)。
 * 返回值: >=0 本节点在 p->nodes[] 中的下标；-1 语法非法、超深、超 64 节点或键重复。
 */
static int value(parser *p, unsigned depth)
{
    unsigned n, child, k;
    char c, close;
    token *t;
    space(p);
    /* 硬性界限：防空输入、防栈深递归(>8)及防节点池耗尽(>=64) */
    if (p->pos == p->size || depth > 8 || p->count == 64) return -1;
    n = p->count++; t = &p->nodes[n]; memset(t, 0, sizeof(*t));
    t->start = p->pos; c = p->data[p->pos++]; t->type = c;
    if (c == '"') {
        /* 仅允许未转义可见 ASCII(0x20..0x7E)，拒绝控制字符、非 ASCII 与反斜杠转义 */
        while (p->pos < p->size && p->data[p->pos] != '"') {
            c = p->data[p->pos++];
            if ((unsigned char)c < 32 || (unsigned char)c > 126 || c == '\\') return -1;
        }
        if (p->pos == p->size) return -1;
        ++p->pos;
    } else if (c == '{' || c == '[') {
        close = c == '{' ? '}' : ']'; space(p);
        if (p->pos < p->size && p->data[p->pos] == close) ++p->pos;
        else for (;;) {
            child = p->count;
            if (value(p, depth+1) < 0) return -1;
            if (t->type == '{') {
                /* 对象键必须为字符串，且沿已有键值对链表扫描拒绝重复键 */
                if (p->nodes[child].type != '"') return -1;
                for (k = n+1; k < child; k = p->nodes[p->nodes[k].next].next)
                    if (same(p, k, child)) return -1;
                space(p);
                if (p->pos == p->size || p->data[p->pos++] != ':' || value(p, depth+1) < 0) return -1;
            }
            ++t->children; space(p);
            if (p->pos == p->size) return -1;
            c = p->data[p->pos++];
            if (c == close) break;
            if (c != ',') return -1;
        }
    } else if (c == 't' || c == 'f' || c == 'n') {
        /* 严格匹配 true / false / null 字面量 */
        const char *literal = c == 't' ? "true" : c == 'f' ? "false" : "null";
        size_t length = strlen(literal);
        if (length > p->size-t->start || memcmp(p->data+t->start, literal, length)) return -1;
        p->pos = t->start + length;
    } else {
        /* RFC 8259 数字语法校验：可选负号、禁止整数前导零、可选小数与科学计数法 */
        t->type = 'N'; p->pos = t->start;
        if (p->data[p->pos] == '-') ++p->pos;
        if (p->pos == p->size || p->data[p->pos] < '0' || p->data[p->pos] > '9') return -1;
        if (p->data[p->pos++] != '0')
            while (p->pos < p->size && p->data[p->pos] >= '0' && p->data[p->pos] <= '9') ++p->pos;
        if (p->pos < p->size && p->data[p->pos] == '.') {
            ++p->pos; k = (unsigned)p->pos;
            while (p->pos < p->size && p->data[p->pos] >= '0' && p->data[p->pos] <= '9') ++p->pos;
            if (p->pos == k) return -1;
        }
        if (p->pos < p->size && (p->data[p->pos] == 'e' || p->data[p->pos] == 'E')) {
            ++p->pos;
            if (p->pos < p->size && (p->data[p->pos] == '+' || p->data[p->pos] == '-')) ++p->pos;
            k = (unsigned)p->pos;
            while (p->pos < p->size && p->data[p->pos] >= '0' && p->data[p->pos] <= '9') ++p->pos;
            if (p->pos == k) return -1;
        }
    }
    /* 记录切片终点及跳过整棵子树后的下一个节点索引 */
    t->end = p->pos; t->next = p->count; return (int)n;
}

/* 静态辅助函数: 判断节点 n 是否为字符串且去引号后的内容与 expected 精确一致 */
static int text(parser *p, unsigned n, const char *expected)
{
    token *t = &p->nodes[n]; size_t length = strlen(expected);
    return t->type == '"' && t->end-t->start == length+2 &&
        !memcmp(p->data+t->start+1, expected, length);
}

/*
 * 静态辅助函数: id_time
 * 功能: 从已校验的 36 字符规范小写 UUIDv7 文本中提取前 48 位大端毫秒时间戳
 *       (字符索引 0..7 与 9..12，跳过索引 8 的连字符 '-')。
 */
static uint64_t id_time(const char *id)
{
    unsigned i; uint64_t value=0;
    for (i=0;i<13;++i) if (i!=8) value=(value<<4)|(unsigned)(id[i]<='9' ? id[i]-'0' : id[i]-'a'+10);
    return value;
}

/*
 * 功能说明:
 *   回收命令缓存中签发时间早于或等于 (now - 20000ms) 的旧条目，并单调推进
 *   cache->rejected_through_ms 水位线；仅应在无在途/待发回复时由主循环调用。
 */
void tl_command_collect(tl_command_cache *cache,uint64_t now)
{
    unsigned i,kept=0; uint64_t cutoff;
    if (!cache || cache->count>TL_COMMAND_CACHE_LIMIT || now<1704067200000ULL || now>4102444799999ULL) return;
    cutoff=now-20000;
    /* 水位线只进不退，防止时钟微调或重复调用导致已拒绝旧窗口回退 */
    if (cutoff<=cache->rejected_through_ms) return;
    for (i=0;i<cache->count;++i) if (id_time(cache->replies[i].command_id)>cutoff) cache->replies[kept++]=cache->replies[i];
    cache->count=kept; cache->rejected_through_ms=cutoff;
}

/* 静态辅助函数: 仅校验 id 是否为合法规范小写 UUIDv7 */
static int uuid7(const char *id)
{ return !tl_uuid7_parse(id, NULL, NULL); }

/* 功能说明: 清零初始化命令回复缓存结构体(包含 count 与 rejected_through_ms) */
void tl_command_init(tl_command_cache *cache) { if (cache) memset(cache, 0, sizeof(*cache)); }

/*
 * 功能说明:
 *   下行命令总解析与调度分发实现。
 * 执行流程:
 *   1. 基础入参、主题前缀 "tc/v1/<project>/<device>/down/command/" 与 36B UUIDv7 校验；
 *   2. 封闭解析顶层 JSON，仅允许白名单键 targetDeviceKey/commandKey/input/attempt，
 *      核验 targetDeviceKey == device 及可选 attempt 为正整数(1..INT32_MAX)；
 *   3. 计算原始 input 切片的域隔离指纹(若提供 fingerprint)并查重缓存：
 *      - 命中同一 command_id 且 key/empty/digest 全一致 -> 幂等返回原槽位下标+1；
 *      - 任一属性不一致 -> 判定同 ID 冲突返回 -1；
 *   4. 核验 UUIDv7 时间戳晚于 rejected_through_ms 且缓存未满(满则返回 -2 背压)；
 *   5. 内置命令 readDoorState 直接基于消抖门态构造回复；其他命令若有 handler，
 *      先在缓存占位写入 ACK，再解码 input 切片调用 handler，按返回值(0/>0/<0)
 *      保持 ACK 或覆写为 SUCCESS/FAILED。
 */
int tl_command_dispatch(tl_command_cache *cache, const char *project, const char *device,
                    const char *topic, const char *json, size_t size, unsigned known,
                    unsigned door, const char *utc, tl_lock_id_provider next_id, void *context,
                    tl_command_fingerprint fingerprint, tl_command_handler handler)
{
    parser p;
    char prefix[160], id[37], message_id[37], key[65];
    const char *error = NULL;
    unsigned i, target = 64, command = 64, input = 64, attempt = 64, empty;
    size_t length;
    int result;
    tl_command_reply reply;
    tl_command_input decoded;
    unsigned char digest[32] = {0};
    char output[80] = "{}";
    int outcome = 1;
    /* 入参及约束预检：若注册了业务 handler 则必须同步提供 input 指纹函数 */
    if (!cache || !project || !device || !topic || !json || size < 2 || size >= 512 ||
        known > 1 || door > 1 || !tl_mqtt_valid_utc(utc) || !next_id ||
        cache->count > TL_COMMAND_CACHE_LIMIT || (handler && !fingerprint)) return -1;
    /* 1. 核对主题路由前缀并提取末尾 36 字符 UUIDv7 命令 ID */
    result = snprintf(prefix, sizeof(prefix), "tc/v1/%s/%s/down/command/", project, device);
    if (result <= 0 || (size_t)result >= sizeof(prefix) || strncmp(topic, prefix, (size_t)result)) return -1;
    length = strlen(topic+(size_t)result);
    if (length != 36) return -1;
    memcpy(id, topic+(size_t)result, 37); if (!uuid7(id)) return -1;
    /* 2. 有界解析顶层 JSON 对象，禁止任何尾随非空白字符及白名单外字段 */
    memset(&p, 0, sizeof(p)); p.data = json; p.size = size;
    if (value(&p, 0) != 0 || p.nodes[0].type != '{') return -1;
    space(&p); if (p.pos != size) return -1;
    for (i = 1; i < p.count; i = p.nodes[p.nodes[i].next].next) {
        unsigned n = p.nodes[i].next;
        if (text(&p, i, "targetDeviceKey")) target = n;
        else if (text(&p, i, "commandKey")) command = n;
        else if (text(&p, i, "input")) input = n;
        else if (text(&p, i, "attempt")) attempt = n;
        else return -1;
    }
    /* 必选字段齐全且 targetDeviceKey 必须精确指向本设备 */
    if (target == 64 || command == 64 || input == 64 || !text(&p, target, device) ||
        p.nodes[command].type != '"') return -1;
    if (attempt != 64) {
        /* 可选 attempt 必须为 [1, 2147483647] 内的纯十进制正整数 */
        uint32_t number = 0;
        token *t = &p.nodes[attempt];
        if (t->type != 'N') return -1;
        for (length = t->start; length < t->end; ++length) {
            unsigned digit = (unsigned char)json[length] - '0';
            if (digit > 9 || number > (2147483647u-digit)/10) return -1;
            number = number*10+digit;
        }
        if (!number) return -1;
    }
    length = p.nodes[command].end-p.nodes[command].start-2;
    if (!length || length > 64) return -1;
    memcpy(key, json+p.nodes[command].start+1, length); key[length] = 0;
    empty = p.nodes[input].type == '{' && !p.nodes[input].children;
    /* 3. 计算原始 input 切片指纹并执行缓存幂等查重/冲突拦截 */
    if (fingerprint && fingerprint(context, (const unsigned char *)json+p.nodes[input].start,
            p.nodes[input].end-p.nodes[input].start, digest)) return -1;
    for (i = 0; i < cache->count; ++i) if (!strcmp(cache->replies[i].command_id, id)) {
        if (strcmp(cache->replies[i].command_key, key) || cache->replies[i].input_empty != empty ||
            memcmp(cache->replies[i].input_digest, digest, 32)) return -1;
        return (int)i+1;
    }
    /* 4. 拒绝已回收水位线之前的旧命令 ID；缓存已满时返回 -2 实施背压 */
    if (id_time(id)<=cache->rejected_through_ms) return -1;
    if (cache->count == TL_COMMAND_CACHE_LIMIT) return -2;
    /* 预置内置诊断命令 readDoorState 或无 handler 场景下的错误判定 */
    if (strcmp(key, "readDoorState") && !handler) error = "UNSUPPORTED_COMMAND";
    else if (!empty) error = "INVALID_INPUT";
    else if (!known) error = "STATE_UNAVAILABLE";
    memset(&reply, 0, sizeof(reply)); strcpy(reply.command_id, id); strcpy(reply.command_key, key);
    reply.input_empty = empty;
    memcpy(reply.input_digest, digest, 32);
    if (next_id(context, message_id) || !uuid7(message_id)) return -1;
    if (strcmp(key, "readDoorState") && handler) {
        /* 5. 将 input 顶层对象零拷贝投影到 decoded.fields[0..15] 供业务执行器读取 */
        memset(&decoded, 0, sizeof(decoded)); decoded.object = p.nodes[input].type == '{';
        if (decoded.object && p.nodes[input].children <= 16) {
            for (i = input+1; i < p.nodes[input].next; i = p.nodes[p.nodes[i].next].next) {
                token *k = &p.nodes[i], *v = &p.nodes[k->next];
                tl_command_field *f = &decoded.fields[decoded.count++];
                f->key = json+k->start+1; f->key_size = k->end-k->start-2;
                f->value = json+v->start; f->size = v->end-v->start; f->type = v->type;
                if (v->type == '"') { ++f->value; f->size -= 2; }
            }
        } else decoded.object = 0;
        /* 槽位和原 ACK 先成形入缓存，再调用可能写串口的执行器，防止异常时丢失身份占位。 */
        result = snprintf(reply.json, sizeof(reply.json),
            "{\"messageId\":\"%s\",\"occurredAt\":\"%s\",\"status\":\"ACK\",\"output\":{}}", message_id, utc);
        if (result <= 0 || (size_t)result >= sizeof(reply.json)) return -1;
        reply.size = (size_t)result; cache->replies[cache->count++] = reply;
        error = NULL;
        outcome = handler(context, id, key, &decoded, output, sizeof(output), &error);
        /* 返回 0 保持已入槽的 ACK；若 output 未 NUL 终结同样保守回退为已占位 ACK */
        if (outcome == 0) return (int)cache->count;
        if (outcome > 0) error = NULL;
        if (outcome < 0 && !error) error = "INVALID_INPUT";
        if (!memchr(output, 0, sizeof(output))) return (int)cache->count;
    }
    /* 6. 依据执行结果拼装终态 FAILED 或 SUCCESS 回复 JSON */
    if (error) result = snprintf(reply.json, sizeof(reply.json),
        "{\"messageId\":\"%s\",\"occurredAt\":\"%s\",\"status\":\"FAILED\",\"errorCode\":\"%s\",\"output\":{}}",
        message_id, utc, error);
    else if (handler && strcmp(key, "readDoorState")) result = snprintf(reply.json, sizeof(reply.json),
        "{\"messageId\":\"%s\",\"occurredAt\":\"%s\",\"status\":\"SUCCESS\",\"output\":%s}", message_id, utc, output);
    else result = snprintf(reply.json, sizeof(reply.json),
        "{\"messageId\":\"%s\",\"occurredAt\":\"%s\",\"status\":\"SUCCESS\",\"output\":{\"doorOpen\":%s}}",
        message_id, utc, door ? "true" : "false");
    /* 若业务命令已先占位 ACK 但终态拼装溢出，保留原 ACK 槽位下标返回，避免破坏已占位状态 */
    if (result <= 0 || (size_t)result >= sizeof(reply.json)) return
        handler && strcmp(key, "readDoorState") ? (int)cache->count : -1;
    reply.size = (size_t)result;
    if (handler && strcmp(key, "readDoorState")) cache->replies[cache->count-1] = reply;
    else cache->replies[cache->count++] = reply;
    return (int)cache->count;
}

/*
 * 功能说明:
 *   只读诊断命令简化封装，仅允许内置 readDoorState，不注册外部业务 handler。
 */
int tl_command_read(tl_command_cache *cache, const char *project, const char *device,
    const char *topic, const char *json, size_t size, unsigned known, unsigned door,
    const char *utc, tl_lock_id_provider next_id, void *context)
{
    return tl_command_dispatch(cache, project, device, topic, json, size, known, door,
        utc, next_id, context, NULL, NULL);
}

/* 静态辅助函数: 在 decoded input 顶层字段列表中按精确键名线性查找字段描述符 */
static const tl_command_field *field(const tl_command_input *input, const char *key)
{
    unsigned i;
    size_t size;
    if (!input || !input->object || input->count > 16 || !key) return NULL;
    size = strlen(key);
    for (i = 0; i < input->count; ++i) if (input->fields[i].key_size == size &&
        !memcmp(input->fields[i].key, key, size)) return &input->fields[i];
    return NULL;
}

/*
 * 功能说明:
 *   提取指定键的无符号 32 位十进制整数(拒绝负号、小数点、指数与超 UINT32_MAX)。
 */
int tl_command_field_uint(const tl_command_input *input, const char *key, uint32_t *out)
{
    const tl_command_field *f = field(input, key);
    uint32_t result = 0;
    size_t i;
    if (!f || !out || f->type != 'N' || !f->size) return -1;
    for (i = 0; i < f->size; ++i) {
        unsigned digit = (unsigned char)f->value[i]-'0';
        if (digit > 9 || result > (UINT32_MAX-digit)/10) return -1;
        result = result*10+digit;
    }
    *out = result; return 0;
}

/*
 * 功能说明:
 *   提取指定键的字符串字段到调用方缓冲区并追加 NUL 结尾。
 */
int tl_command_field_text(const tl_command_input *input, const char *key, char *out, size_t capacity)
{
    const tl_command_field *f = field(input, key);
    if (!f || !out || f->type != '"' || f->size >= capacity) return -1;
    memcpy(out, f->value, f->size); out[f->size] = 0; return 0;
}

/*
 * 功能说明:
 *   提取指定键的定长十六进制字符串(严格 2*size 字符)解码为原始字节数组；
 *   遇非法字符立即清零 out，防止残留部分敏感解码结果。
 */
int tl_command_field_hex(const tl_command_input *input, const char *key, unsigned char *out, size_t size)
{
    const tl_command_field *f = field(input, key);
    size_t i;
    if (!f || !out || f->type != '"' || f->size != size*2) return -1;
    for (i = 0; i < size*2; ++i) {
        unsigned char c = (unsigned char)f->value[i];
        unsigned n = c >= '0' && c <= '9' ? c-'0' : c >= 'a' && c <= 'f' ? c-'a'+10 :
            c >= 'A' && c <= 'F' ? c-'A'+10 : 16;
        if (n > 15) { memset(out, 0, size); return -1; }
        if (!(i & 1)) out[i/2] = (unsigned char)(n << 4);
        else out[i/2] |= (unsigned char)n;
    }
    return 0;
}

/*
 * 功能说明:
 *   封闭键白名单核验：确保 input 中的每个字段键都出现在逗号分隔的 keys 列表中。
 */
int tl_command_input_keys(const tl_command_input *input, const char *keys)
{
    unsigned i;
    if (!input || !input->object || input->count > 16 || !keys) return -1;
    for (i = 0; i < input->count; ++i) {
        const char *p = keys;
        int found = 0;
        while (*p) {
            const char *end = strchr(p, ','); size_t size = end ? (size_t)(end-p) : strlen(p);
            if (size == input->fields[i].key_size && !memcmp(p, input->fields[i].key, size)) found = 1;
            if (!end) break;
            p = end+1;
        }
        if (!found) return -1;
    }
    return 0;
}

/*
 * 功能说明:
 *   将指定 command_id 的已缓存 ACK 回复升级为终态 SUCCESS 回复(生成新 messageId)。
 * 返回值:
 *   >0 更新后的槽位下标+1；0 命中但已非 ACK(不重复覆盖)；-1 未找到或参数/编码失败。
 */
int tl_command_complete(tl_command_cache *cache, const char *id, const char *output,
    const char *utc, tl_lock_id_provider next_id, void *context)
{
    unsigned i;
    char message_id[37], body[TL_COMMAND_REPLY_LIMIT];
    int result;
    if (!cache || !id || !output || !tl_mqtt_valid_utc(utc) || !next_id ||
        cache->count > TL_COMMAND_CACHE_LIMIT) return -1;
    for (i = 0; i < cache->count; ++i) if (!strcmp(cache->replies[i].command_id, id)) {
        if (!strstr(cache->replies[i].json, "\"status\":\"ACK\"")) return 0;
        if (next_id(context, message_id) || !uuid7(message_id)) return -1;
        result = snprintf(body, sizeof(body),
            "{\"messageId\":\"%s\",\"occurredAt\":\"%s\",\"status\":\"SUCCESS\",\"output\":%s}",
            message_id, utc, output);
        if (result <= 0 || (size_t)result >= sizeof(body)) return -1;
        memcpy(cache->replies[i].json, body, (size_t)result+1); cache->replies[i].size = (size_t)result;
        return (int)i+1;
    }
    return -1;
}

/*
 * 功能说明:
 *   将指定 command_id 的已缓存 ACK 回复升级为终态 FAILED(EXECUTION_RESULT_UNKNOWN)，
 *   表达指令已发出但无法关联确认物理结果，不谎报物理失败或成功。
 */
int tl_command_unknown(tl_command_cache *cache, const char *id, const char *utc,
    tl_lock_id_provider next_id, void *context)
{
    unsigned i; char message_id[37], body[TL_COMMAND_REPLY_LIMIT]; int length;
    if (!cache || !id || !tl_mqtt_valid_utc(utc) || !next_id || cache->count>TL_COMMAND_CACHE_LIMIT) return -1;
    for (i=0;i<cache->count;++i) if (!strcmp(cache->replies[i].command_id,id)) {
        if (!strstr(cache->replies[i].json,"\"status\":\"ACK\"")) return 0;
        if (next_id(context,message_id) || !uuid7(message_id)) return -1;
        length=snprintf(body,sizeof(body),
            "{\"messageId\":\"%s\",\"occurredAt\":\"%s\",\"status\":\"FAILED\",\"errorCode\":\"EXECUTION_RESULT_UNKNOWN\",\"output\":{}}",message_id,utc);
        if(length<=0 || (size_t)length>=sizeof(body)) return -1;
        memcpy(cache->replies[i].json,body,(size_t)length+1);cache->replies[i].size=(size_t)length;
        return (int)i+1;
    }
    return -1;
}

/*
 * 功能说明:
 *   将缓存槽位中的命令回复封装为标准 MQTT QoS 1 非 retained 命令回复报文。
 */
int tl_command_reply_encode(const tl_command_reply *reply, unsigned char *buffer, size_t size,
                            const char *project, const char *device, uint16_t packet_id, int duplicate)
{
    if (!reply || reply->size >= sizeof(reply->json)) return -1;
    return tl_mqtt_command_reply(buffer, size, project, device, reply->command_id,
                                reply->json, reply->size, packet_id, duplicate);
}

/*
 * 功能说明:
 *   解析并封闭核验平台上行入库回执 JSON(down/uplink/receipt)。
 *   严格要求顶层恰好 4 个字段(messageId/modelVersion/kind/status)，status 必须为
 *   "PERSISTED"，messageId 必须为合法 UUIDv7，modelVersion 必须通过语义版本校验。
 * 返回值:
 *   0 解析并校验通过(*kind: 0=PROPERTY, 1=EVENT)；-1 任一项不合规范。
 */
int tl_uplink_receipt_parse(const char *json, size_t size, char id[37], char version[33], unsigned *kind)
{
    parser p; unsigned i, message=64, model=64, status=64, type=64;
    size_t length;
    if(!json || !id || !version || !kind || size<2 || size>256) return -1;
    memset(&p,0,sizeof(p)); p.data=json; p.size=size;
    if(value(&p,0)!=0 || p.nodes[0].type!='{' || p.nodes[0].children!=4) return -1;
    space(&p); if(p.pos!=size) return -1;
    for(i=1;i<p.count;i=p.nodes[p.nodes[i].next].next) {
        unsigned n=p.nodes[i].next;
        if(text(&p,i,"messageId")) message=n;
        else if(text(&p,i,"modelVersion")) model=n;
        else if(text(&p,i,"kind")) type=n;
        else if(text(&p,i,"status")) status=n;
        else return -1;
    }
    if(message==64 || model==64 || type==64 || status==64 || !text(&p,status,"PERSISTED") ||
       p.nodes[message].type!='"' || p.nodes[message].end-p.nodes[message].start!=38 ||
       p.nodes[model].type!='"') return -1;
    memcpy(id,json+p.nodes[message].start+1,36); id[36]=0;
    length=p.nodes[model].end-p.nodes[model].start-2;
    if(!length || length>32 || !uuid7(id)) return -1;
    memcpy(version,json+p.nodes[model].start+1,length); version[length]=0;
    if(!tl_mqtt_model_version_valid(version)) return -1;
    if(text(&p,type,"PROPERTY")) *kind=0;
    else if(text(&p,type,"EVENT")) *kind=1;
    else return -1;
    return 0;
}

/*
 * 功能说明:
 *   封闭校验隔离原件持久化回执 JSON(down/quarantine/receipt)，并用 6 位位图 seen
 *   验证 6 个必选字段(version=1、sourceRecordId、modelVersion、identityDigest、
 *   entrySha256、status="PERSISTED")全部存在且精确等于期望值(seen == 63)。
 * 返回值:
 *   0 全部匹配通过；-1 语法非法或任一字段缺失/多余/不匹配。
 */
int tl_quarantine_receipt_match(const char *json,size_t size,const char *id,const char *model,const char *identity,const char *digest){
 parser p;unsigned i,seen=0;if(!json||!id||!model||!identity||!digest||size<2||size>512)return -1;
 memset(&p,0,sizeof(p));p.data=json;p.size=size;
 if(value(&p,0)!=0||p.nodes[0].type!='{'||p.nodes[0].children!=6)return -1;
 space(&p);if(p.pos!=size)return -1;
 for(i=1;i<p.count;i=p.nodes[p.nodes[i].next].next){unsigned n=p.nodes[i].next;
  if(text(&p,i,"version")){if(p.nodes[n].type!='N'||p.nodes[n].end-p.nodes[n].start!=1||json[p.nodes[n].start]!='1')return -1;seen|=1;}
  else if(text(&p,i,"sourceRecordId")){if(!text(&p,n,id))return -1;seen|=2;}
  else if(text(&p,i,"modelVersion")){if(!text(&p,n,model))return -1;seen|=4;}
  else if(text(&p,i,"identityDigest")){if(!text(&p,n,identity))return -1;seen|=8;}
  else if(text(&p,i,"entrySha256")){if(!text(&p,n,digest))return -1;seen|=16;}
  else if(text(&p,i,"status")){if(!text(&p,n,"PERSISTED"))return -1;seen|=32;}
  else return -1;
 }
 return seen==63?0:-1;
}
