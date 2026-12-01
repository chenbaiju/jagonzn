/*
 * 文件实现概述：L2A 层门磁采样消抖与新鲜度校验实现。
 * 核心机制：
 * 1. 极性解耦：通过 closed_level（0 或 1）将物理 GPIO 电平映射为逻辑门态（level != closed_level 即开门）。
 * 2. 连续性保护：两次采样间隔或读取距末次采样超过 20ms 即判定采样中断，立刻撤销 known，
 *    禁止在停采或主循环阻塞期间继续沿用过期的门态事实。
 * 3. 1000ms 稳态消抖：同一候选电平连续保持 >= 1000ms 后才确认初始门态或状态跃迁，
 *    全部时间差均采用 uint32_t 无符号减法，天然兼容 49.7 天 tick 回绕。
 */
#include "jagonzn_door.h"
#include <string.h>

/* 清零门磁状态机上下文并保存经核验的关门参考电平（0 或 1）。 */
int tl_door_init(tl_door_source *source, unsigned closed_level)
{
    if (!source || closed_level > 1) return -1;
    memset(source, 0, sizeof(*source)); source->closed_level = closed_level; return 0;
}

/*
 * 逐样本推进门磁消抖状态机：
 * - 非法电平直接清除 started/known，防止异常读数污染状态；
 * - 首帧或采样间隔超过 20ms 时撤销 known 并重新开启候选观察期；
 * - 候选电平变化时刷新 candidate_since 重新计时；
 * - 候选电平连续稳定满 1000ms 且产生首次确认或状态变化时更新 door_open 并返回 1。
 */
int tl_door_sample(tl_door_source *source, uint32_t now, unsigned level)
{
    unsigned door;
    if (!source || source->closed_level > 1) return -1;
    /* 物理电平只允许 0/1；异常输入立刻使状态机退回未启动、不可信态。 */
    if (level > 1) { source->known = source->started = 0; return -1; }
    /* 首次采样或距上次采样超过 20ms（采样空洞）：撤销既有可信门态并重启消抖起点。 */
    if (!source->started || (uint32_t)(now-source->last_tick) > 20) {
        source->known = 0; source->started = 1; source->candidate = level;
        source->candidate_since = source->last_tick = now; return 0;
    }
    source->last_tick = now;
    /* 电平与当前候选不一致：视为抖动或刚开始跃迁，重置 1000ms 稳定计时起点。 */
    if (source->candidate != level) {
        source->candidate = level; source->candidate_since = now; return 0;
    }
    /* 按关门参考电平极性换算逻辑门态：与 closed_level 不等即为开门（1）。 */
    door = level != source->closed_level;
    /* 候选电平稳定持续满 1000ms，且为首次确认或逻辑门态发生实际变化时才提交并回报 1。 */
    if ((uint32_t)(now-source->candidate_since) >= 1000 &&
        (!source->known || source->door_open != door)) {
        source->known = 1; source->door_open = door; return 1;
    }
    return 0;
}

/*
 * 在调用方已屏蔽采样中断的短临界区内导出快照：
 * 除检查 source->known 外，额外校验距 last_tick 未超过 20ms，确保停采时不泄露旧门态。
 */
void tl_door_read(const volatile tl_door_source *source, uint32_t now,
                  unsigned *known, unsigned *open)
{
    *known = source->known && (uint32_t)(now-source->last_tick) <= 20;
    *open = source->door_open;
}
