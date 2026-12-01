/*
 * 文件实现概述：L3A AT32F415 原板硬件适配实现（JG-M01 NET V0.4 / MAIN V0.3）。
 * Jagonzn原板硬件适配：仅芯片驱动与引脚/波特率参考旧工程，无旧业务状态。
 * 核心实现机制：
 *   1. 受限尾部 Flash 访问：通过 jagonzn_storage_layout.h 将逻辑页号 0..(TL_STORE_PAGES-1)
 *      映射至固定物理页，按 1KB 整页擦除、16 位半字小端编程，每步操作前后自动喂狗。
 *   2. 精准单调毫秒时基：以 Cortex-M4 DWT->CYCCNT 硬件周期计数器配合 tl_cycle_clock 余数累加，
 *      在 1ms SysTick 中断中推进 tl_millis，避免中断抖动导致的长期漂移。
 *   3. 无锁单生产者/单消费者串口环形缓冲：USART1（256B，PB6/PB7 19200bps 锁控）与
 *      USART2（512B，PA2/PA3 57600bps CH395）在中断中写入 head、主循环读出 tail，使用 __DMB() 保证可见性。
 *   4. CH395 底层串口胶水：实现 WCH CH395CMD.C 所需的字节发送/接收/延时原语并直接 #include "CH395CMD.C"，
 *      引入粘滞故障标志 network_fault，任一超时或缓冲溢出均短路后续命令直至硬件复位恢复。
 */
#include "jagonzn_board_port.h"
#include "jagonzn_cycle_clock.h"
#include "jagonzn_storage_layout.h"
#include <string.h>

/* 串口接收环形缓冲：lock_rx(256B) 承接 USART1 锁控帧，network_rx(512B) 承接 USART2 CH395 应答与报文。 */
static unsigned char lock_rx[256], network_rx[512];
/* 环形队列读写下标：*_head 仅由对应 UART ISR 递增，*_tail 仅由主循环（或关中断复位）递增。 */
static volatile unsigned lock_head, lock_tail, network_head, network_tail;
/* CH395 串口通信粘滞故障标志：任一写超时、1000ms 读超时或 RX 缓冲满即置 1，仅 tl_port_network_reset 清除。 */
static volatile unsigned network_fault;
/* DWT 周期到毫秒的整数商/余数累加状态。 */
static tl_cycle_clock cycle_clock;
/* 串口接收溢出诊断计数器：[0] USART1 锁控串口，[1] USART2 CH395 串口。 */
volatile uint32_t tl_port_uart_overruns[2];

/* 读取一页（1024B）受限业务 Flash；页号超出 TL_STORE_PAGES 或指针为空立即拒绝。 */
int tl_port_store_read(unsigned page, unsigned char out[1024])
{
    if (page >= TL_STORE_PAGES || !out) return -1;
    memcpy(out, (const void *)(tl_store_page_address(page)), 1024); return 0;
}

/* 擦除一页（1024B）受限业务 Flash；擦除前后各喂一次看门狗并严格配对解锁/上锁。 */
int tl_port_store_erase(unsigned page)
{
    FLASH_Status status;
    if (page >= TL_STORE_PAGES) return -1;
    tl_port_watchdog(); FLASH_Unlock(); status = FLASH_ErasePage(tl_store_page_address(page));
    FLASH_Lock(); tl_port_watchdog(); return status == FLASH_PRC_DONE ? 0 : -1;
}

/* 向受限业务 Flash 按 16 位半字小端序编程；要求 offset 与 size 均为偶数且不跨越 1024B 页边界。 */
int tl_port_store_write(unsigned page, unsigned offset, const unsigned char *bytes, size_t size)
{
    size_t i;
    int result = 0;
    if (page >= TL_STORE_PAGES || !bytes || !size || (offset & 1) || (size & 1) || offset > 1024 || size > 1024-offset) return -1;
    FLASH_Unlock();
    for (i = 0; i < size; i += 2) {
        uint16_t value = (uint16_t)((unsigned)bytes[i] | (unsigned)bytes[i+1]<<8);
        tl_port_watchdog();
        if (FLASH_ProgramHalfWord(tl_store_page_address(page)+offset+(uint32_t)i, value) != FLASH_PRC_DONE) { result = -1; break; }
    }
    FLASH_Lock(); return result;
}

/* 重载片内独立看门狗（IWDG）计数器。 */
void tl_port_watchdog(void) { IWDG_ReloadCounter(); }

/* 根据 DWT->CYCCNT 增量推进全局毫秒时钟 tl_millis（由 SysTick_Handler 每 1ms 调用）。 */
void tl_port_clock_update(void)
{
    tl_millis+=tl_cycle_clock_advance(&cycle_clock,DWT->CYCCNT);
}

/* 基于 tl_millis 的无符号回绕安全毫秒忙等延时，等待期间持续喂狗。 */
static void delay_ms(uint32_t duration)
{
    uint32_t begin = tl_millis;
    while ((uint32_t)(tl_millis - begin) < duration) tl_port_watchdog();
}

/* 统一配置指定 GPIO 端口与引脚组的工作模式，输出翻转速度固定 50MHz。 */
static void pin(GPIO_Type *gpio, uint16_t pins, GPIOMode_Type mode)
{
    GPIO_InitType value;
    GPIO_StructInit(&value); value.GPIO_Pins = pins; value.GPIO_Mode = mode;
    value.GPIO_MaxSpeed = GPIO_MaxSpeed_50MHz; GPIO_Init(gpio, &value);
}

/* 配置指定 USART 为 8N1 全双工收发模式，使能接收非空中断（RDNE）并在 NVIC 中设置抢占优先级 3。 */
static void serial(USART_Type *uart, unsigned baud, unsigned irq)
{
    USART_InitType value;
    NVIC_InitType interrupt;
    USART_StructInit(&value); value.USART_BaudRate = baud;
    value.USART_Mode = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(uart, &value); USART_INTConfig(uart, USART_INT_RDNE, ENABLE); USART_Cmd(uart, ENABLE);
    memset(&interrupt, 0, sizeof(interrupt)); interrupt.NVIC_IRQChannel = (uint8_t)irq;
    interrupt.NVIC_IRQChannelPreemptionPriority = 3; interrupt.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&interrupt);
}

/*
 * 板级硬件全量初始化流程：
 *   1. 关中断并刷新 SystemCoreClock，确认主频整除 1000 且芯片具备 DWT CYCCNT；
 *   2. 开启 CoreDebug TRCENA 与 DWT CYCCNTENA，通过 32 次 NOP 实测计数递增，避免假时钟继续启动；
 *   3. 配置 1ms SysTick 节拍；
 *   4. 开启 AFIO/GPIOA/GPIOB/USART1/USART2 时钟，关闭 JTAG（保留 SWD 以释放 PB3/PB4）并将 USART1 重映射到 PB6/PB7；
 *   5. 配置各外设引脚：
 *      - PB7(USART1_RX)、PB3(门磁)、PB4/PB13(板级输入)：上拉输入；PB6(USART1_TX)：复用推挽；
 *      - PA3(USART2_RX)：上拉输入；PA2(USART2_TX)：复用推挽；
 *      - PB1(CH395 配置脚，初始低)、PA1(CH395 复位脚，初始高释放复位)、PB5(板级输出脚，初始低)：先置电平再设推挽；
 *   6. 初始化 USART1=19200bps（锁控）、USART2=57600bps（CH395）；
 *   7. 启动独立看门狗 IWDG（256 分频、重载 1250，LSI ~40kHz 下约 8 秒超时）并开启全局中断。
 */
int tl_board_port_init(void)
{
    unsigned probe;
    __disable_irq(); SystemCoreClockUpdate();
    if (!SystemCoreClock || SystemCoreClock%1000 || (DWT->CTRL&DWT_CTRL_NOCYCCNT_Msk)) return -1;
    cycle_clock.cycles_per_ms=SystemCoreClock/1000; cycle_clock.last=cycle_clock.remainder=0;
    CoreDebug->DEMCR|=CoreDebug_DEMCR_TRCENA_Msk; DWT->CYCCNT=0; DWT->CTRL|=DWT_CTRL_CYCCNTENA_Msk;
    for (probe=0;probe<32;++probe) __NOP();
    if (!DWT->CYCCNT) return -1;
    if (SysTick_Config(SystemCoreClock/1000)) return -1;
    RCC_APB2PeriphClockCmd(RCC_APB2PERIPH_AFIO | RCC_APB2PERIPH_GPIOA |
        RCC_APB2PERIPH_GPIOB | RCC_APB2PERIPH_USART1, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1PERIPH_USART2, ENABLE);
    GPIO_PinsRemapConfig(GPIO_Remap_SWJ_JTAGDisable, ENABLE);
    GPIO_PinsRemapConfig(AFIO_MAP6_USART1_0001, ENABLE);
    pin(GPIOB, GPIO_Pins_7 | GPIO_Pins_3 | GPIO_Pins_4 | GPIO_Pins_13, GPIO_Mode_IN_PU);
    pin(GPIOB, GPIO_Pins_6, GPIO_Mode_AF_PP);
    pin(GPIOA, GPIO_Pins_3, GPIO_Mode_IN_PU); pin(GPIOA, GPIO_Pins_2, GPIO_Mode_AF_PP);
    /* 先设定输出电平，再改模式；不配置旧Wi-Fi/ADC/SPI或恢复出厂按键处理器。 */
    GPIO_ResetBits(GPIOB, GPIO_Pins_1); pin(GPIOB, GPIO_Pins_1, GPIO_Mode_OUT_PP);
    GPIO_SetBits(GPIOA, GPIO_Pins_1); pin(GPIOA, GPIO_Pins_1, GPIO_Mode_OUT_PP);
    GPIO_ResetBits(GPIOB, GPIO_Pins_5); pin(GPIOB, GPIO_Pins_5, GPIO_Mode_OUT_PP);
    serial(USART1, 19200, USART1_IRQn); serial(USART2, 57600, USART2_IRQn);
    IWDG_KeyRegWrite(IWDG_KeyRegWrite_Enable); IWDG_SetPrescaler(IWDG_Psc_256);
    IWDG_SetReload(1250); IWDG_ReloadCounter(); IWDG_Enable();
    __enable_irq(); return 0;
}

/* 读取 PB3 门磁输入引脚原始电平（1=高电平，0=低电平）。 */
unsigned tl_port_door_level(void) { return GPIO_ReadInputDataBit(GPIOB, GPIO_Pins_3) ? 1 : 0; }

/* USART1（锁控 19200bps）接收中断：将收到字节写入 256B 环形队列；队列满时丢弃新字节并累加溢出计数 [0]。 */
void USART1_IRQHandler(void)
{
    if (USART1->STS & USART_STS_RDNE) {
        unsigned char value = (unsigned char)USART1->DT;
        unsigned next = (lock_head + 1) & 255;
        if (next == lock_tail) ++tl_port_uart_overruns[0];
        else { lock_rx[lock_head] = value; __DMB(); lock_head = next; }
    }
}

/* USART2（CH395 57600bps）接收中断：写入 512B 环形队列；若缓冲满则累计溢出计数 [1] 并置 network_fault=1 强制复位恢复。 */
void USART2_IRQHandler(void)
{
    if (USART2->STS & USART_STS_RDNE) {
        unsigned char value = (unsigned char)USART2->DT;
        unsigned next = (network_head + 1) & 511;
        if (next == network_tail) { ++tl_port_uart_overruns[1]; network_fault = 1; }
        else { network_rx[network_head] = value; __DMB(); network_head = next; }
    }
}

/* 从 USART1 锁控接收环形缓冲非阻塞批量取出最多 capacity 字节，通过 __DMB() 保证读取完成后再推进 tail。 */
size_t tl_port_lock_read(unsigned char *data, size_t capacity)
{
    size_t count = 0;
    if (!data) return 0;
    while (count < capacity && lock_tail != lock_head) {
        data[count++] = lock_rx[lock_tail]; __DMB(); lock_tail = (lock_tail + 1) & 255;
    }
    return count;
}

/* 等待 USART 发送数据寄存器空（TDE）并写入单字节；超过 10ms 仍未就绪则返回 -1。 */
static int send_byte(USART_Type *uart, unsigned char byte)
{
    uint32_t begin = tl_millis;
    while (!(uart->STS & USART_FLAG_TDE)) if ((uint32_t)(tl_millis - begin) > 10) return -1;
    uart->DT = byte; return 0;
}

/* 向锁控串口（USART1）顺序发送业务帧，限制单次不超过 287 字节（覆盖协议最大帧长并防失控阻塞）。 */
int tl_port_lock_write(const unsigned char *data, size_t size)
{
    size_t i;
    if (!data || size > 287) return -1;
    for (i = 0; i < size; ++i) if (send_byte(USART1, data[i])) return -1;
    return 0;
}

/* 通过 PA1 低脉冲（250ms 低 + 250ms 高稳定等待）硬复位 CH395，并关中断清空 USART2 缓冲与通信故障标志。 */
void tl_port_network_reset(void)
{
    GPIO_ResetBits(GPIOA, GPIO_Pins_1); delay_ms(250);
    GPIO_SetBits(GPIOA, GPIO_Pins_1); delay_ms(250);
    __disable_irq(); network_head = network_tail = 0; network_fault = 0; __enable_irq();
}

/* 返回当前 CH395 串口通信粘滞故障状态（非 0 表示故障）。 */
unsigned tl_port_network_fault(void) { return network_fault; }

/*
 * WCH CH395 串口命令层适配原语：
 * WCH命令实现仅需要以下字节接口，不引入原CH395_APP/旧MQTT和明文配置。
 * 通过在文件末尾直接 #include "CH395CMD.C"，将这些 static 传输原语绑定到 CH395CMD* 全部函数。
 */

/* 向 CH395 写入命令前导同步码（SER_SYNC_CODE1/2）与命令字节；先丢弃残留未读应答，失败则置粘滞故障。 */
static void xWriteCH395Cmd(UINT8 command)
{
    if (network_fault) return;
    __disable_irq(); network_tail = network_head; __enable_irq();
    if (send_byte(USART2, SER_SYNC_CODE1) || send_byte(USART2, SER_SYNC_CODE2) || send_byte(USART2, command)) network_fault = 1;
}

/* 向 CH395 写入单字节命令参数或发送载荷；故障态短路，发送超时置位 network_fault。 */
static void xWriteCH395Data(UINT8 byte) { if (!network_fault && send_byte(USART2, byte)) network_fault = 1; }

/* 从 USART2 环形缓冲阻塞读取 CH395 返回的 1 字节；等待期间持续喂狗，超过 1000ms 未应答则置位 network_fault 并返回 0。 */
static UINT8 xReadCH395Data(void)
{
    uint32_t begin = tl_millis;
    unsigned char byte;
    if (network_fault) return 0;
    while (network_tail == network_head) {
        if ((uint32_t)(tl_millis - begin) >= 1000) { network_fault = 1; return 0; }
        tl_port_watchdog();
    }
    byte = network_rx[network_tail]; __DMB(); network_tail = (network_tail + 1) & 511; return byte;
}

/* WCH 驱动毫秒延时回调，复用带喂狗的 delay_ms。 */
static void mDelaymS(UINT8 duration) { delay_ms(duration); }

/* WCH 驱动微秒延时回调，利用 DWT->CYCCNT 与 SystemCoreClock 换算周期数实现短时精确等待。 */
static void mDelayuS(UINT8 duration)
{
    uint32_t begin;
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk; DWT->CTRL |= 1;
    begin = DWT->CYCCNT;
    while ((uint32_t)(DWT->CYCCNT - begin) < (SystemCoreClock / 1000000) * duration) { }
}

/* CH395 串口模式下无需片选拉高收尾操作，定义为空操作宏。 */
#define xEndCH395Cmd() ((void)0)
/* 内联引入 WCH 官方 CH395 命令实现，使其直接调用上方静态串口原语。 */
#include "CH395CMD.C"
