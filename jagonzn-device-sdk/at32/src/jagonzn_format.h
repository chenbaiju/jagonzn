/*
 * ============================================================================
 * 文件名称: jagonzn_format.h
 * 所属层级: L1 平台协议与安全核心层
 * 模块职责:
 *   提供整个 AT32 设备 SDK 共用的无浮点受限格式化函数(tl_snprintf /
 *   tl_vsnprintf)以及 UUIDv7 严格校验/解析、16 字节 UUID 集合冲突检查和
 *   规范小写连字符文本编码工具。
 *   在 ARMCC 5.06 (__CC_ARM) 或显式开启 TL_FIXED_FORMAT 时，将标准库
 *   snprintf / vsnprintf 重定向到本模块，避免引入庞大的浮点 stdio 库并保证
 *   跨编译器行为一致。
 * 外部依赖:
 *   - <stddef.h>, <stdarg.h>, <stdint.h>
 * 可移植性与约束:
 *   - 零硬件与操作系统依赖，纯标准 C89/C99 实现，无堆分配；
 *   - 必须在包含 <stdio.h> 之后包含本头文件，以确保宏重定向生效且不破坏
 *     系统头文件声明。
 * ============================================================================
 */
#ifndef JAGONZN_FORMAT_H
#define JAGONZN_FORMAT_H
#include <stddef.h>
#include <stdarg.h>
#include <stdint.h>

/*
 * 功能说明:
 *   对 UUIDv7 规范文本进行严格校验与解码(RFC 9562 小写连字符 36 字符格式，
 *   版本号必须为 '7'，变体位必须为 '8'/'9'/'a'/'b')。
 *   解析失败时不修改任何输出缓冲区；允许将输出指针传 NULL 以仅执行校验。
 * 参数说明(按声明顺序):
 *   1. id   (const char *)      : 待校验/解析的 NUL 结尾 UUIDv7 文本字符串。
 *   2. raw  (unsigned char [16]): 可选输出，成功时写入 16 字节大端原始 UUID；传 NULL 忽略。
 *   3. time (uint64_t *)        : 可选输出，成功时写入前 48 位大端 Unix 毫秒时间戳；传 NULL 忽略。
 * 返回值:
 *   -  0 : 校验及解码成功；
 *   - -1 : 指针为 NULL、长度不为 36、连字符位置错误、含大写/非法字符或版本/变体非法。
 */
int tl_uuid7_parse(const char *, unsigned char [16], uint64_t *);

/*
 * 功能说明:
 *   在连续存放的 16 字节原始 UUID 数组中线性检索指定 UUID，用于去重与冲突检查。
 *   无效输入返回负数，调用方应按错误处理并拒绝继续分配或落盘。
 * 参数说明(按声明顺序):
 *   1. id    (const unsigned char [16]): 待查找的 16 字节目标 UUID，不得为 NULL。
 *   2. items (const void *)            : 连续存放的 16 字节 UUID 数组首地址；
 *                                        当 count > 0 时不得为 NULL。
 *   3. count (unsigned)                : items 数组中的 UUID 元素个数(每个占 16 字节)。
 * 返回值:
 *   -  1 : 在数组中命中相同 16 字节 UUID(存在冲突/已存在)；
 *   -  0 : 数组中不存在该 UUID；
 *   - -1 : id 为 NULL，或 count > 0 但 items 为 NULL。
 */
int tl_uuid_in(const unsigned char [16], const void *, unsigned);

/*
 * 功能说明:
 *   将已生成或已校验的 16 字节原始 UUID(适用于 UUIDv4 / UUIDv7)编码为标准
 *   36 字符小写连字符文本(8-4-4-4-12)并追加结尾 NUL(共写入 37 字节)。
 * 参数说明(按声明顺序):
 *   1. raw (const unsigned char [16]): 输入的 16 字节原始 UUID 字节数组，不得为 NULL。
 *   2. out (char [37])               : 输出文本缓冲区(至少 37 字节)，不得为 NULL。
 * 返回值:
 *   无返回值 (void)。
 */
void tl_uuid_format(const unsigned char [16], char [37]);

/*
 * 功能说明:
 *   固件专用轻量级格式化输出函数：仅支持封闭的整数与字符串格式子集
 *   (%%、%s、%d、%u、%lu、%x、%lx、%X、%lX，支持可选 0 填充与最大宽度 32，
 *   不支持浮点、精度、负号左对齐或 %ld)，不引入浮点 stdio 库；
 *   发生截断时遵循 C99 语义，仍返回完整输出所需的字节数(不含末尾 NUL)。
 * 参数说明(tl_snprintf 按声明顺序):
 *   1. out      (char *)      : 目标输出缓冲区；当 capacity > 0 时保证以 NUL 结尾。
 *   2. capacity (size_t)      : out 缓冲区总容量(字节)；允许为 0 以仅测算长度。
 *   3. format   (const char *): 封闭子集格式串，不得为 NULL。
 *   4. ...                    : 与格式串逐一对应的可变参数(%s 实参不得为 NULL)。
 * 返回值:
 *   - >= 0 : 不计末尾 NUL 时完整格式化所需的字节数(>= capacity 表示发生截断)；
 *   - -1   : 参数非法、格式串包含不支持的说明符/超限宽度、%s 为 NULL 或结果超 INT_MAX
 *            (此时若 capacity > 0，out[0] 会被清零置空串)。
 */
int tl_snprintf(char *, size_t, const char *, ...);

/*
 * 功能说明:
 *   tl_snprintf 的 va_list 版本，核心格式化实现见 tl_snprintf 契约说明。
 * 参数说明(按声明顺序):
 *   1. out      (char *)      : 目标输出缓冲区(capacity > 0 时不得为 NULL)。
 *   2. capacity (size_t)      : out 缓冲区总字节容量。
 *   3. format   (const char *): 受限格式串，不得为 NULL。
 *   4. args     (va_list)     : 可变参数列表。
 * 返回值:
 *   同 tl_snprintf：成功返回完整所需字节数(>= 0)，非法输入或不支持格式返回 -1。
 */
int tl_vsnprintf(char *, size_t, const char *, va_list);

/* 在 ARMCC 5.06 (__CC_ARM) 或显式定义 TL_FIXED_FORMAT 时，用受限无浮点实现替换标准 snprintf 族 */
#if defined(__CC_ARM) || defined(TL_FIXED_FORMAT)
#define snprintf tl_snprintf
#define vsnprintf tl_vsnprintf
#endif
#endif
