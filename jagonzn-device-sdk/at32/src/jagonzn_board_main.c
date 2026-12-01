/*
 * 文件实现概述：L3A JG-M01 AT32F415 全功能板级主程序入口。
 * JG-M01全功能开发入口：统一候选完成后试写，当前板级业务接线仍待补齐。
 * 架构与启动模式：
 *   - 默认（PC 台架模式）：启动后在主循环等待外部 J-Link/台架向 tl_ram_config 注入可信配置并置
 *     ready = TL_TEST_CONFIG_READY，期间保持锁控串口帧捕获与网络心跳发送。
 *   - TL_AUTONOMOUS_BOOT（自主启动模式）：通过 tl_board_boot_materials 加载片内受保护供应材料，
 *     利用 CH395 Socket1 独立完成签名 HTTP 授时与配置解封，交接前捕获的锁控事件先持久化到 early 分区；
 *     交接完成后释放 TLS 共享工作区，再由 Socket0 建立 TLS/MQTT 长连接并逐条将 early 记录导入 outbox。
 * 硬件与运行时关键约定：
 *   - 向量表重定位至 0x08002000（位于 8KB V2 Bootloader 之后）。
 *   - 时基与采样：1ms SysTick 中断推进 DWT 毫秒时钟并连续采样 PB3 门磁（消抖 1s），主循环按 5ms 节拍轮询。
 *   - 串口分工：PB6/PB7（USART1 19200bps）对接锁控板；PA2/PA3（USART2 57600bps）对接 CH395 芯片。
 *   - CH395 Socket0/Socket1 互斥：Socket0（接收块 0 占 16 块、发送块 16 占 16 块）与 Socket1（接收块 0 占 8 块、
 *     发送块 8 占 8 块）共享片内缓冲起始块 0，必须严格分时互斥，绝不同时打开。
 *   - 故障追踪：链接脚本在 32KB SRAM 末尾单独保留 64 字节 TL_RESET_TRACE（0x20007FC0..0x20007FFF），
 *     跨热复位保存上一次的运行阶段、步号、HardFault PC/CFSR/HFSR 及 RCC->CTRLSTS 原始复位标志。
 */
#include "jagonzn_board_port.h"
#include "jagonzn_client.h"
#include "jagonzn_door.h"
#include "jagonzn_lock_uart.h"
#include "jagonzn_lock_runtime.h"
#include "jagonzn_network_port.h"
#include "jagonzn_network_ip.h"
#ifdef TL_AUTONOMOUS_BOOT
#include "jagonzn_board_boot.h"
/* 自主启动材料输入句柄集合（tl_client_init 交接后会清零 session/config/entropy，保留 early 导入）。 */
static tl_board_boot_inputs boot_inputs;
/* boot_anchor_tick：发布配置时的实时单调 tick，传给 tl_client_init 防丢耗散时间；boot_retry_at：下次启动重试时刻。 */
static uint32_t boot_anchor_tick,boot_retry_at;
/* 标记自主启动会话是否已通过 boot_begin 成功初始化。 */
static unsigned boot_started;
#endif
/* 标记 tl_client_init 是否已完成；为 0 时拒绝滞留的 CH395 Socket0 连接事件，防止启动期串扰。 */
static unsigned client_ready;
#include <string.h>
#ifdef TL_STACK_WATERMARK
#include "jagonzn_stack_watermark.h"
/* 链接脚本导出的初始主栈顶符号（AT32F415 32KB SRAM 中须位于 0x20002000..0x20007FC0）。 */
extern unsigned char __initial_sp;
/* 栈水位涂色区上界（位于当前 MSP 下方保留 TL_STACK_GUARD_BYTES 字节安全隔离带处，4 字节对齐）。 */
static uintptr_t stack_watermark_end;

/*
 * 功能：在 main 入口早期对 8KB 主栈未用区域涂色（TL_STACK_PATTERN = 0xA55A39C6），用于事后观测栈写入深度下界。
 * 安全约束：仅在当前使用 MSP（CONTROL[1]==0）且栈顶位于合法 SRAM 区间时执行，全程关中断避免中断压栈冲突。
 */
static void stack_watermark_init(void)
{
    uintptr_t top=(uintptr_t)&__initial_sp;
    uint32_t mask=__get_PRIMASK(), active;
    __disable_irq();
    active=__get_MSP();
    if (!(__get_CONTROL() & 2u) && top >= 0x20002000u && top <= 0x20007fc0u &&
        !tl_stack_paint((volatile uint32_t *)(top-8192u), (volatile uint32_t *)top,
                        (uintptr_t)active)) stack_watermark_end=(active-TL_STACK_GUARD_BYTES)&~(uintptr_t)3u;
    if (!mask) __enable_irq();
}

/*
 * 功能：扫描 8KB 栈涂色区，返回已观测到的被写栈深度下界（字节数）；若水位监测未初始化则返回 UINT32_MAX。
 */
uint32_t tl_board_stack_written(void)
{
    uintptr_t top=(uintptr_t)&__initial_sp;
    return stack_watermark_end ? tl_stack_written_lower_bound((volatile uint32_t *)(top-8192u),
                                     (volatile uint32_t *)top,(volatile uint32_t *)stack_watermark_end) : UINT32_MAX;
}
#endif

/* 运行期客户端置备结构（由自主启动发布或 PC 台架注入；ready==TL_TEST_CONFIG_READY 后生效）。 */
tl_test_config tl_ram_config;
/* 锁控运行时特性资格结构（含物模型版本、owned_pages、UTC 偏移、协议能力位图等）。 */
tl_runtime_features tl_ram_features;
/* PC 本机辅助维护确认槽（非 MQTT 确认通道，供 tl_lock_runtime_maintain 轮询处理）。 */
volatile tl_runtime_confirmation tl_ram_confirmation;
/* 锁控业务运行时实例（聚合指令状态机、命令日志 journal、上行发件箱 outbox 与门磁状态）。 */
static tl_lock_runtime lock_runtime;
/* 全局单调毫秒时钟（由 SysTick_Handler 调用 tl_port_clock_update 推进）。 */
volatile uint32_t tl_millis;
/*
 * 板级主生命周期阶段诊断值：
 *   0 = 复位初期（端口尚未初始化）；
 *   1 = 端口初始化完成，正在初始化 CH395 或等待配置/自主启动；
 *   2 = 客户端初始化完成并开启 DHCP，等待获取有效 IP（或驱动故障复位重连中）；
 *   3 = 已取得有效 IP，等待/准备通过 Socket0 发起 TCP 连接（或断链退避中）；
 *   4 = CH395 Socket0 TCP 已建链并已交由 tl_client_poll 驱动 TLS/MQTT。
 */
volatile uint32_t tl_board_phase;
/*
 * 板级最近错误码诊断值（0 表示无错）：
 *   1             = tl_client_init 失败（停驻喂狗等待排查）；
 *   2             = tl_board_port_init 失败（停机，此时未启看门狗）；
 *   4             = Socket0 TCP 建链后 tl_client_connected 失败；
 *   0x100|result  = 启动首次 CH395CMDCheckExist(0x65) 返回非 0x9A 或串口通信故障；
 *   0x200|result  = 启动首次 CH395CMDInitCH395 失败或串口通信故障；
 *   0x400|result  = 主循环驱动故障恢复重连 CH395 失败（含 0x100 位表示 CheckExist 失败）；
 *   0x500         = tl_lock_runtime_init 初始化失败；
 *   0x501         = 向客户端注册物模型/命令/回执/隔离回执处理器失败；
 *   0x502         = Layout3/4 校验 owned_pages!=0x544C5038 或绑定归档/溢出页失败；
 *   0x600         = 自主启动首次 boot_begin 初始化失败；
 *   0x604 / 0x605 = 启动期早期记录写入失败（0x604=TL_EARLY_FULL 已满，0x605=其他错误）；
 *   0x606         = 上线后 tl_early_import_one 迁移早期记录到 outbox 失败；
 *   其他非 0 值   = CH395OpenSocket(0) 或 CH395TCPConnect(0) 返回的 CH395 驱动错误码。
 */
volatile uint32_t tl_board_error;
/* 当前通过 DHCP 经可信校验后读回的本机 IPv4 地址（大端 4 字节）。 */
volatile unsigned char tl_board_ip[4];
/*
 * 台架易失诊断数组（4 字）：
 * 台架诊断：当前调用、调用起点、最长轮询和启动看门狗标志，不记录报文或秘密。
 *   [0] 最近 trace(step) 步骤号；
 *   [1] 记录 [0] 时的 tl_millis 毫秒时间戳；
 *   [2] 单次 tl_client_poll 历史最长耗时（毫秒）；
 *   [3] 本次启动是否观测到 RCC_FLAG_IWDGRST 独立看门狗复位标志（0/1）。
 */
volatile uint32_t tl_board_trace[4];
/*
 * 跨热复位保留诊断数组（16 字 = 64 字节，位于 SRAM 末尾 0x20007FC0..0x20007FFF 的 TL_RESET_TRACE 段）：
 * 链接器单独保留末尾64字节SRAM，跨热复位保存故障位置；不写Flash。
 * 字段布局：
 *   [0]      有效魔数 0x4D303152（'M01R'）；
 *   [1]      连续热复位启动计数；
 *   [2]/[3]  最近 trace(step) 步骤号及对应 tl_millis（步号见 trace() 注释）；
 *   [4]/[5]/[6] SysTick 中断周期刷新的 tl_board_phase、tl_diagnostics.phase、tl_millis；
 *   [7]      本次启动的 IWDG 复位标志；
 *   [8]      HardFault 异常栈帧中保存的返回地址 PC（frame[6]，仅栈帧位于有效 SRAM 时记录）；
 *   [9]/[10] HardFault 时的 SCB->CFSR 与 SCB->HFSR；
 *   [11]     清除复位标志前备份的 RCC->CTRLSTS 原始寄存器值；
 *   [12..15] 预留（置 0）。
 */
volatile uint32_t tl_retained_trace[16] __attribute__((section("TL_RESET_TRACE")));
/* 上电初期从 tl_retained_trace 复制保存的“上一次启动遗留现场”，供台架或 J-Link 事后排查复位/死机原因。 */
volatile uint32_t tl_previous_boot[16];
/* CH395 与链路状态：chip_version 芯片版本；has_ip 已获有效 IP；tcp_connected Socket0 已连；sending 在途发送中；driver_failed 需硬复位恢复。 */
static unsigned chip_version, has_ip, tcp_connected, sending, driver_failed;
/* 定时节拍点：reconnect_at 下次 TCP 重连时刻；send_started 当前发送起点（10s 超时）；driver_retry_at 驱动复位重试时刻。 */
static uint32_t reconnect_at, send_started, driver_retry_at;
/* 无 IP 期间按秒限频回读 DHCP 地址的节拍记录。 */
static uint32_t ip_check_at;
/* Socket0 每次发起 TCP 连接时递增的动态源端口序列号（避免撞上对端 TIME_WAIT 四元组）。 */
static uint16_t source_port_sequence;
/* PB3 门磁消抖状态机实例（由 SysTick_Handler 单写者采样，read_door 关中断读快照）。 */
static tl_door_source door_source;
static int read_door(unsigned *known, unsigned *open);
/* PB6/PB7 锁控串口流式组帧与协议解析器实例。 */
static tl_lock_uart lock_uart;
/* 从 CH395 读取的 6 字节硬件 MAC 地址，用于网口->锁控板周期网络心跳的身份派生。 */
static unsigned char network_mac[6];
/* 上一次成功发送网络心跳给锁控板的 tl_millis 时间戳（周期 1000ms）。 */
static uint32_t heartbeat_sent;
/* 固定大小UART分类诊断由解析器维护，声明见jagonzn_lock_uart.h。 */

/* 提供给客户端的单调毫秒时钟读取回调。 */
static uint32_t current_tick(void) { return tl_millis; }
/* 提供给锁控运行时的双时间戳回调：同时输出当前 tick 与基于客户端校准的可信 UTC 毫秒。 */
static uint64_t runtime_clock(void *unused, uint32_t *ticks)
{ (void)unused; *ticks = tl_millis; return tl_client_time(*ticks); }
/* 提供给锁控运行时的锁控串口发送回调，转发至 USART1（PB6/PB7）。 */
static int runtime_write(void *unused, const unsigned char *bytes, size_t size)
{ (void)unused; return tl_port_lock_write(bytes, size); }
/* 命令日志（journal）双页存储适配器：逻辑页 0..1 映射至尾部专用 Flash 物理页 2..3。 */
static int journal_read(void *unused, unsigned page, unsigned char out[1024])
{ (void)unused; return page < 2 ? tl_port_store_read(page+2, out) : -1; }
static int journal_erase(void *unused, unsigned page)
{ (void)unused; return page < 2 ? tl_port_store_erase(page+2) : -1; }
static int journal_write(void *unused, unsigned page, unsigned offset, const unsigned char *data, size_t size)
{ (void)unused; return page < 2 ? tl_port_store_write(page+2, offset, data, size) : -1; }
/* 上行发件箱（outbox）双页存储适配器：逻辑页 0..1 映射至尾部专用 Flash 物理页 0..1。 */
static int outbox_read(void *unused, unsigned page, unsigned char out[1024])
{ (void)unused; return page < 2 ? tl_port_store_read(page, out) : -1; }
static int outbox_erase(void *unused, unsigned page)
{ (void)unused; return page < 2 ? tl_port_store_erase(page) : -1; }
static int outbox_write(void *unused, unsigned page, unsigned offset, const unsigned char *data, size_t size)
{ (void)unused; return page < 2 ? tl_port_store_write(page, offset, data, size) : -1; }
#if defined(TL_NATIVE_PC_ONLY_LAYOUT3) || defined(TL_NATIVE_PC_ONLY_LAYOUT4)
/* PC 专用 8 页布局扩展：归档区（archive）映射至页 4..5，溢出区（overflow）映射至页 6..7。 */
static int archive_read(void *c,unsigned page,unsigned char out[1024])
{ (void)c; return page<2 ? tl_port_store_read(page+4,out) : -1; }
static int archive_erase(void *c,unsigned page)
{ (void)c; return page<2 ? tl_port_store_erase(page+4) : -1; }
static int archive_write(void *c,unsigned page,unsigned offset,const unsigned char *data,size_t size)
{ (void)c; return page<2 ? tl_port_store_write(page+4,offset,data,size) : -1; }
static int overflow_read(void *c,unsigned page,unsigned char out[1024])
{ (void)c; return page<2 ? tl_port_store_read(page+6,out) : -1; }
static int overflow_erase(void *c,unsigned page)
{ (void)c; return page<2 ? tl_port_store_erase(page+6) : -1; }
static int overflow_write(void *c,unsigned page,unsigned offset,const unsigned char *data,size_t size)
{ (void)c; return page<2 ? tl_port_store_write(page+6,offset,data,size) : -1; }
#endif
/*
 * 功能：按需启动锁控业务运行时（幂等）。当且仅当尚未初始化且 tl_ram_features.ready 就绪时执行：
 *   1. 初始化 tl_lock_runtime，绑定命令日志（页 2..3）、发件箱（页 0..1）、HMAC 摘要及串口发送回调；
 *   2. Layout3/4 下额外校验 8 页独占标记 0x544C5038（'TLP8'）并挂接归档/溢出预留页；
 *   3. 向客户端注册物模型版本、下行命令、普通回执与隔离回执处理器；任意失败均清零 ready 并置错误码 0x500..0x502。
 */
static void runtime_start(void)
{
    static const tl_journal_storage storage = {journal_read, journal_erase, journal_write,
        tl_client_journal_digest, NULL};
    static const tl_journal_storage outbox = {outbox_read, outbox_erase, outbox_write, NULL, NULL};
    if (lock_runtime.initialized || tl_ram_features.ready != TL_RUNTIME_FEATURE_READY) return;
    if (tl_lock_runtime_init(&lock_runtime, &tl_ram_features, &storage, &outbox, runtime_clock, runtime_write, NULL)) {
        tl_board_error = 0x500; tl_ram_features.ready = 0; return;
    }
#if defined(TL_NATIVE_PC_ONLY_LAYOUT3) || defined(TL_NATIVE_PC_ONLY_LAYOUT4)
    {
        const tl_journal_storage archive={archive_read,archive_erase,archive_write,NULL,NULL};
        const tl_journal_storage overflow={overflow_read,overflow_erase,overflow_write,NULL,NULL};
        if(tl_ram_features.owned_pages!=0x544C5038u || tl_lock_outbox_reserves(&lock_runtime.outbox,&archive,&overflow)) {
            lock_runtime.initialized=0; tl_ram_features.ready=0; tl_board_error=0x502; return;
        }
    }
#endif
    if (tl_client_set_model_version(tl_ram_features.model_version) ||
        tl_client_set_command_handler(tl_lock_runtime_command, &lock_runtime) ||
        tl_client_set_receipt_handler(tl_lock_runtime_receipt, &lock_runtime) ||
        tl_client_set_quarantine_handler(tl_lock_runtime_quarantine_receipt,&lock_runtime)) {
        lock_runtime.initialized=0; tl_ram_features.ready=0; tl_board_error=0x501;
    }
}

/*
 * 功能：每 1000ms 向锁控板（USART1）发送一次 23 字节网络板状态心跳帧，同步 MAC、服务器地址、
 *       在线状态与当前已消抖门磁状态；门磁尚未稳定（!known）时不发送，避免传递未知门态。
 */
static void network_heartbeat(void)
{
    unsigned char wire[23];
    static const unsigned char unconfigured[4] = {0,0,0,0};
    unsigned ready = tl_ram_config.ready == TL_TEST_CONFIG_READY;
    unsigned known, open;
    int length;
    read_door(&known, &open);
    if ((uint32_t)(tl_millis - heartbeat_sent) < 1000 || !known) return;
    /* 22为本次网络固件2.2开发版线版本；UDP忙位保持0，不复制旧未初始化保留位。 */
    length = tl_lock_uart_network_heartbeat(network_mac, ready ? tl_ram_config.ip : unconfigured,
        ready ? tl_ram_config.port : 0, 22, ready && tl_client_is_online(),
        known, open, wire, sizeof(wire));
    if (length > 0 && !tl_port_lock_write(wire, (size_t)length)) heartbeat_sent = tl_millis;
}

/*
 * 功能：非阻塞拉取 PB6/PB7 锁控串口接收缓冲（单次最多 32 字节），逐字节喂入组帧状态机：
 *   - 自主启动期且锁控运行时未就绪时：把有效事件帧暂存到独占 early Flash 分区，防止启动期丢开门记录；
 *   - 锁控运行时就绪后：交付 tl_lock_runtime_frame 驱动命令确认与业务上行事件持久化；
 *   - 解析为有效锁控心跳帧时：在线则刷新客户端状态快照，并更新 tl_board_uart[3..6] 诊断字段。
 */
static void capture_uart(void)
{
    unsigned char bytes[32];
    tl_uart_heartbeat heartbeat;
    tl_uart_frame frame;
    unsigned count, i;
    int result;
    /* PB6/7锁控串口由新板级适配提供，不调用旧配置或升级处理器。 */
    count = (unsigned)tl_port_lock_read(bytes, sizeof(bytes));
    for (i = 0; i < count; ++i) {
        result = tl_lock_uart_frame_byte(&lock_uart, bytes[i], tl_millis, &frame);
        if (result == 1) {
#ifdef TL_AUTONOMOUS_BOOT
            if (!lock_runtime.initialized && boot_inputs.early) {
                unsigned known, open;int saved;
                read_door(&known, &open);
                saved=tl_early_frame(boot_inputs.early,&frame,known,open);
                if(saved<0)tl_board_error=saved==TL_EARLY_FULL?0x604u:0x605u;
            }
#endif
            if (lock_runtime.initialized) {
                unsigned known, open;
                read_door(&known, &open);
                tl_lock_runtime_frame(&lock_runtime, &frame, tl_millis, known, open);
            }
            if (tl_lock_uart_heartbeat(&frame, &heartbeat) != 1) continue;
            if (tl_client_is_online()) {
                unsigned known, open;
                read_door(&known, &open);
                tl_client_set_lock_status(known, open, 1, heartbeat.unlock_count, heartbeat.ble);
            }
            tl_board_uart[3] = heartbeat.unlock_count;
            tl_board_uart[4] = heartbeat.utc;
            tl_board_uart[5] = heartbeat.path | heartbeat.occurred << 4;
            tl_board_uart[6] = heartbeat.ble;
        }
    }
}

/*
 * 功能：读取经过 1 秒消抖后的门磁状态快照（known/open）。
 * SysTick为唯一采样写者；短临界区读取一致快照，网络等待不打断门磁采样。
 */
static int read_door(unsigned *known, unsigned *open)
{
    uint32_t mask = __get_PRIMASK();
    __disable_irq();
    tl_door_read(&door_source, tl_millis, known, open);
    __set_PRIMASK(mask);
    return 0;
}

/*
 * 功能：同步写入易失诊断与跨热复位保留 SRAM 的当前执行步骤号及毫秒时间戳，便于死机/看门狗复位后定位卡点。
 * 步骤号约定：
 *   6=events() 前，7=CH395OpenSocket(0) 前，8=CH395TCPConnect(0) 前，9=tl_client_poll() 前，
 *   10=CH395CloseSocket(0) 前，11=CH395GetRecvLength(0) 前，12=CH395GetRecvData(0) 前，
 *   13=CH395SendData(0) 前，14=tl_client_connected() 前，255=HardFault 异常。
 */
static void trace(unsigned step)
{
    tl_board_trace[0] = step; tl_board_trace[1] = tl_millis;
    tl_retained_trace[2] = step; tl_retained_trace[3] = tl_millis;
}

/*
 * 功能：HardFault 故障记录体（由 HardFault_Handler 汇编桩传入异常栈帧指针 frame）。
 * 说明：校验 frame 处于合法 32KB SRAM 区间（0x20000000..0x20007FE0）后提取硬件压栈的返回地址 PC（frame[6]），
 *       同时向保留 SRAM 写入 SCB->CFSR、SCB->HFSR 与步号 255，随后停驻等待 8 秒 IWDG 复位（不强行恢复损坏上下文）。
 */
void tl_hard_fault(uint32_t *frame)
{
    uint32_t address = (uint32_t)frame;
    tl_retained_trace[8] = address >= 0x20000000 && address <= 0x20007FE0 ? frame[6] : 0;
    tl_retained_trace[9] = SCB->CFSR;
    tl_retained_trace[10] = SCB->HFSR;
    trace(255);
    for (;;) { /* 保留原看门狗复位机制。 */ }
}

/*
 * 功能：Cortex-M4 HardFault 异常入口汇编桩。
 * 指令说明：
 *   - TST LR, #4：测试 EXC_RETURN 第 2 位（0=异常前使用 MSP，1=异常前使用 PSP）；
 *   - ITE EQ / MRSEQ R0, MSP / MRSNE R0, PSP：将异常发生时的实际栈帧基址装入第 1 参数寄存器 R0；
 *   - B tl_hard_fault：无返回跳转至 C 语言故障现场记录函数。
 */
__asm void HardFault_Handler(void)
{
    IMPORT tl_hard_fault
    TST LR, #4
    ITE EQ
    MRSEQ R0, MSP
    MRSNE R0, PSP
    B tl_hard_fault
}

/*
 * 功能：1ms 系统滴答中断处理函数。
 * 一毫秒时基独立于旧业务定时表。
 * 职责：推进 DWT 精确毫秒时钟 -> 以 1ms 周期连续采样 PB3 门磁 -> 刷新保留 SRAM 中的运行阶段与时间戳快照。
 */
void SysTick_Handler(void)
{
    tl_port_clock_update();
    tl_door_sample(&door_source, tl_millis, tl_port_door_level());
    tl_retained_trace[4] = tl_board_phase;
    tl_retained_trace[5] = tl_diagnostics.phase;
    tl_retained_trace[6] = tl_millis;
}
/*
 * 功能：统一收口 Socket0 TCP 断链清理：通知上层客户端断线、清连接与发送标志、设置 3000ms 重连退避，
 *       关闭 CH395 Socket0 并将板级阶段回落至 3（等待重连）。
 */
static void disconnected(void)
{
    if (tcp_connected) tl_client_disconnected();
    tcp_connected = sending = 0; reconnect_at = tl_millis + 3000;
    trace(10);
    CH395CloseSocket(0); tl_board_phase = 3;
}

/*
 * 功能：核验 CH395 PHY 状态与 DHCP 完成状态并读回合法单播 IPv4 到 tl_board_ip，成功后置 has_ip=1、阶段=3。
 */
static void refresh_ip(void)
{
    if (tl_network_read_ip(tl_board_ip)) { has_ip = 1; tl_board_phase = 3; }
}

/*
 * 功能：CH395 唯一全局事件与 Socket0 中断消费者（注意：Socket1 中断由授时模块 jagonzn_time_ch395.c 独占读取）。
 * 逻辑说明：
 *   - 芯片版本 >= 0x44 时使用 CH395CMDGetGlobIntStatus_ALL() 读取完整 16 位全局中断，否则读取 8 位旧接口；
 *   - PHY 断开或 IP 冲突立即清 has_ip 并断链；PHY 重连时重新触发 DHCP；
 *   - DHCP 中断触发 refresh_ip()；不可达事件读出并清除状态；
 *   - Socket0 事件：超时/断开立即 disconnected()；SEND_OK 清除 sending 允许下次提交；
 *     若客户端未就绪（!client_ready）却收到滞留 CONNECT，立即关闭 Socket0 防止影响启动期；
 *     正常 CONNECT 置 tcp_connected=1、阶段=4 并通知 tl_client_connected（失败记错 4 并断开）。
 */
static void events(void)
{
    unsigned interrupts, socket_interrupt;
    unsigned char unreachable[10];
    interrupts = chip_version >= 0x44 ? CH395CMDGetGlobIntStatus_ALL() : CH395CMDGetGlobIntStatus();
    if (interrupts & GINT_STAT_PHY_CHANGE) {
        if (CH395CMDGetPHYStatus() == PHY_DISCONN) { has_ip = 0; disconnected(); }
        else CH395DHCPEnable(1);
    }
    if (interrupts & GINT_STAT_DHCP) refresh_ip();
    if (interrupts & GINT_STAT_UNREACH) CH395CMDGetUnreachIPPT(unreachable);
    if (interrupts & GINT_STAT_IP_CONFLI) { has_ip = 0; disconnected(); }
    if (interrupts & GINT_STAT_SOCK0) {
        socket_interrupt = CH395GetSocketInt(0);
        if (socket_interrupt & (SINT_STAT_TIM_OUT | SINT_STAT_DISCONNECT)) { disconnected(); return; }
        if (socket_interrupt & SINT_STAT_SEND_OK) sending = 0;
        if ((socket_interrupt & SINT_STAT_CONNECT) && !client_ready) {
            CH395CloseSocket(0);return;
        }
        if (socket_interrupt & SINT_STAT_CONNECT) {
            tcp_connected = 1; sending = 0; tl_board_phase = 4;
            trace(14);
            if (tl_client_connected(tl_millis)) { tl_board_error = 4; disconnected(); }
        }
    }
}

/*
 * 功能：供 BearSSL/TLS 客户端使用的非阻塞 TCP 发送回调（绑定至 Socket0）。
 * 规则：单次上限 512 字节；若上一笔发送尚未收到 SINT_STAT_SEND_OK，则 10 秒内返回 0（背压等待），
 *       超过 10 秒判为发送卡死返回 -1 触发断链重连；发生 CH395 串口故障亦返回 -1。
 */
static int send_record(const unsigned char *data, size_t size)
{
    if (!tcp_connected) return -1;
    if (sending) return (uint32_t)(tl_millis-send_started) > 10000 ? -1 : 0;
    if (size > 512) size = 512;
    /* CH395命令将数据复制到芯片发送缓存；完成中断前不再次提交。 */
    trace(13);
    CH395SendData(0, (unsigned char *)data, (UINT16)size);
    if (tl_port_network_fault()) return -1;
    sending = 1; send_started = tl_millis; return (int)size;
}

/*
 * 功能：供 BearSSL/TLS 客户端使用的非阻塞 TCP 接收回调（绑定至 Socket0）。
 * 规则：查询 Socket0 可读字节数，按调用方缓冲上限及单次 256 字节上限截断读取，串口故障返回 -1。
 */
static int receive_record(unsigned char *data, size_t size)
{
    unsigned count;
    if (!tcp_connected) return -1;
    trace(11);
    count = CH395GetRecvLength(0);
    if (tl_port_network_fault()) return -1;
    if (count > size) count = size;
    if (count > 256) count = 256;
    if (count) {
        trace(12);
        CH395GetRecvData(0, (UINT16)count, data);
        if (tl_port_network_fault()) return -1;
    }
    return (int)count;
}
#ifdef TL_AUTONOMOUS_BOOT
/* 自主启动采集回调：授时与配置等待期间持续处理锁控串口帧（存入 early 分区）并维持网络心跳。 */
static void boot_collect(void *unused){(void)unused;capture_uart();network_heartbeat();}
/* 自主启动网络就绪回调：驱动故障返回 -1，已取得有效 IP 返回 1，尚未取得 IP 返回 0。 */
static int boot_network(void *unused){(void)unused;return driver_failed||tl_port_network_fault()?-1:(has_ip?1:0);}
/* Socket0/Socket1 互斥检查回调：仅当 Socket0 未连接且客户端未就绪时返回 1，允许 Socket1 独占片内缓冲。 */
static int boot_socket_closed(void *unused){(void)unused;return !tcp_connected&&!client_ready;}
/* 自主启动实时单调 tick 读取回调（用于授时验签后精确补计耗时，不得返回缓存值）。 */
static uint32_t boot_tick(void *unused){(void)unused;return tl_millis;}
/* 自主启动受保护凭据查找桥接回调，转调板级供应提供的 credential 回调与上下文。 */
static int boot_credential(void *unused,const char *ref,tl_credential_record *out){
 (void)unused;return boot_inputs.credential(boot_inputs.credential_context,ref,out);
}
/*
 * 功能：自主启动配置最终发布回调。
 * 安全约束：核对目标缓冲确为 tl_ram_config、板级特性已就绪且物模型版本与认证配置完全一致后，
 *           才复制 tl_ram_features、保存时间锚点 boot_anchor_tick，并最后发布 prepared->ready 跳出等待循环。
 */
static int boot_publish(void *unused,const tl_long_config *config,tl_test_config *prepared,uint32_t tick){
 (void)unused;
 if(prepared!=&tl_ram_config||boot_inputs.features.ready!=TL_RUNTIME_FEATURE_READY||
    strcmp(boot_inputs.features.model_version,config->model))return -1;
 tl_ram_features=boot_inputs.features;boot_anchor_tick=tick;
 prepared->ready=TL_TEST_CONFIG_READY;return 0;
}
/*
 * 功能：调用真实板级供应 tl_board_boot_materials 装配输入，核验必备句柄齐全后初始化自主启动会话。
 * 返回值：0 表示启动会话就绪；-1 表示片内供应材料校验失败或会话初始化失败。
 */
static int boot_begin(void){
 tl_startup_application app={0,boot_collect,boot_network,boot_socket_closed,boot_tick,boot_credential,boot_publish};
 memset(&boot_inputs,0,sizeof(boot_inputs));
 if(tl_board_boot_materials(&boot_inputs)||!boot_inputs.session||!boot_inputs.early||!boot_inputs.early->ready||
    !boot_inputs.config||!boot_inputs.entropy||!boot_inputs.credential)return -1;
 return tl_startup_init(boot_inputs.session,boot_inputs.config,boot_inputs.entropy,&app,&tl_ram_config,boot_inputs.minimum_utc);
}
#endif
/*
 * 功能：JG-M01 板级应用主入口（由 8KB V2 Bootloader 跳转或调试器在 0x08002000 启动）。
 * 主执行时序：
 *   1. 早期诊断初始化：可选 8KB 栈水位涂色、重设 VTOR=0x08002000、备份上次热复位保留区到
 *      tl_previous_boot、刷新本次启动计数/魔数/原始 RCC->CTRLSTS 后清除硬件复位标志；
 *   2. 硬件初始化：强制编译期核对门磁关门极性宏 TL_DOOR_CLOSED_LEVEL、初始化门磁与板级外设
 *      （DWT/SysTick/GPIO/USART1/USART2/IWDG）、初始化锁控串口组帧器、硬复位并探测 CH395；
 *   3. 配置就绪阶段（while 循环，5ms 节拍）：
 *      - 自主启动模式：驱动 CH395 故障恢复、DHCP 与 tl_startup_poll（Socket1 签名授时与凭据发布）；
 *      - 台架模式：等待外部向 tl_ram_config 写入配置，期间维持锁控串口采集与心跳；
 *   4. 客户端与业务运行时交接：使用准确时间锚点调用 tl_client_init，立刻置空自主启动共享工作区指针，
 *      挂接门磁/时钟回调并尝试启动锁控运行时；
 *   5. 主业务循环（for 无限循环，5ms 节拍）：喂狗 -> 推进校准时钟 -> 收锁控串口帧 -> 同步门磁状态 ->
 *      按需启动锁控运行时 -> 逐条迁移自主启动期 early 记录 -> 轮询与维护锁控运行时 -> 发网络心跳 ->
 *      CH395 故障 5s 退避重初始化 -> 处理全局/Socket0 事件与按秒回读 IP -> 15s 退避建链 Socket0 TCP ->
 *      在线时驱动 tl_client_poll 并统计最长耗时。
 */
int main(void)
{
    static const tl_transport transport = {send_record, receive_record};
    uint32_t last_poll = 0, started, duration;
    unsigned result, i, known, open;
#ifdef TL_STACK_WATERMARK
    stack_watermark_init();
#endif
    /* 阶段 1：重定位中断向量表到应用区起始地址 0x08002000，抢救并重置跨复位保留诊断 SRAM。 */
    SCB->VTOR = 0x08002000;
    tl_board_trace[3] = RCC_GetFlagStatus(RCC_FLAG_IWDGRST) != RESET;
    for (i = 0; i < 16; ++i) tl_previous_boot[i] = tl_retained_trace[i];
    result = tl_retained_trace[0] == 0x4D303152 ? tl_retained_trace[1] + 1 : 1;
    for (i = 0; i < 16; ++i) tl_retained_trace[i] = 0;
    tl_retained_trace[0] = 0x4D303152; tl_retained_trace[1] = result;
    tl_retained_trace[7] = tl_board_trace[3];
    tl_retained_trace[11] = RCC->CTRLSTS; /* 清标志前保留原始复位原因，未核实位不作定因。 */
    RCC_ClearFlag();
    /* 阶段 2：门磁极性必须显式配置为 0 或 1；不调用旧工程带副作用的按键/锁控忙初始化函数。 */
    /* 不调用KEY_IO_DOOR_DET：该旧函数还会登记复位按键及锁控忙状态。 */
#if !defined(TL_DOOR_CLOSED_LEVEL) || (TL_DOOR_CLOSED_LEVEL != 0 && TL_DOOR_CLOSED_LEVEL != 1)
#error "Door closed level must be explicitly configured as 0 or 1"
#endif
    tl_door_init(&door_source, TL_DOOR_CLOSED_LEVEL);
    if (tl_board_port_init()) { tl_board_error = 2; for (;;) { } }
    tl_board_phase = 1;
    tl_lock_uart_init(&lock_uart);
    /* 阶段 3：硬复位 CH395 并用 0x65 存在性测试（期望回显按位取反 0x9A）验证芯片与串口通信。 */
    tl_port_network_reset();
    result = CH395CMDCheckExist(0x65);
    if (result != 0x9A || tl_port_network_fault()) { tl_board_error = 0x100u | result; driver_failed = 1; }
    else {
        chip_version = CH395CMDGetVer(); result = CH395CMDInitCH395();
        if (result || tl_port_network_fault()) { tl_board_error = 0x200u | result; driver_failed = 1; }
        else CH395CMDGetMACAddr(network_mac);
    }
#ifdef TL_AUTONOMOUS_BOOT
    /* 未建立TLS前先驱动DHCP及唯一全局事件消费者；socket1由授时模块独占。 */
    CH395CloseSocket(0);CH395DHCPEnable(1);
    boot_started=boot_begin()==0;
    if(!boot_started){tl_board_error=0x600u;boot_retry_at=tl_millis+3000;}
#endif
    /* 阶段 4：配置就绪等待循环（5ms 节拍），直到 tl_ram_config.ready 变为 TL_TEST_CONFIG_READY。 */
    while (tl_ram_config.ready != TL_TEST_CONFIG_READY) {
        tl_port_watchdog();
        if ((uint32_t)(tl_millis - last_poll) < 5) continue;
        last_poll = tl_millis;
#ifdef TL_AUTONOMOUS_BOOT
        /* 自主启动期网络维护：故障时每 5000ms 硬复位重初始化 CH395；正常时消费全局中断并按秒回读 IP。 */
        if(driver_failed||tl_port_network_fault()) {
            has_ip=0;
            if((int32_t)(tl_millis-driver_retry_at)>=0) {
                tl_port_network_reset();result=CH395CMDCheckExist(0x65);
                if(result==0x9a&&!tl_port_network_fault()) {
                    result=CH395CMDInitCH395();
                    if(!result&&!tl_port_network_fault()) {
                        chip_version=CH395CMDGetVer();CH395CMDGetMACAddr(network_mac);
                        CH395DHCPEnable(1);driver_failed=0;
                    } else driver_failed=1;
                } else driver_failed=1;
                driver_retry_at=tl_millis+5000;
            }
        } else {
            events();
            if(tl_network_ip_due(tl_millis,&ip_check_at,has_ip))refresh_ip();
        }
        /* 若片内材料装配首次失败则每 3000ms 重试；就绪后推进自主启动会话，否则仍维持锁控串口采集。 */
        if(!boot_started && (int32_t)(tl_millis-boot_retry_at)>=0) {
            boot_started=boot_begin()==0;boot_retry_at=tl_millis+3000;
        }
        if(boot_started)(void)tl_startup_poll(boot_inputs.session,last_poll);
        else {capture_uart();network_heartbeat();}
#else
        capture_uart();network_heartbeat();
#endif
    }
    /* 阶段 5：初始化 BearSSL/MQTT 客户端；自主启动必须传入发布时刻的 boot_anchor_tick 避免丢计耗时。 */
    if (tl_client_init(&tl_ram_config,
#ifdef TL_AUTONOMOUS_BOOT
                       boot_anchor_tick
#else
                       tl_millis
#endif
                       )) {
        tl_board_error = 1; for (;;) tl_port_watchdog();
    }
    client_ready=1;
#ifdef TL_AUTONOMOUS_BOOT
    /* 启动会话/种子工作区现已交给TLS，不再允许从运行循环触达。 */
    boot_inputs.session=NULL;boot_inputs.config=NULL;boot_inputs.entropy=NULL;
#endif
    /* 阶段 6：挂接门磁诊断、实时读门磁、实时单调时钟回调，尝试启动锁控运行时并开启 DHCP 进入主循环。 */
    tl_client_enable_door_diagnostic();
    tl_client_set_door_reader(read_door);
    tl_client_set_tick_reader(current_tick);
    runtime_start();
    CH395DHCPEnable(1); tl_board_phase = 2; reconnect_at = tl_millis;
    /* 阶段 7：主业务无限循环（5ms 节拍，每次迭代均先喂狗防超时）。 */
    for (;;) {
        tl_port_watchdog();
        if ((uint32_t)(tl_millis-last_poll) < 5) continue;
        last_poll = tl_millis;
        tl_client_update_clock(last_poll);
        capture_uart();
        read_door(&known, &open);
        tl_client_set_door_state(known, open);
        runtime_start();
#ifdef TL_AUTONOMOUS_BOOT
        /* 每次主循环最多从 early 分区迁移 1 条启动前捕获的锁控记录至 outbox，避免单次循环阻塞过久。 */
        if(lock_runtime.initialized && boot_inputs.early && tl_early_count(boot_inputs.early)) {
            if(tl_early_import_one(boot_inputs.early,&lock_runtime.outbox,tl_client_time(tl_millis))<0)tl_board_error=0x606u;
        }
#endif
        tl_lock_runtime_poll(&lock_runtime, tl_millis, known, open);
        tl_lock_runtime_maintain(&lock_runtime, &tl_ram_confirmation);
        network_heartbeat();
        /* CH395 驱动或串口故障恢复分支：立即断链、清 has_ip，并按 5000ms 退避硬复位芯片后重新 DHCP。 */
        if (driver_failed || tl_port_network_fault()) {
            if (tcp_connected) disconnected();
            has_ip = 0;
            if ((int32_t)(tl_millis - driver_retry_at) < 0) continue;
            tl_port_network_reset();
            result = CH395CMDCheckExist(0x65);
            if (result != 0x9A) result |= 0x100;
            else if (!tl_port_network_fault()) result = CH395CMDInitCH395();
            if (!result && !tl_port_network_fault()) {
                chip_version = CH395CMDGetVer(); CH395CMDGetMACAddr(network_mac);
                CH395DHCPEnable(1); tl_board_phase = 2; driver_failed = 0;
            } else { tl_board_error = 0x400u | result; driver_failed = 1; }
            driver_retry_at = tl_millis + 5000;
            continue;
        }
        trace(6);
        events();
        if (tl_network_ip_due(tl_millis, &ip_check_at, has_ip)) refresh_ip();
        /*
         * Socket0 TCP 重连发起：需已取得有效 IP、当前未连接且已满重连退避期；
         * 分配 CH395 片内接收缓冲起始块 0 占 16 块、发送缓冲起始块 16 占 16 块，并轮换动态源端口，
         * 发起连接后设置 15000ms 下次重连退避窗口。
         */
        if (has_ip && !tcp_connected && (int32_t)(tl_millis-reconnect_at) >= 0) {
            trace(10);
            CH395CloseSocket(0);
            CH395SetSocketDesIP(0, tl_ram_config.ip);
            CH395SetSocketDesPort(0, tl_ram_config.port);
            CH395SetSocketSourPort(0, tl_network_source_port(&source_port_sequence));
            CH395SetSocketProtType(0, PROTO_TYPE_TCP);
            CH395SetSocketRecvBuf(0, 0, 16); CH395SetSocketSendBuf(0, 16, 16);
            trace(7);
            result = CH395OpenSocket(0);
            trace(8);
            if (!result) result = CH395TCPConnect(0);
            tl_board_error = result;
            reconnect_at = tl_millis + 15000;
        }
        /* TCP 已连时驱动 TLS/MQTT 状态机轮询，记录最长单次耗时到 tl_board_trace[2]，报错则断链重连。 */
        if (tcp_connected) {
            started = tl_millis;
            trace(9);
            result = tl_client_poll(&transport, started);
            duration = tl_millis - started;
            if (duration > tl_board_trace[2]) tl_board_trace[2] = duration;
            if (result) disconnected();
        }
    }
}
