/*
 * ============================================================================
 * 文件名称: jagonzn_cycle_clock.h
 * 所属层级: L1 平台协议与安全核心层
 * 模块职责:
 *   将 32 位自由运行的硬件周期计数器(如 Cortex-M DWT->CYCCNT)无漂移、
 *   防回绕地换算为单调递增的毫秒增量，供板级时钟滴答(tl_millis)累加使用。
 * 外部依赖:
 *   - <stdint.h>
 * 可移植性与约束:
 *   - 纯头文件内联算法，无硬件寄存器直接访问，可移植到任何具备 32 位
 *     单调周期计数器的 MCU 平台，也便于在宿主机做单元测试；
 *   - 调用方须保证相邻两次推进的时间间隔严格小于 2^32 个硬件周期
 *     (AT32 工程由 8 秒独立看门狗喂狗周期强制兜底)。
 * ============================================================================
 */
#ifndef JAGONZN_CYCLE_CLOCK_H
#define JAGONZN_CYCLE_CLOCK_H
#include <stdint.h>

/*
 * 硬件周期时钟状态结构体:
 *   CYCCNT 是模 2^32 的硬件计数，调用间隔必须短于一整圈(AT32 本板由 8 秒看门狗约束)。
 *   采用"先求商与余数再叠加历史余数"的算法，避免跨回绕产生的大差值直接加
 *   remainder 时发生 32 位无符号加法溢出。
 * 字段说明:
 *   - last          : 上一次采样记录的 32 位硬件周期计数值。
 *   - remainder     : 不足 1 毫秒的累积周期余数，恒满足 remainder < cycles_per_ms。
 *   - cycles_per_ms : 每毫秒对应的硬件周期数(即主频 Hz / 1000)，不得为 0。
 */
typedef struct { uint32_t last, remainder, cycles_per_ms; } tl_cycle_clock;

/*
 * 功能说明:
 *   根据最新硬件周期计数值推进周期时钟，返回自上次调用以来完整经过的毫秒数，
 *   并保留不足 1 毫秒的周期余数以消除长期累积截断误差。
 * 参数说明(按声明顺序):
 *   1. c       (tl_cycle_clock *): 周期时钟状态结构体指针，使用前须由调用方
 *                                  初始化 last 为起始周期计数、remainder 为 0、
 *                                  cycles_per_ms 为非零主频分频值。
 *   2. current (uint32_t)        : 当前读取的 32 位硬件周期计数(如 DWT->CYCCNT)。
 * 返回值:
 *   - >= 0 : 本次推进累计的完整毫秒数；
 *   - 0    : c 为 NULL、cycles_per_ms 为 0 或距上次不足 1 毫秒。
 * 关键算法与防溢出说明:
 *   - 利用 uint32_t 无符号减法 (uint32_t)(current - c->last) 自动处理 32 位回绕；
 *   - 将 delta 拆分为 whole = delta / cycles_per_ms 与 delta % cycles_per_ms，
 *     仅余数部分与 c->remainder 相加，因二者均小于 cycles_per_ms，在主频
 *     小于 2^31 Hz * 1000 时绝不会溢出。
 */
static uint32_t tl_cycle_clock_advance(tl_cycle_clock *c, uint32_t current)
{
    uint32_t delta, whole, fraction;
    if (!c || !c->cycles_per_ms) return 0;
    /* 模 2^32 无符号差值天然兼容计数器回绕 */
    delta=(uint32_t)(current-c->last); c->last=current;
    /* 商与余数分离计算，防止 delta + remainder 溢出 32 位上限 */
    whole=delta/c->cycles_per_ms; fraction=delta%c->cycles_per_ms+c->remainder;
    whole+=fraction/c->cycles_per_ms; c->remainder=fraction%c->cycles_per_ms;
    return whole;
}
#endif
