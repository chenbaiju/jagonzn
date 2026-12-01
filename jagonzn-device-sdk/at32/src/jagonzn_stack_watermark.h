/*
 * 文件职责：主栈（MSP）高水位涂抹与写入下界扫描辅助工具（仅头文件静态实现）。
 * 层级归属：L2B 板级运行诊断层，配合 TL_STACK_WATERMARK 宏由 jagonzn_board_main.c 调用，
 *           测量结果随存储诊断日志（TL_MQTT_RUNTIME_LOG）上报。
 * 容量与语义边界：
 *   - 固定面向 8192 字节（8KB）向下生长的 Cortex-M 主栈，不依赖链接脚本以外的动态配置。
 *   - 仅测量被实际写过非特征字的字节范围；已移动 SP 分配但未写入（或恰巧写入特征字）的
 *     栈空间不会反映在水位中，因此返回值为严格下界而非绝对峰值。
 */
#ifndef JAGONZN_STACK_WATERMARK_H
#define JAGONZN_STACK_WATERMARK_H
#include <stdint.h>
#include <stddef.h>

/* 32 位栈未用区涂抹特征字，用于区分从未被写入与曾被函数帧/中断写过的栈内存。 */
#define TL_STACK_PATTERN 0xa55a39c6u
/* 当前活动栈指针（MSP）下方保留的安全保护带（128 字节），防止涂抹破坏当前调用帧或中断现场。 */
#define TL_STACK_GUARD_BYTES 128u

/*
 * 功能：用 TL_STACK_PATTERN 涂抹主栈低地址未用区间 [base, align4(active - TL_STACK_GUARD_BYTES))。
 * 参数：
 *   1. base  ：栈底地址（8KB 栈空间的最低有效地址，须 4 字节对齐）。
 *   2. top   ：栈顶地址（初始栈指针 __initial_sp，须 4 字节对齐且满足 top - base == 8192）。
 *   3. active：调用瞬间采样的当前活动栈指针（MSP）值，须 4 字节对齐且满足
 *              base + TL_STACK_GUARD_BYTES < active <= top。
 * 返回值：0 表示涂抹成功；-1 表示地址未对齐、栈长非 8192 字节或 active 越界（不执行写入）。
 * 调用前置：须在启动早期、关中断（避免 ISR 压栈竞态）且确认当前运行于 MSP 时调用一次，
 *           调用方应缓存 align4(active - TL_STACK_GUARD_BYTES) 作为后续扫描的 paint_end。
 */
static int tl_stack_paint(volatile uint32_t *base, volatile uint32_t *top, uintptr_t active)
{
    uintptr_t lo=(uintptr_t)base, hi=(uintptr_t)top, end;
    volatile uint32_t *p;
    if ((lo & 3u) || (hi & 3u) || hi <= lo || hi-lo != 8192u ||
        active > hi || active <= lo + TL_STACK_GUARD_BYTES || (active & 3u)) return -1;
    /* 从当前栈指针向下扣减保护带并按 4 字节对齐，得到安全涂抹上界。 */
    end=(active-TL_STACK_GUARD_BYTES)&~(uintptr_t)3u;
    for(p=base;(uintptr_t)p<end;++p) *p=TL_STACK_PATTERN;
    return 0;
}

/*
 * 功能：自栈底向高地址扫描首个偏离 TL_STACK_PATTERN 的字，计算已观测到的主栈写入深度下界。
 * 参数：
 *   1. base     ：栈底地址（与 tl_stack_paint 调用时一致）。
 *   2. top      ：栈顶地址（__initial_sp）。
 *   3. paint_end：涂抹上界指针（align4(active - TL_STACK_GUARD_BYTES)，不含保护带）。
 * 返回值：已写栈深度下界（字节数，即 top - 首个非特征字地址）；
 *         若整个已涂抹区间均未被改写，则返回 0（保护区本身未填充，不能算作已观测水位）。
 * 调用前置：必须先成功执行过 tl_stack_paint，且传入与之匹配的 base/top/paint_end。
 */
static uint32_t tl_stack_written_lower_bound(const volatile uint32_t *base,
                                              const volatile uint32_t *top,
                                              const volatile uint32_t *paint_end)
{
    const volatile uint32_t *p=base;
    while(p<paint_end && *p==TL_STACK_PATTERN) ++p;
    if(p==paint_end) return 0; /* 保护区本身未填充，不能算作已观测水位。 */
    return (uint32_t)((uintptr_t)top-(uintptr_t)p);
}
#endif
