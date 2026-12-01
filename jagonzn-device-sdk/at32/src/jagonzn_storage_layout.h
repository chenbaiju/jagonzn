/*
 * 文件职责：AT32F415CBT7（128KB 片内 Flash，单页 1024 字节）持久存储页物理地址映射。
 * 层级归属：L2B 板级存储布局层，供板级 Flash 驱动（jagonzn_board_port.c）按逻辑页号定位页首地址。
 * 分区与容量边界：
 *   - 默认 v2 布局（TL_STORE_PAGES = 4）：独占尾部 4 页（0x0801F000～0x0801FFFF，共 4KB）：
 *       页 0～1（0x0801F000～0x0801F7FF）：主上行持久化队列（outbox A/B 双页）
 *       页 2～3（0x0801F800～0x0801FFFF）：命令幂等与状态日志（journal A/B 双页）
 *   - PC 专用布局 3（TL_NATIVE_PC_ONLY_LAYOUT3，TL_STORE_PAGES = 8）：
 *       页 0～3 同上；扩展页 4～7 位于 0x08016000～0x08016FFF（紧接 80KB 应用区之后）：
 *       页 4～5 为隔离归档区（archive A/B），页 6～7 为高优先溢出区（overflow A/B）。
 *   - PC 专用布局 4（TL_NATIVE_PC_ONLY_LAYOUT4，TL_STORE_PAGES = 8）：
 *       页 0～3 同上；84KB 应用区扩至 0x08016FFF，扩展页 4～7 迁至 0x08019800～0x0801A7FF。
 */
#ifndef JAGONZN_STORAGE_LAYOUT_H
#define JAGONZN_STORAGE_LAYOUT_H
#include <stdint.h>

/* 逻辑存储总页数：默认 4 页（主队列+命令日志），PC 布局 3/4 扩展至 8 页（含归档与溢出区）。 */
#if defined(TL_NATIVE_PC_ONLY_LAYOUT3) || defined(TL_NATIVE_PC_ONLY_LAYOUT4)
#define TL_STORE_PAGES 8u
#else
#define TL_STORE_PAGES 4u
#endif

/*
 * 功能：将逻辑存储页号转换为 AT32 片内 Flash 32 位物理页首地址（1024 字节对齐）。
 * 参数：
 *   1. page：逻辑存储页号，有效范围为 0 ～ (TL_STORE_PAGES - 1)；
 *            页 0～3 属于主上行队列及命令日志，页 4～7（仅 8 页布局）属于归档及溢出备用银行。
 * 返回值：对应 Flash 页的物理起始地址。
 * 调用前置：本函数不执行越界拦截，越界页号（page >= TL_STORE_PAGES）必须先由调用方拒绝。
 */
static uint32_t tl_store_page_address(unsigned page)
{
#ifdef TL_NATIVE_PC_ONLY_LAYOUT4
    return page<4 ? 0x0801f000u+page*1024u : 0x08019800u+(page-4)*1024u;
#else
    return page<4 ? 0x0801f000u+page*1024u : 0x08016000u+(page-4)*1024u;
#endif
}
#endif
