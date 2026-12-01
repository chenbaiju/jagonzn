/*
 * 文件职责：L2A 层门磁状态消抖与快照读取接口。
 * 模块关系：下接板级 GPIO 门磁电平采样（通常由 1ms SysTick 中断单写者驱动），
 * 上接锁控运行时（jagonzn_lock_runtime）、锁控心跳门态编码（jagonzn_lock_uart）
 * 及开关锁门磁跃迁确认机制；不直接访问硬件寄存器或 Flash。
 * 设计约束：屏蔽不同锁体门磁的物理电平极性差异；要求采样链路保持连续，
 * 任何超过 20ms 的采样中断均撤销可信门态，且候选电平须持续稳定满 1000ms 才接纳。
 */
#ifndef JAGONZN_DOOR_H
#define JAGONZN_DOOR_H
#include <stdint.h>

/*
 * 门磁消抖状态机上下文。
 * 字段说明：
 * - last_tick：最近一次有效采样时的毫秒级单调时基（ms），用于检测采样空洞（>20ms）。
 * - candidate_since：当前候选电平首次连续出现时的毫秒级时基（ms），用于 1000ms 消抖计时。
 * - closed_level：已核验固件配置指定的“关门”物理电平（0 或 1），用于区分极性相反的锁体门磁。
 * - started：采样链路启动标志（0 未启动或因非法电平重置，1 已进入连续采样）。
 * - candidate：当前正在观察消抖的候选物理电平（0 或 1）。
 * - known：门态可信标志（0 未知/不可信，1 已通过 1000ms 消抖确认）。
 * - door_open：已确认的逻辑门状态（0 关门，1 开门；仅当 known == 1 且未停采时有效）。
 */
typedef struct {
    uint32_t last_tick, candidate_since;
    unsigned closed_level, started, candidate, known, door_open;
} tl_door_source;

/*
 * 功能：初始化门磁状态机并设定关门电平极性。
 * 说明：两种原锁门磁极性相反；必须由已核验的固件配置明确选择关门电平。
 * 参数：
 * - 参数 1（source）：待初始化的门磁状态机上下文指针，不可为 NULL。
 * - 参数 2（closed_level）：关门对应的 GPIO 物理电平，仅允许 0 或 1。
 * 返回值：0 表示初始化成功；-1 表示参数非法（空指针或 closed_level > 1）。
 * 调用前置：须在开启门磁采样中断之前调用，调用后状态机处于 started=0、known=0 初始态。
 */
int tl_door_init(tl_door_source *, unsigned);

/*
 * 功能：输入一次门磁 GPIO 原始电平样本并推进消抖状态机。
 * 说明：中断连续采样，间隔超过 20ms 取消可信状态；稳定 1 秒（1000ms）才接纳初始值或变化。
 * 参数：
 * - 参数 1（source）：门磁状态机上下文指针，须已通过 tl_door_init 初始化。
 * - 参数 2（now）：当前毫秒级单调时间戳（ms，支持 uint32_t 回绕差值运算）。
 * - 参数 3（level）：本次读取的门磁原始物理电平，仅允许 0 或 1；传入非法值将撤销可信态。
 * 返回值：
 * - 1：门磁首次达到可信状态，或已确认的逻辑门态（开/关）发生稳定跃迁；
 * - 0：采样正常但尚未满 1000ms、发生抖动/空洞重置，或逻辑门态无变化；
 * - -1：参数非法（空指针、closed_level 非法或 level > 1）。
 * 调用前置：应由单一写者（如 1ms SysTick 中断）周期调用，采样间隔不得超过 20ms。
 */
int tl_door_sample(tl_door_source *, uint32_t, unsigned);

/*
 * 功能：读取门磁当前逻辑状态的一致性快照。
 * 说明：调用者屏蔽采样中断后读取快照；停采超过 20ms 不能继承此前可信门态。
 * 参数：
 * - 参数 1（source）：带 volatile 修饰的只读门磁状态机指针（中断写、主循环读）。
 * - 参数 2（now）：读取时刻的毫秒级单调时间戳（ms），用于校验距 last_tick 是否超过 20ms。
 * - 参数 3（known）：输出门态是否可信（1 可信，0 未知/超时失效），调用方须保证非 NULL。
 * - 参数 4（open）：输出逻辑门状态（1 开门，0 关门；仅当 *known == 1 时可作为有效事实），非 NULL。
 * 返回值：无。
 * 调用前置：调用方在主循环中须先屏蔽门磁采样中断（短临界区）再调用本函数，避免撕裂读。
 */
void tl_door_read(const volatile tl_door_source *, uint32_t, unsigned *, unsigned *);
#endif
