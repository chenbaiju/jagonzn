/*
 * ============================================================================
 * 文件名称: jagonzn_format.c
 * 所属层级: L1 平台协议与安全核心层
 * 实现概述:
 *   实现 UUIDv7 解析校验、16 字节 UUID 集合检索、UUID 规范文本编码以及
 *   无浮点轻量级 tl_vsnprintf / tl_snprintf。
 *   安全与健壮性设计:
 *   - UUIDv7 校验拒绝大写十六进制、错误连字符位置与非 RFC 9562 版本/变体位，
 *     并在全量解析通过后再一次性拷贝到输出指针，保证失败无副作用；
 *   - tl_vsnprintf 对有符号整数 %d 使用无符号取负 (0u - (unsigned)value)
 *     安全处理 INT_MIN，避免 C 语言有符号溢出未定义行为(UB)；
 *   - 遇到任何未授权的格式说明符(如 %p/%f/%n/%ld 或宽度 > 32)立即报错并将
 *     输出首字节置 0，杜绝半截畸形 JSON 发送到云端。
 * ============================================================================
 */
#include "jagonzn_format.h"
#include <limits.h>
#include <string.h>

/*
 * 功能说明:
 *   解析并严格校验规范小写 UUIDv7 文本，提取 16 字节原始值与 48 位毫秒时间戳。
 * 参数说明:
 *   - id   : 输入的 UUIDv7 字符串(必须为 36 字符小写连字符格式)。
 *   - raw  : 可选输出，16 字节大端原始 UUID(传 NULL 则不输出)。
 *   - time : 可选输出，前 6 字节组成的 48 位大端毫秒时间戳(传 NULL 则不输出)。
 * 返回值:
 *   0 校验通过；-1 格式、版本(须为 '7')或 RFC 4122 变体位(须为 8/9/a/b)非法。
 */
int tl_uuid7_parse(const char *id, unsigned char raw[16], uint64_t *time)
{
    unsigned char bytes[16];
    unsigned i, n = 0, high = 0;
    uint64_t timestamp = 0;
    /* 长度须为 36，第 14 字符(版本半字节)须为 '7'，第 19 字符(变体高两位 10xx)须为 8/9/a/b */
    if (!id || strlen(id) != 36 || id[14] != '7' || !strchr("89ab", id[19])) return -1;
    for (i = 0; i < 36; ++i) {
        unsigned digit;
        /* 连字符必须精确出现在 8-4-4-4-12 分隔位置 */
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (id[i] != '-') return -1; continue; }
        /* 仅接受小写十六进制字符 0-9 / a-f */
        if (id[i] >= '0' && id[i] <= '9') digit = (unsigned)(id[i]-'0');
        else if (id[i] >= 'a' && id[i] <= 'f') digit = (unsigned)(id[i]-'a'+10);
        else return -1;
        if (!(n&1)) high = digit;
        else bytes[n/2] = (unsigned char)(high*16+digit);
        ++n;
    }
    /* 全量校验通过后才提交输出，保证失败不破坏调用方原缓冲 */
    if (raw) memcpy(raw, bytes, 16);
    if (time) {
        /* UUIDv7 前 48 位为大端 Unix 毫秒时间戳 */
        for (i = 0; i < 6; ++i) timestamp = timestamp*256+bytes[i];
        *time = timestamp;
    }
    return 0;
}

/*
 * 功能说明:
 *   在连续的 16 字节 UUID 数组中查找目标 id 是否已存在。
 * 参数说明:
 *   - id    : 目标 16 字节 UUID。
 *   - items : 连续 16 字节 UUID 列表首地址(每步前进 16 字节)。
 *   - count : 列表中元素数量。
 * 返回值:
 *   1 命中冲突；0 不存在；-1 参数指针非法。
 */
int tl_uuid_in(const unsigned char id[16], const void *items, unsigned count)
{
    const unsigned char *p=items;
    if(!id || (!p && count)) return -1;
    while(count--) { if(!memcmp(id,p,16)) return 1; p+=16; }
    return 0;
}

/*
 * 功能说明:
 *   将 16 字节原始 UUID 格式化为 36 字符规范小写文本 + NUL(共 37 字节)。
 * 参数说明:
 *   - raw : 输入 16 字节原始 UUID(支持 UUIDv4 / UUIDv7)。
 *   - out : 输出 37 字节文本缓冲区，在字节索引 4/6/8/10 前插入 '-'。
 */
void tl_uuid_format(const unsigned char raw[16], char out[37])
{
    static const char hex[] = "0123456789abcdef";
    unsigned i, j = 0;
    for (i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out[j++] = '-';
        out[j++] = hex[raw[i]>>4]; out[j++] = hex[raw[i]&15];
    }
    out[j] = 0;
}

/*
 * 内部受限输出写入器结构体:
 *   - out      : 输出缓冲区首地址(capacity 为 0 时允许为 NULL)。
 *   - capacity : 缓冲区总容量(含末尾 NUL 占位)。
 *   - used     : 逻辑上累计应写入的字符总数(不含 NUL，即使发生截断也继续累加)。
 */
typedef struct { char *out; size_t capacity, used; } writer;

/*
 * 静态辅助函数: byte
 * 功能: 向写入器追加单个字符；仅在未超过 capacity - 1 时写入内存，始终递增逻辑计数 used。
 */
static void byte(writer *w, char c)
{
    if (w->capacity && w->used < w->capacity - 1) w->out[w->used] = c;
    ++w->used;
}

/*
 * 功能说明:
 *   执行封闭子集格式化输出(无浮点、无动态内存)，兼容 ARMCC 5.06 与 C99 snprintf 长度契约。
 * 支持格式说明符:
 *   - %%               : 输出字面百分号
 *   - %s               : 输出 NUL 结尾字符串(禁止宽度与 'l' 修饰，禁止 NULL 实参)
 *   - %[0][width]d     : 有符号 int 十进制(禁止 'l' 修饰，最大宽度 32)
 *   - %[0][width][l]u  : 无符号 unsigned / unsigned long 十进制
 *   - %[0][width][l]x/X: 无符号小/大写十六进制
 * 返回值:
 *   >= 0 表示完整所需长度(不含 NUL)；-1 表示参数非法、格式不受支持或长度超 INT_MAX。
 */
int tl_vsnprintf(char *out, size_t capacity, const char *format, va_list args)
{
    writer w;
    unsigned width, zero, is_long, base, i, count, negative;
    unsigned long n;
    /* 十进制 3*sizeof(unsigned long) 足以容纳任意位宽 unsigned long 数字逆序缓冲 */
    char digits[sizeof(unsigned long) * 3 + 1], kind;
    const char *text, *alphabet;
    if (!format || (!out && capacity)) return -1;
    w.out = out; w.capacity = capacity; w.used = 0;
    while (*format) {
        if (*format != '%') { byte(&w, *format++); continue; }
        ++format;
        if (*format == '%') { byte(&w, '%'); ++format; continue; }
        /* 解析可选的 '0' 补零标志与最小字段宽度(上限 32，防止恶意超大宽度) */
        zero = *format == '0'; width = 0;
        while (*format >= '0' && *format <= '9') {
            width = width * 10 + (unsigned)(*format++ - '0'); if (width > 32) goto invalid;
        }
        /* 解析可选的长度修饰符 'l' 与转换字符 */
        is_long = *format == 'l'; if (is_long) ++format;
        kind = *format; if (!kind) goto invalid; ++format;
        if (kind == 's' && !is_long && !width) {
            text = va_arg(args, const char *); if (!text) goto invalid;
            while (*text) byte(&w, *text++);
        } else if (kind == 'u' || kind == 'x' || kind == 'X' || kind == 'd') {
            negative = 0;
            if (kind == 'd') {
                if (is_long) goto invalid;
                /* 转换为无符号后再取相反数，避免 value == INT_MIN 时发生有符号溢出 UB */
                { int value = va_arg(args, int); negative = value < 0;
                  n = negative ? (unsigned)(0u - (unsigned)value) : (unsigned)value; }
            } else n = is_long ? va_arg(args, unsigned long) : va_arg(args, unsigned);
            base = kind == 'x' || kind == 'X' ? 16 : 10;
            alphabet = kind == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            /* 低位优先生成数字字符到临时数组 digits[] */
            count = 0;
            do { digits[count++] = alphabet[n % base]; n /= base; } while (n);
            /* 补零时负号在前(-005)，空格对齐时负号紧贴数字(  -5) */
            if (negative && zero) byte(&w, '-');
            for (i = count + negative; i < width; ++i) byte(&w, zero ? '0' : ' ');
            if (negative && !zero) byte(&w, '-');
            while (count) byte(&w, digits[--count]);
        } else goto invalid;
    }
    if (capacity) out[w.used < capacity ? w.used : capacity - 1] = 0;
    return w.used <= INT_MAX ? (int)w.used : -1;
invalid:
    /* 遇非法格式立即将首字节置空，避免调用方误用半截输出 */
    if (capacity) out[0] = 0;
    return -1;
}

/*
 * 功能说明:
 *   可变参数封装，转发至 tl_vsnprintf 完成受限格式化输出。
 * 返回值:
 *   同 tl_vsnprintf。
 */
int tl_snprintf(char *out, size_t capacity, const char *format, ...)
{
    va_list args;
    int result;
    va_start(args, format); result = tl_vsnprintf(out, capacity, format, args); va_end(args);
    return result;
}
