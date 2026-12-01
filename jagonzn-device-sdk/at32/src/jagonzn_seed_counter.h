/*
 * 文件职责：Jagonzn L3B 随机种子防重放层 —— 基于 AT32F415 片内 Flash 一次性半字的单调计数器驱动接口。
 *
 * 所属层次与片内 Flash 物理地址规划：
 * - 位于 L3B 加密种子存储（jagonzn_seed_store）之下，提供物理不可回退的单调序号以阻断
 *   随机种子及 AES-GCM Nonce 重放攻击；
 * - 占用 AT32F415 主 Flash 第 98~101 页共 4KB 连续空间（0x08018800..0x08019800），紧接在
 *   加密种子双页存储区（0x08018000..0x08018800）之后，与配置区、早期区及业务页严格物理隔离。
 *
 * 寿命与安全约束：
 * - 4KB 空间按 2 字节（16 位半字）划分为 2048 个一次性（OTP 语义）槽位，初始为擦除态 0xFFFF，
 *   每次推进按顺序将下一个空半字编程为 0x0000；
 * - 本驱动严禁提供任何页擦除或计数回退接口；耗尽 2048 次后必须走换根重新置备流程。
 */
#ifndef TL_SEED_COUNTER_H
#define TL_SEED_COUNTER_H
#include "jagonzn_seed_store.h"
/* 单调计数器片内 Flash 起始地址（主 Flash 第 98 页，0x08018800）。 */
#define TL_SEED_COUNTER_BASE 0x08018800u
/* 单调计数器片内 Flash 结束地址（主 Flash 第 102 页起始，共 4 页 4096 字节）。 */
#define TL_SEED_COUNTER_END 0x08019800u
/* 单调计数器总槽位数：4096 字节 / 2 字节半字 = 2048 个一次性半字槽位。 */
#define TL_SEED_COUNTER_LIMIT 2048u
/* 2048个一次性半字，约1024次两份材料启动；满后须换根重置备，运行时不擦除。
 *
 * 功能：初始化片内 Flash 一次性半字单调计数器接口，绑定 sLib 根身份上下文用于烧写前硬件保护复核。
 * 参数：
 *   [1] 已绑定预期设备身份的 tl_slib_context 指针（不可为 NULL，须在计数器生命周期内有效）。
 *   [2] 输出 tl_seed_counter 回调结构体指针（不可为 NULL，绑定内部 count 与 burn 回调）。
 * 返回值：
 *   0  - 初始化成功；
 *   -1 - 参数指针为空。
 * 安全约束：
 *   每次调用 burn 推进计数前均实时通过 tl_slib_material_read 复核芯片 FAP/sLib 硬件保护及根身份，
 *   并在计数区间采用连续前缀校验防止跳格写入或损坏区域逃逸检测。
 */
int tl_seed_counter_init(tl_slib_context *,tl_seed_counter *);
#endif
