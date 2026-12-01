/*
 * 文件职责：固件升级与 Bootloader 受控恢复状态机接口定义。
 * 层级归属：L2B 安全升级与引导核验层，由 Bootloader（jagonzn_boot_main.c）与宿主机/板级工具共用。
 * AT32F415CBT7（128KB 片内 Flash：0x08000000～0x0801FFFF，单页 1KB）分区与容量边界：
 *   - Bootloader 区（8KB） ：0x08000000～0x08001FFF（含固化共享 ABI，如 tl_upgrade_crc32）
 *   - 应用区（App）        ：0x08002000 起，默认 v2 为 64KB（0x10000），
 *                            PC 专用布局 3 为 80KB（0x14000），布局 4 为 84KB（0x15000）
 *   - 压缩升级缓存（50KB） ：0x08012000～0x0801E7FF（仅默认 v2 布局有效，存放原始 DEFLATE 流）
 *   - 双页升级元数据（2KB）：0x0801E800～0x0801EFFF（A/B 双页各 1KB，乒乓原子提交）
 *   - 尾部持久业务区（4KB）：0x0801F000～0x0801FFFF（由 storage_layout 管理，升级流程绝不触碰）
 * 核心安全约束：
 *   - SHA-256 仅保证完整性，升级包来源授权必须由下载/本机辅助层独立核验。
 *   - 压缩镜像采用 8KB 滑动窗口流式原始 DEFLATE 解压，擦除旧应用前先完整干跑验证解压流与向量表。
 */
#ifndef JAGONZN_UPGRADE_H
#define JAGONZN_UPGRADE_H
#include <stdint.h>
#include <stddef.h>

/* Bootloader 起始物理地址与大小（8KB，用于核验 boot_sha256 绑定共享 ABI）。 */
#define TL_V2_BOOT_START 0x08000000u
#define TL_V2_BOOT_BYTES 0x2000u
/* 应用程序起始物理地址及按构建布局划分的应用区容量上限。 */
#define TL_V2_APP_START 0x08002000u
#ifdef TL_NATIVE_PC_ONLY_LAYOUT4
#define TL_V2_APP_BYTES 0x15000u
#elif defined(TL_NATIVE_PC_ONLY_LAYOUT3)
#define TL_V2_APP_BYTES 0x14000u
#else
#define TL_V2_APP_BYTES 0x10000u
#endif
/* 片内压缩升级缓存起始地址与容量上限（50KB，仅默认 v2 布局使用）。 */
#define TL_V2_CACHE_START 0x08012000u
#define TL_V2_CACHE_BYTES 0xC800u
/* 双页升级元数据起始地址（页 0 = 0x0801E800，页 1 = 0x0801EC00）与单页字节数。 */
#define TL_V2_META_START 0x0801E800u
#define TL_V2_META_BYTES 1024u

/*
 * 升级状态机持久枚举（写入元数据页偏移 16）：
 *   TL_UPGRADE_STAGED     (1)：压缩包已校验落入缓存，等待外部授权安装。
 *   TL_UPGRADE_INSTALLED  (2)：应用区已安装完成，启动核验通过即免擦写跳转。
 *   TL_UPGRADE_ARMED      (3)：已获一次性安装/恢复授权，下次 recover 消费并整区重写应用。
 *   TL_UPGRADE_INSTALLING (4)：正在擦写应用区；若中途断电，重启后拒绝自动重刷，须人工复审。
 */
enum { TL_UPGRADE_STAGED = 1, TL_UPGRADE_INSTALLED = 2,
       TL_UPGRADE_ARMED = 3, TL_UPGRADE_INSTALLING = 4 };
/* 错误码：当前状态非 ARMED 或已安装镜像损坏，必须等待人工/受控恢复，禁止自动重刷。 */
#define TL_UPGRADE_REVIEW_REQUIRED (-7)

/* 升级元数据清单（与 1KB 元数据页中的持久字段一一对应）。 */
typedef struct {
    uint32_t generation, state, app_bytes, compressed_bytes; /* 代际号（非0）、状态枚举、解压后应用字节数、压缩流字节数（布局3/4为0）。 */
    unsigned char app_sha256[32], compressed_sha256[32], boot_sha256[32]; /* 应用明文、压缩缓存、Bootloader 各自的 SHA-256 摘要。 */
} tl_upgrade_manifest;

/* 升级底层 Flash 存储与哈希适配接口。 */
typedef struct {
    /* 读 Flash：参数依次为 context、物理地址、输出缓冲、长度；返回 0 成功、非 0 失败。 */
    int (*read)(void *, uint32_t, void *, size_t);
    /* 擦除单个 1KB Flash 页：参数依次为 context、页首物理地址；返回 0 成功、非 0 失败。 */
    int (*erase)(void *, uint32_t);
    /* 写 Flash（半字对齐）：参数依次为 context、物理地址、源数据、字节数；返回 0 成功、非 0 失败。 */
    int (*write)(void *, uint32_t, const unsigned char *, size_t);
    /* 计算 Flash 指定区间 SHA-256：参数依次为 context、起始地址、长度、32B 输出摘要；返回 0 成功。 */
    int (*hash)(void *, uint32_t, size_t, unsigned char [32]);
    /* cache 是已验证且连续的只读 Flash 映射（通常指向 TL_V2_CACHE_START）；不得指向可变串口接收缓冲。 */
    const unsigned char *cache;
    /* 透传给上述全部回调的底层上下文指针。 */
    void *context;
} tl_upgrade_storage;

/* 升级管理器运行时上下文。 */
typedef struct {
    tl_upgrade_storage storage;   /* 底层 Flash 回调与只读缓存映射。 */
    tl_upgrade_manifest manifest; /* 当前生效元数据页解析出的最新清单。 */
    unsigned active_page, ready;  /* active_page 为当前有效元数据页下标（0 或 1）；ready=1 表示已就绪。 */
} tl_upgrade;

/*
 * 功能：只读扫描双页元数据并选择较新有效代际；全空、损坏或半圈代际歧义均失败，不自动启动旧/部分应用。
 * 参数：
 *   1. upgrade：待初始化的升级上下文输出指针。
 *   2. storage：完整的 Flash 读/擦/写/哈希回调及只读缓存指针（均不可为 NULL）。
 * 返回值：0 成功；-1 参数非法；-2 Flash 读取失败；-3 双页均无效、同代际或半圈代际歧义。
 * 调用前置：上电引导或升级管理初始化前调用，本函数不会执行任何擦写。
 */
int tl_upgrade_open(tl_upgrade *, const tl_upgrade_storage *);

/*
 * 功能：登记新的候选镜像为 STAGED 状态；来源授权由下载/本机辅助层另证，本函数先核验
 *       Boot ABI 哈希及压缩缓存 SHA-256，全部通过后才原子提交 STAGED 元数据。
 * 参数：
 *   1. upgrade ：已打开的升级上下文（当前必须处于 TL_UPGRADE_INSTALLED 态）。
 *   2. manifest：候选镜像清单（state 须为 TL_UPGRADE_STAGED，app/compressed/boot 摘要非全 0）。
 * 返回值：0 成功；-1 写页校验参数非法；-2 Flash 擦写或读回失败；-4 清单/Boot/缓存校验失败；-5 当前非 INSTALLED 态。
 * 调用前置：须先调用 tl_upgrade_open 成功，且压缩镜像已完整落入 TL_V2_CACHE_START。
 */
int tl_upgrade_stage(tl_upgrade *, const tl_upgrade_manifest *);

/*
 * 功能：提交一次性安装/恢复授权，将状态从 STAGED 或 INSTALLING 原子推进至 ARMED。
 *       不下载、不改缓存、不擦应用；INSTALLING 重试必须重新授权同一镜像，普通重启不能再次擦写。
 * 参数：
 *   1. upgrade：已打开的升级上下文。
 * 返回值：0 成功；-2 Flash 擦写或读回失败；-4 当前状态非法（非 STAGED/INSTALLING）或 Boot/缓存哈希失配。
 * 调用前置：外部控制层已独立核验本次安装/恢复的人工或签名授权。
 */
int tl_upgrade_arm(tl_upgrade *);

/*
 * 功能：启动完整性核验与受控应用恢复/安装入口。
 *       已安装镜像（INSTALLED）哈希及向量表均通过时不擦写直接返回 0；仅 ARMED 状态可先干跑验证
 *       8KB 窗口 DEFLATE 解压流与向量表，再消费授权转为 INSTALLING，随后整区擦写应用、二次验证并提交 INSTALLED；
 *       STAGED、INSTALLING 或已安装镜像损坏均返回审查错误等待人工/受控恢复，不自动重刷。
 * 参数：
 *   1. upgrade：已打开的升级上下文。
 *   2. window ：调用方提供的 8192 字节滑动窗口缓冲（供流式原始 DEFLATE 解压复用，避免栈溢出）。
 * 返回值：0 应用校验通过或安装完成（可安全跳转）；-2 Flash 擦写/读回失败；-4 Boot/缓存/应用哈希或向量表校验失败
 *         （含 PC 专用布局校验失败）；-6 压缩流解码失败或解码产物校验失败；TL_UPGRADE_REVIEW_REQUIRED(-7) 需人工复审。
 * 调用前置：已成功调用 tl_upgrade_open，且看门狗已在底层存储回调中定时喂狗。
 */
int tl_upgrade_recover(tl_upgrade *, unsigned char [8192]);

/*
 * 功能：计算标准 IEEE 802.3 CRC-32（多项式 0xEDB88320，初值/终值异或 0xFFFFFFFF）。
 *       在 TL_NATIVE_V2_SHARED_ABI 构建中由 Bootloader 固化导出，供应用区 outbox/journal 等复用以节省 Flash。
 * 参数：
 *   1. data：输入字节缓冲指针（size 为 0 时允许任意值）。
 *   2. size：输入字节长度。
 * 返回值：32 位 CRC-32 校验值。
 */
uint32_t tl_upgrade_crc32(const unsigned char *, size_t);
#endif
