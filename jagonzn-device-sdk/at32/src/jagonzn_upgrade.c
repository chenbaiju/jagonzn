/*
 * 实现概述：固件升级双页元数据解析/提交、Bootloader 完整性核验与 8KB 窗口流式 DEFLATE 恢复实现。
 * 核心存储格式（每个元数据页固定 1024 字节，位于 TL_V2_META_START 与 TL_V2_META_START + 1024）：
 *   0..3    : 页头魔数 0x32554C54（小端 ASCII "TLU2"）
 *   4..7    : 布局版本号（v2=2，PC 布局 3=3，PC 布局 4=4）
 *   8..11   : 结构版本号（当前固定 1）
 *   12..15  : 单调代际号 generation（非 0，回绕跳过 0；双页均有效时以半圈差值择新）
 *   16..19  : 状态机 state（STAGED=1 / INSTALLED=2 / ARMED=3 / INSTALLING=4）
 *   20..23  : 解压后应用大小 app_bytes（8 ～ TL_V2_APP_BYTES）
 *   24..27  : 压缩缓存大小 compressed_bytes（v2 为 1 ～ TL_V2_CACHE_BYTES，PC 布局 3/4 须为 0）
 *   28..59  : 应用明文 SHA-256（32 字节）
 *   60..91  : 压缩缓存 SHA-256（32 字节）
 *   92..123 : Bootloader ABI SHA-256（32 字节）
 *   124..1015: 保留填充区（0xFF）
 *   1016..1019: 偏移 0..1015 的标准 IEEE 802.3 CRC-32
 *   1020..1023: 页尾提交魔数 0x43554C54（小端 ASCII "TLUC"，两阶段写入保证掉电原子性）
 * 恢复流程安全设计：
 *   1) 先验证压缩流（8KB 窗口干跑流式解压并边解边算 SHA-256 + 核验 Cortex-M 向量表），
 *      旧应用尚未擦除前确认新包 100% 可解码且哈希/向量表合法；
 *   2) 再将 ARMED 原子消费为 INSTALLING，避免擦写中途断电后重启反复自动重刷；
 *   3) 按 1KB 逐页擦除应用区，二次流式解压按半字写入，最后读回应用区核验 SHA-256 与向量表并提交 INSTALLED。
 */
#include "jagonzn_upgrade.h"
#include "puff_stream.h"
#include "bearssl.h"
#include <string.h>

/* 从缓冲区按小端字节序读取 32 位无符号整数（不依赖宿主字节序或对齐）。 */
static uint32_t get32(const unsigned char *p)
{ return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24; }

/* 按小端字节序将 32 位无符号整数写入缓冲区。 */
static void put32(unsigned char *p, uint32_t n)
{ unsigned i; for (i = 0; i < 4; ++i) p[i] = (unsigned char)(n>>(i*8)); }

/*
 * 计算标准 IEEE 802.3 CRC-32（按位实现，零查表 ROM 开销，多项式反转 0xEDB88320）。
 * 本函数在 v2 共享 ABI 构建中常驻 Bootloader 并导出给应用区 outbox/journal 复用。
 */
uint32_t tl_upgrade_crc32(const unsigned char *p, size_t size)
{
    uint32_t crc=0xFFFFFFFFu;
    unsigned i;
    while (size--) { crc^=*p++; for (i=0;i<8;++i) crc=(crc>>1)^((crc&1) ? 0xEDB88320u : 0); }
    return ~crc;
}

/*
 * 校验升级清单字段合法性：
 *   - PC 专用布局 3/4 仅允许 INSTALLED 态且 compressed_bytes 必须为 0（不启用片内压缩恢复），
 *     要求 app_sha256 与 boot_sha256 非全 0；
 *   - 默认 v2 布局允许 4 个状态枚举，要求 app_bytes/compressed_bytes 在合法区间且三份 SHA-256 均非全 0。
 */
static int valid_manifest(const tl_upgrade_manifest *m)
{
    unsigned i, a=0, b=0, c=0;
#if defined(TL_NATIVE_PC_ONLY_LAYOUT3) || defined(TL_NATIVE_PC_ONLY_LAYOUT4)
    if (!m || !m->generation || m->state!=TL_UPGRADE_INSTALLED || m->app_bytes<8 ||
        m->app_bytes>TL_V2_APP_BYTES || m->compressed_bytes) return 0;
#else
    if (!m || !m->generation || m->state<TL_UPGRADE_STAGED || m->state>TL_UPGRADE_INSTALLING ||
        m->app_bytes<8 || m->app_bytes>TL_V2_APP_BYTES || !m->compressed_bytes || m->compressed_bytes>TL_V2_CACHE_BYTES) return 0;
#endif
    for (i=0;i<32;++i) { a|=m->app_sha256[i]; b|=m->compressed_sha256[i]; c|=m->boot_sha256[i]; }
#if defined(TL_NATIVE_PC_ONLY_LAYOUT3) || defined(TL_NATIVE_PC_ONLY_LAYOUT4)
    (void)b; return a && c;
#else
    return a && b && c;
#endif
}

/*
 * 解析并校验单个 1024 字节元数据页：核对页头魔数 "TLU2"、当前构建匹配的布局号（2/3/4）、
 * 结构版本 1、前 1016 字节 CRC-32 与页尾提交魔数 "TLUC"，再解包清单并执行 valid_manifest。
 * 返回 1 表示有效，0 表示损坏或未提交。
 */
static int parse(const unsigned char page[1024], tl_upgrade_manifest *m)
{
    if (get32(page)!=0x32554C54u || get32(page+4)!=
#ifdef TL_NATIVE_PC_ONLY_LAYOUT4
        4
#elif defined(TL_NATIVE_PC_ONLY_LAYOUT3)
        3
#else
        2
#endif
         || get32(page+8)!=1 ||
        get32(page+1016)!=tl_upgrade_crc32(page,1016) || get32(page+1020)!=0x43554C54u) return 0;
    memset(m,0,sizeof(*m)); m->generation=get32(page+12); m->state=get32(page+16);
    m->app_bytes=get32(page+20); m->compressed_bytes=get32(page+24);
    memcpy(m->app_sha256,page+28,32); memcpy(m->compressed_sha256,page+60,32); memcpy(m->boot_sha256,page+92,32);
    return valid_manifest(m);
}

/*
 * 只读打开双页升级元数据并择新加载：
 *   - 读页失败返回 -2；两页均无效返回 -3；
 *   - 两页均有效时禁止代际相等或恰好相差 0x80000000（半圈歧义），以无符号模差 < 0x80000000 选择较新页。
 */
int tl_upgrade_open(tl_upgrade *u, const tl_upgrade_storage *s)
{
    unsigned char pages[2][1024];
    tl_upgrade_manifest a,b;
    unsigned av,bv,selected;
    if (!u || !s || !s->read || !s->erase || !s->write || !s->hash || !s->cache) return -1;
    memset(u,0,sizeof(*u)); u->storage=*s;
    if (s->read(s->context,TL_V2_META_START,pages[0],1024) || s->read(s->context,TL_V2_META_START+1024,pages[1],1024)) return -2;
    av=(unsigned)parse(pages[0],&a); bv=(unsigned)parse(pages[1],&b);
    if (!av && !bv) return -3;
    if (av && bv && (a.generation==b.generation || (uint32_t)(a.generation-b.generation)==0x80000000u)) return -3;
    selected=av && bv ? ((uint32_t)(b.generation-a.generation)<0x80000000u) : bv;
    u->manifest=selected ? b : a; u->active_page=selected; u->ready=1; return 0;
}

/*
 * 将新元数据清单原子写入另一非活动页（乒乓提交）：
 *   1) 按 v2 布局格式组装 1024 字节镜像，未用区填 0xFF，末尾填充 CRC-32 与提交魔数 "TLUC"；
 *   2) 先擦除目标页 -> 写前 1020 字节 -> 读回逐字节比对；
 *   3) 再单独写末 4 字节提交标记 -> 整页读回比对，任一步失败将 u->ready 清 0 并返回 -2。
 */
static int save(tl_upgrade *u, const tl_upgrade_manifest *m)
{
    unsigned char page[1024],check[1024];
    uint32_t address=TL_V2_META_START+(u->active_page^1)*1024;
    if (!u->ready || !valid_manifest(m)) return -1;
    memset(page,255,sizeof(page)); put32(page,0x32554C54u); put32(page+4,2); put32(page+8,1);
    put32(page+12,m->generation); put32(page+16,m->state); put32(page+20,m->app_bytes); put32(page+24,m->compressed_bytes);
    memcpy(page+28,m->app_sha256,32); memcpy(page+60,m->compressed_sha256,32); memcpy(page+92,m->boot_sha256,32);
    put32(page+1016,tl_upgrade_crc32(page,1016)); put32(page+1020,0x43554C54u);
    if (u->storage.erase(u->storage.context,address) || u->storage.write(u->storage.context,address,page,1020) ||
        u->storage.read(u->storage.context,address,check,1024) || memcmp(page,check,1020) ||
        u->storage.write(u->storage.context,address+1020,page+1020,4) ||
        u->storage.read(u->storage.context,address,check,1024) || memcmp(page,check,1024)) {
        u->ready=0; return -2;
    }
    u->manifest=*m; u->active_page^=1; return 0;
}

/* 通过底层存储回调计算指定 Flash 区间的 SHA-256，并与期望 32 字节摘要逐字节比对；匹配返回 1，否则返回 0。 */
static int hash_is(tl_upgrade *u,uint32_t address,size_t size,const unsigned char expected[32])
{
    unsigned char actual[32];
    if (u->storage.hash(u->storage.context,address,size,actual)) return 0;
    return !memcmp(actual,expected,32);
}

/*
 * 提交候选升级包为 STAGED 状态：
 *   - 要求候选清单为 STAGED 且 Boot 区（8KB）与压缩缓存区实际 SHA-256 与清单完全匹配；
 *   - 仅当当前设备处于稳定的 INSTALLED 态时允许 stage，代际递增（跳过 0）后原子写页。
 */
int tl_upgrade_stage(tl_upgrade *u,const tl_upgrade_manifest *m)
{
    tl_upgrade_manifest next;
    if (!u || !u->ready || !valid_manifest(m) || m->state!=TL_UPGRADE_STAGED ||
        !hash_is(u,TL_V2_BOOT_START,TL_V2_BOOT_BYTES,m->boot_sha256) ||
        !hash_is(u,TL_V2_CACHE_START,m->compressed_bytes,m->compressed_sha256)) return -4;
    if (u->manifest.state!=TL_UPGRADE_INSTALLED) return -5;
    next=*m; next.generation=u->manifest.generation+1; if (!next.generation) next.generation=1;
    return save(u,&next);
}

/*
 * 授予一次性安装/恢复许可（STAGED 或中断残留的 INSTALLING -> ARMED）：
 *   - 写入 ARMED 前再次核验 Boot 与缓存区 SHA-256，避免授权指向已损坏的缓存；
 *   - 仅推进元数据状态与代际，不擦写应用区。
 */
int tl_upgrade_arm(tl_upgrade *u)
{
    tl_upgrade_manifest next;
    if (!u || !u->ready || !valid_manifest(&u->manifest) ||
        (u->manifest.state!=TL_UPGRADE_STAGED && u->manifest.state!=TL_UPGRADE_INSTALLING) ||
        !hash_is(u,TL_V2_BOOT_START,TL_V2_BOOT_BYTES,u->manifest.boot_sha256) ||
        !hash_is(u,TL_V2_CACHE_START,u->manifest.compressed_bytes,u->manifest.compressed_sha256)) return -4;
    next=u->manifest; next.state=TL_UPGRADE_ARMED; ++next.generation;
    if (!next.generation) next.generation=1;
    return save(u,&next);
}

/*
 * 校验 Cortex-M 应用向量表前 8 字节（初始 MSP 与 Reset_Handler）：
 *   - 初始 MSP 须位于 AT32F415 32KB SRAM 有效区内且预留末尾 64B 热复位诊断区（0x20000001～0x20007FC0），并 8 字节对齐；
 *   - Reset 入口须置 Thumb 位（bit 0 = 1），清除 Thumb 位后须落在实际镜像范围内 [TL_V2_APP_START, TL_V2_APP_START + bytes)。
 */
static int vector_valid(const unsigned char vector[8],uint32_t bytes)
{
    uint32_t sp,reset;
    sp=get32(vector); reset=get32(vector+4);
    return sp>0x20000000u && sp<=0x20007FC0u && !(sp&7) && (reset&1) &&
        (reset&~1u)>=TL_V2_APP_START && (reset&~1u)<TL_V2_APP_START+bytes;
}

/* 从应用区首地址读取前 8 字节并执行向量表合法性检查。 */
static int vector_ok(tl_upgrade *u)
{
    unsigned char vector[8];
    return !u->storage.read(u->storage.context,TL_V2_APP_START,vector,8) && vector_valid(vector,u->manifest.app_bytes);
}

/* 干跑解压校验上下文：在不写 Flash 的前提下流式累计明文 SHA-256 并捕获前 8 字节向量表。 */
typedef struct { br_sha256_context hash; unsigned count; unsigned char vector[8]; } inspection;

/* tl_inflate 干跑回调：保存前 8 字节用于向量表检查，并逐字节送入 BearSSL SHA-256。 */
static int inspect_byte(void *context,unsigned char byte)
{
    inspection *check=context;
    if (check->count<8) check->vector[check->count]=byte;
    ++check->count; br_sha256_update(&check->hash,&byte,1); return 0;
}

/*
 * 擦除旧应用前的完整预检：用 8KB 滑动窗口对缓存区压缩流执行一次干跑流式 DEFLATE 解压，
 * 确认解压长度精确等于 app_bytes、解压后 SHA-256 等于 app_sha256 且前 8 字节构成合法向量表。
 */
static int compressed_valid(tl_upgrade *u,unsigned char window[8192])
{
    inspection check;
    unsigned char digest[32];
    memset(&check,0,sizeof(check)); br_sha256_init(&check.hash);
    if (tl_inflate(window,inspect_byte,&check,u->storage.cache,u->manifest.compressed_bytes,u->manifest.app_bytes)) return 0;
    br_sha256_out(&check.hash,digest);
    return !memcmp(digest,u->manifest.app_sha256,32) && vector_valid(check.vector,u->manifest.app_bytes);
}

/* 实际烧写流式输出上下文：按 AT32 Flash 半字（2 字节）写入粒度拼包。 */
typedef struct { tl_upgrade *upgrade; uint32_t written; unsigned char pair[2]; } output;

/* tl_inflate 烧写回调：每累计 2 字节写入应用区对应半字地址，越界时立即中止。 */
static int emit(void *context,unsigned char byte)
{
    output *out=context;
    out->pair[out->written&1]=byte; ++out->written;
    if (out->written>out->upgrade->manifest.app_bytes) return -1;
    if (!(out->written&1)) return out->upgrade->storage.write(out->upgrade->storage.context,
        TL_V2_APP_START+out->written-2,out->pair,2);
    return 0;
}

/*
 * 启动核验与受控应用恢复主入口：
 *   步骤 1：核验 Bootloader SHA-256；
 *   步骤 2：若处于 INSTALLED 且应用区 SHA-256 与向量表均有效，直接返回 0（免擦写快启）；
 *   步骤 3：PC 布局 3/4 无片内压缩缓存，校验失败直接停机返回 -4 等待 J-Link；
 *   步骤 4：v2 布局下仅 ARMED 态允许执行安装，其余状态（含已损坏的 INSTALLED/INSTALLING/STAGED）返回 TL_UPGRADE_REVIEW_REQUIRED；
 *   步骤 5：先核验缓存 SHA-256 并完整干跑流式解压校验，随后原子提交 INSTALLING 消费一次性授权；
 *   步骤 6：按 1KB 逐页擦除应用区，二次流式解压写入（奇数尾字节补 0xFF 写满半字），最后复验应用区 SHA-256 与向量表并提交 INSTALLED。
 */
int tl_upgrade_recover(tl_upgrade *u,unsigned char window[8192])
{
    uint32_t address;
    output out;
    tl_upgrade_manifest installed;
    if (!u || !u->ready || !window || !valid_manifest(&u->manifest) ||
        !hash_is(u,TL_V2_BOOT_START,TL_V2_BOOT_BYTES,u->manifest.boot_sha256)) return -4;
    if (u->manifest.state==TL_UPGRADE_INSTALLED && hash_is(u,TL_V2_APP_START,u->manifest.app_bytes,u->manifest.app_sha256) && vector_ok(u)) return 0;
#if defined(TL_NATIVE_PC_ONLY_LAYOUT3) || defined(TL_NATIVE_PC_ONLY_LAYOUT4)
    /* PC 专用布局不从片内缓存恢复，不尝试安装；完整性失败停留等待 J-Link。 */
    return -4;
#endif
    if (u->manifest.state!=TL_UPGRADE_ARMED) return TL_UPGRADE_REVIEW_REQUIRED;
    if (!hash_is(u,TL_V2_CACHE_START,u->manifest.compressed_bytes,u->manifest.compressed_sha256)) return -4;
    /* 缓存 SHA 正确不代表其解码有效：原镜像仍完整时先完整解码并检查明文 SHA 及向量表。 */
    if (!compressed_valid(u,window)) return -6;
    /* 消费一次安装授权；提交成功后才擦应用。若后续断电则留下 INSTALLING，重启只等待受控恢复。 */
    {
        installed=u->manifest; installed.state=TL_UPGRADE_INSTALLING; ++installed.generation;
        if (!installed.generation) installed.generation=1;
        if (save(u,&installed)) return -2;
    }
    /* 逐页（1KB）擦除整个应用分区。 */
    for (address=TL_V2_APP_START;address<TL_V2_APP_START+TL_V2_APP_BYTES;address+=1024)
        if (u->storage.erase(u->storage.context,address)) return -2;
    /* 执行 8KB 滑动窗口流式原始 DEFLATE 解压并按半字写入应用区。 */
    memset(&out,0,sizeof(out)); out.upgrade=u;
    if (tl_inflate(window,emit,&out,u->storage.cache,u->manifest.compressed_bytes,u->manifest.app_bytes)) return -6;
    /* 若应用长度为奇数，末字节补 0xFF（Flash 擦除态）凑齐最后一个半字写入。 */
    if (out.written&1) {
        out.pair[1]=255;
        if (u->storage.write(u->storage.context,TL_V2_APP_START+out.written-1,out.pair,2)) return -2;
    }
    /* 烧写完毕后整区回读复验 SHA-256 与向量表，均通过才推进至 INSTALLED。 */
    if (!hash_is(u,TL_V2_APP_START,u->manifest.app_bytes,u->manifest.app_sha256) || !vector_ok(u)) return -4;
    installed=u->manifest; installed.state=TL_UPGRADE_INSTALLED; ++installed.generation;
    if (!installed.generation) installed.generation=1;
    return save(u,&installed);
}
