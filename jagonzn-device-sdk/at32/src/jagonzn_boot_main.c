/*
 * 文件实现概述：L3A AT32F415CBT7 新分区 V2 Bootloader 主程序（驻留 Flash 起始 8KB：0x08000000..0x08002000）。
 * 新分区开发Bootloader；仅和完整v2包共同审查后安装，不兼容原升级标志。
 * 硬件与外部库依赖：
 *   - AT32F415 外设库（at32f4xx.h）：片内 Flash 擦写、独立看门狗 IWDG、SCB/SysTick/NVIC；
 *   - V2 升级元数据与恢复引擎（jagonzn_upgrade.h）；
 *   - BearSSL SHA-256（bearssl.h）：分块校验 Bootloader、压缩缓存与应用区完整性。
 * 写保护边界与跳转 ABI：
 *   - Flash 读/哈希边界限定于 128KB 片内主 Flash（0x08000000..0x08020000）；
 *   - Flash 擦/写白名单仅开放应用区（TL_V2_APP_START..+TL_V2_APP_BYTES）与双页元数据区
 *     （TL_V2_META_START..+2*TL_V2_META_BYTES），严禁触碰 Bootloader 自身、缓存区、业务日志或凭据分区；
 *   - 校验/恢复失败绝不启动半截应用，也不擦除业务记录与凭据，而是停驻喂狗等待 PC/J-Link 受控恢复；
 *   - 跳转应用前关闭 SysTick、禁用并清除全部 NVIC 中断、将 SCB->VTOR 重定向至 TL_V2_APP_START 并执行屏障，
 *     再通过内联汇编 tl_boot_jump 切换 MSP、复位 CONTROL 并直接跳转至应用 Reset_Handler。
 */
#include "at32f4xx.h"
#include "jagonzn_upgrade.h"
#include "bearssl.h"
#include <string.h>
/* raw-DEFLATE 解压器所需的 8KB 滑动历史窗口，在 tl_upgrade_recover 校验及重写应用时使用。 */
static unsigned char history[8192];
/* V2 升级元数据与存储句柄上下文。 */
static tl_upgrade upgrade;
/*
 * Bootloader 阶段与错误诊断变量（供调试器/台架读取）：
 *   tl_boot_phase：1=打开并选择元数据 A/B 页；2=校验已安装镜像或执行 ARMED 授权恢复；
 *                  3=校验/恢复失败进入停驻等待恢复；4=校验通过正在清理中断并准备跳转应用。
 *   tl_boot_error：失败时记录 -result 的正整数错误码（对应 jagonzn_upgrade.c 负错误码）。
 */
volatile uint32_t tl_boot_phase,tl_boot_error;

/* 重载 IWDG 独立看门狗计数器，防止大块 Flash 哈希/擦写/解压触发 8 秒超时复位。 */
static void watchdog(void) { IWDG_ReloadCounter(); }

/*
 * 功能：受边界约束的片内 Flash 读取回调。
 * 说明：校验输出指针非空且 [address, address+size) 完全位于 128KB 片内 Flash（0x08000000..0x08020000）内，
 *       读完后顺带喂狗。
 */
static int read_flash(void *unused,uint32_t address,void *out,size_t size)
{
    (void)unused;
    if (!out || address<0x08000000u || address>0x08020000u || size>0x08020000u-address) return -1;
    memcpy(out,(const void *)address,size); watchdog(); return 0;
}

/*
 * 功能：判定 [address, address+size) 是否完全落入 Bootloader 允许擦写的 Flash 白名单区间。
 * 白名单区间：仅应用区（TL_V2_APP_START 起 TL_V2_APP_BYTES）与升级元数据双页（TL_V2_META_START 起 2*1KB）。
 */
static int writable(uint32_t address,size_t size)
{
    if (!size || address>0x08020000u || size>0x08020000u-address) return 0;
    return (address>=TL_V2_APP_START && address+size<=TL_V2_APP_START+TL_V2_APP_BYTES) ||
        (address>=TL_V2_META_START && address+size<=TL_V2_META_START+2*TL_V2_META_BYTES);
}

/*
 * 功能：受白名单约束的 1KB 页擦除回调；要求 address 按 1024 字节对齐且整页可写，擦除前后均喂狗并配对加解锁 Flash。
 */
static int erase_flash(void *unused,uint32_t address)
{
    FLASH_Status status;
    (void)unused;
    if ((address&1023) || !writable(address,1024)) return -1;
    watchdog(); FLASH_Unlock(); status=FLASH_ErasePage(address); FLASH_Lock(); watchdog();
    return status==FLASH_PRC_DONE ? 0 : -1;
}

/*
 * 功能：受白名单约束的半字编程回调；要求 address 与 size 均为 2 字节对齐且位于可写区，
 *       按小端 16 位半字顺序编程，每写一个半字前喂狗，任一失败立即上锁返回 -1。
 */
static int write_flash(void *unused,uint32_t address,const unsigned char *bytes,size_t size)
{
    size_t i;
    int result=0;
    (void)unused;
    if (!bytes || (address&1) || (size&1) || !writable(address,size)) return -1;
    FLASH_Unlock();
    for (i=0;i<size;i+=2) {
        watchdog();
        if (FLASH_ProgramHalfWord(address+(uint32_t)i,(uint16_t)((unsigned)bytes[i]|(unsigned)bytes[i+1]<<8))!=FLASH_PRC_DONE) { result=-1; break; }
    }
    FLASH_Lock(); return result;
}

/*
 * 功能：计算片内 Flash 指定区间的 SHA-256 摘要，供升级引擎校验 Bootloader 自身、缓存镜像及已安装应用。
 * 实现细节：按每块最多 256 字节分段喂给 BearSSL SHA-256，每块后喂狗以防长镜像哈希超时。
 */
static int hash_flash(void *unused,uint32_t address,size_t size,unsigned char out[32])
{
    br_sha256_context hash;
    size_t part;
    (void)unused;
    if (!out || address<0x08000000u || address>0x08020000u || size>0x08020000u-address) return -1;
    br_sha256_init(&hash);
    while (size) {
        part=size>256 ? 256 : size; br_sha256_update(&hash,(const void *)address,part);
        address+=(uint32_t)part; size-=part; watchdog();
    }
    br_sha256_out(&hash,out); return 0;
}

/*
 * 功能：Cortex-M4 裸机无返回应用跳转汇编实现（ARM AAPCS：R0=应用初始 MSP，R1=应用 Reset_Handler 入口）。
 * 无返回跳转；改变MSP之后不再访问Bootloader的C栈。
 * 汇编指令序列与 ABI 约束：
 *   - MSR MSP, R0     ：切换主栈指针为应用向量表第 0 字（初始栈顶）；
 *   - MOVS R0, #0 / MSR CONTROL, R0：确保线程模式处于特权级并使用 MSP（清除 PSP/非特权位）；
 *   - ISB             ：指令同步屏障，确保 CONTROL 与栈指针切换对后续指令生效；
 *   - BX R1           ：跳转到应用向量表第 1 字（Thumb 入口地址，最低位须为 1）。
 */
__asm void tl_boot_jump(uint32_t stack,uint32_t entry)
{
    MSR MSP,R0
    MOVS R0,#0
    MSR CONTROL,R0
    ISB
    BX R1
}

/*
 * 功能：V2 Bootloader 启动入口。
 * 启动时序：
 *   1. 禁用全局中断、将中断向量表设为 Bootloader 基址 0x08000000，并启用 8 秒 IWDG（256 分频、重载 1250）；
 *   2. phase=1：调用 tl_upgrade_open 读取并择优打开双页元数据（全空/损坏/代际歧义均拒绝）；
 *   3. phase=2：调用 tl_upgrade_recover 验证 Bootloader 哈希、应用 SHA-256 及向量表；
 *      若已安装镜像完整则直接通过不擦写；若处于 ARMED 授权状态则完整解压重写应用区并提交 INSTALLED；
 *   4. 若任一步失败则置 phase=3、记录 tl_boot_error 并进入死循环喂狗，等待 PC/J-Link 受控恢复；
 *   5. phase=4：关闭 SysTick、清空 8 组 NVIC 中断使能与挂起标志、重设 SCB->VTOR=TL_V2_APP_START 并执行 DSB/ISB，
 *      从应用向量表读取 [初始 MSP, Reset_Handler] 后调用 tl_boot_jump 无返回移交控制权。
 */
int main(void)
{
    static const tl_upgrade_storage storage={read_flash,erase_flash,write_flash,hash_flash,
        (const unsigned char *)TL_V2_CACHE_START,NULL};
    unsigned i;
    int result;
    __disable_irq(); SCB->VTOR=0x08000000;
    IWDG_KeyRegWrite(IWDG_KeyRegWrite_Enable); IWDG_SetPrescaler(IWDG_Psc_256);
    IWDG_SetReload(1250); watchdog(); IWDG_Enable();
    /* 阶段 1~2：打开元数据并执行应用完整性校验/受控恢复。 */
    tl_boot_phase=1; result=tl_upgrade_open(&upgrade,&storage);
    if (!result) { tl_boot_phase=2; result=tl_upgrade_recover(&upgrade,history); }
    if (result) {
        tl_boot_error=(uint32_t)(-result); tl_boot_phase=3;
        for (;;) watchdog(); /* PC/J-Link恢复入口，不启动部分应用、不清记录/凭据。 */
    }
    /* 阶段 4：复位 SysTick 与全部 NVIC 中断状态，切换 VTOR 至应用首地址后执行无返回跳转。 */
    tl_boot_phase=4; SysTick->CTRL=0; SysTick->LOAD=0; SysTick->VAL=0;
    for (i=0;i<8;++i) { NVIC->ICER[i]=0xFFFFFFFFu; NVIC->ICPR[i]=0xFFFFFFFFu; }
    SCB->VTOR=TL_V2_APP_START; __DSB(); __ISB();
    tl_boot_jump(*(const uint32_t *)TL_V2_APP_START,*(const uint32_t *)(TL_V2_APP_START+4));
    for (;;) watchdog();
}
