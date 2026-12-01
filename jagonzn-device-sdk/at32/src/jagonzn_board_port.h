/*
 * 文件职责：L3A 板级硬件适配层接口（AT32F415CBT7 / JG-M01 NET V0.4 + MAIN V0.3）。
 * 所属层级：L3A 板级外设与移植边界层，屏蔽 MCU 寄存器细节，向主循环与协议栈暴露最小硬件原语。
 * 硬件与外部库依赖：
 *   - AT32F415 标准外设库（at32f4xx.h）：GPIO、AFIO、USART1/2、IWDG、SysTick、DWT、片内 Flash。
 *   - WCH CH395 以太网芯片命令头文件（CH395INC.H、CH395CMD.H）。
 * 硬件引脚与外设接线（NET V0.4 / MAIN V0.3）：
 *   - USART1（AFIO 重映射至 PB6 TX / PB7 RX，19200bps 8N1）：对接锁控板双向业务串口。
 *   - USART2（PA2 TX / PA3 RX，57600bps 8N1）：对接 CH395 串口命令与数据通道。
 *   - PA1：CH395 硬件复位引脚（推挽输出，低电平复位）；PB1：CH395 板级配置引脚（默认拉低）。
 *   - PB3：门磁传感器上拉输入（禁用 JTAG 释放 PB3/PB4，保留 SWD 调试接口）。
 *   - IWDG：256 分频、重载值 1250（约 8 秒超时，基于片内约 40kHz LSI）。
 *   - 尾部受限 Flash 存储区：默认 0x0801F000..0x08020000 共 4 页（PC 专用 Layout3/4 为 8 页）。
 */
#ifndef JAGONZN_BOARD_PORT_H
#define JAGONZN_BOARD_PORT_H
#include <stddef.h>
#include <stdint.h>
#include "at32f4xx.h"
#include "CH395INC.H"
#include "CH395CMD.H"
/* NET V0.4/MAIN V0.3：PB6/7锁控19200，PA2/3 CH395 57600，PB3门磁。 */

/*
 * 功能：初始化 AT32F415 板级时钟时基（DWT CYCCNT + 1ms SysTick）、GPIO 引脚重映射与电平、
 *       USART1(19200)/USART2(57600) 接收中断以及约 8 秒超时的独立看门狗 IWDG。
 * 参数：无。
 * 返回值：0 表示初始化成功并已重新使能全局中断；-1 表示系统主频非 1000Hz 整倍数、
 *         芯片缺少/未启动 DWT CYCCNT 或 SysTick 配置失败（失败时未开启全局中断）。
 * 调用前置：上电启动早期、外设与 CH395 访问前调用一次；调用前须已设置好 SCB->VTOR。
 */
int tl_board_port_init(void);

/*
 * 功能：读取 Cortex-M4 DWT->CYCCNT 周期计数器，推进全局单调毫秒计数 tl_millis。
 * 参数：无。
 * 返回值：无。
 * 调用前置：仅在 tl_board_port_init 成功初始化 DWT 后调用（默认由 1ms SysTick_Handler 调用）；
 *           两次调用间隔必须小于 32 位 CYCCNT 回绕周期（本板由 8 秒看门狗强约束）。
 */
void tl_port_clock_update(void);

/*
 * 功能：喂狗（重载 IWDG 计数器），防止约 8 秒看门狗超时触发系统复位。
 * 参数：无。
 * 返回值：无。
 * 调用前置：可在主循环及耗时 Flash/延时等待中反复调用，无重入副作用。
 */
void tl_port_watchdog(void);

/*
 * 功能：读取 PB3 门磁输入引脚的当前原始电平（未消抖）。
 * 参数：无。
 * 返回值：1 表示高电平，0 表示低电平；具体对应开门还是关门由上层门磁极性配置解释。
 * 调用前置：须在 tl_board_port_init 完成 PB3 上拉输入及 JTAG 禁用配置后调用；可在 SysTick 中断调用。
 */
unsigned tl_port_door_level(void);

/*
 * 功能：从 USART1（PB6/PB7 锁控串口）无锁环形接收缓冲区非阻塞取出已收到的字节。
 * 参数：
 *   1. 第 1 参数（unsigned char *）：接收输出缓冲区首地址，不可为 NULL。
 *   2. 第 2 参数（size_t）：输出缓冲区最大可容纳字节数。
 * 返回值：实际拷贝的字节数（0 表示当前无新数据或指针为空）。
 * 调用前置：仅限主循环单消费者上下文调用（与 USART1_IRQHandler 单生产者配对）。
 */
size_t tl_port_lock_read(unsigned char *, size_t);

/*
 * 功能：通过 USART1（PB6/PB7 锁控串口）阻塞发送完整字节序列，每字节带 10ms 发送寄存器空超时保护。
 * 参数：
 *   1. 第 1 参数（const unsigned char *）：待发送数据首地址，不可为 NULL。
 *   2. 第 2 参数（size_t）：待发送字节长度，最大允许 287 字节。
 * 返回值：0 表示全部字节写入发送寄存器成功；-1 表示参数非法、长度超限或单字节发送超时（>10ms）。
 * 调用前置：tl_board_port_init 已成功初始化 USART1，且 SysTick 已正常运行以驱动 tl_millis。
 */
int tl_port_lock_write(const unsigned char *, size_t);

/*
 * 功能：拉低 PA1 复位引脚 250ms 后再拉高保持 250ms 对 CH395 执行硬复位，
 *       并关中断清空 USART2 接收环形缓冲及粘滞通信故障标志 network_fault。
 * 参数：无。
 * 返回值：无。
 * 调用前置：须在 tl_board_port_init 完成 PA1/USART2/SysTick 初始化后调用（内部忙等期间会自动喂狗）。
 */
void tl_port_network_reset(void);

/*
 * 功能：查询 CH395 串口（USART2）是否发生粘滞通信故障（发送超时、1000ms 读超时或接收环满溢出）。
 * 参数：无。
 * 返回值：非 0（1）表示已置位故障标志，后续 CH395 命令读写将被短路直到调用 tl_port_network_reset；
 *         0 表示通信正常。
 * 调用前置：任意时刻可查询；上层检测到非 0 后应触发断开与 CH395 复位重试流程。
 */
unsigned tl_port_network_fault(void);

/* 全局单调递增毫秒时钟，由 tl_port_clock_update（SysTick 中断）更新，供主循环与驱动超时计算。 */
extern volatile uint32_t tl_millis;

/* 串口接收环形缓冲溢出诊断计数：[0] 为 USART1 锁控串口丢字节次数，[1] 为 USART2 CH395 串口丢字节次数。 */
extern volatile uint32_t tl_port_uart_overruns[2];

/* 新尾部日志专用四页：0x0801F000..0x08020000；不允许任意地址写入。 */

/*
 * 功能：按受限页索引读取一整个 1024 字节的板级专用 Flash 存储页（映射边界由 jagonzn_storage_layout.h 限定）。
 * 参数：
 *   1. 第 1 参数（unsigned）：逻辑页号，范围 0..(TL_STORE_PAGES - 1)（默认 0..3，Layout3/4 为 0..7）。
 *   2. 第 2 参数（unsigned char [1024]）：输出缓冲区，调用方保证至少 1024 字节且非 NULL。
 * 返回值：0 表示读取成功；-1 表示页号越界或输出指针为空。
 * 调用前置：仅限主循环上下文调用，用于 outbox / journal（及 Layout3/4 的 archive / overflow）分区读回。
 */
int tl_port_store_read(unsigned, unsigned char [1024]);

/*
 * 功能：擦除指定逻辑页号的 1024 字节板级专用 Flash 存储页（擦除前后自动喂狗并加解锁 Flash）。
 * 参数：
 *   1. 第 1 参数（unsigned）：逻辑页号，范围 0..(TL_STORE_PAGES - 1)。
 * 返回值：0 表示页擦除成功（FLASH_PRC_DONE）；-1 表示页号越界或片内 Flash 擦除报错。
 * 调用前置：仅限受审查的持久化存储模块调用；擦除期间 CPU 暂停取指，须确保 IWDG 裕量充足。
 */
int tl_port_store_erase(unsigned);

/*
 * 功能：按 16 位半字小端序向指定逻辑页号的受限 Flash 存储页编程写入数据（每半字前喂狗）。
 * 参数：
 *   1. 第 1 参数（unsigned）：逻辑页号，范围 0..(TL_STORE_PAGES - 1)。
 *   2. 第 2 参数（unsigned）：页内起始字节偏移，必须为偶数且不超过 1024。
 *   3. 第 3 参数（const unsigned char *）：待写入源数据指针，不可为 NULL。
 *   4. 第 4 参数（size_t）：写入字节数，必须为非零偶数且满足 offset + size <= 1024。
 * 返回值：0 表示全部半字编程完成；-1 表示参数非法/未按 2 字节对齐/越界或半字编程失败。
 * 调用前置：目标区域须已处于擦除后的 0xFF 状态；写入过程会自动解锁并在结束后重新上锁 Flash。
 */
int tl_port_store_write(unsigned, unsigned, const unsigned char *, size_t);
#endif
